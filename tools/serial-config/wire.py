"""CC1 framing and deterministic CBOR subset. Only sim-v1 is enabled."""
import base64
import binascii
from dataclasses import dataclass
import json
from pathlib import Path
import struct
import time

REG = Path(__file__).resolve().parents[2] / "protocol/serial-config/registry.json"
SPEC = json.loads(REG.read_text(encoding="utf-8"))
CODE, ERR = SPEC["commands"], SPEC["errors"]
HEADER = struct.Struct("<2sBBBBIIHHH")
MAX = 192
CHUNK = 128
TOTAL = CHUNK * 16


class Fault(Exception):
    def __init__(self, code, field=""):
        self.code, self.field = code, field
        super().__init__(code)


def require(condition, code="BAD_PACKET", field=""):
    if not condition:
        raise Fault(code, field)


def crc32c(data):
    result = 0xffffffff
    for octet in data:
        result ^= octet
        for _ in range(8):
            result = (result >> 1) ^ (0x82f63b78 if result & 1 else 0)
    return result ^ 0xffffffff


def _prefix(major, n):
    require(0 <= n < 1 << 64)
    if n < 24:
        return bytes([major * 32 + n])
    for ai, width in enumerate((1, 2, 4, 8), 24):
        if n < 1 << (8*width):
            return bytes([major*32 + ai]) + n.to_bytes(width, "big")


def dumps(value, depth=0):
    require(depth <= 4)
    if isinstance(value, bool):
        return b"\xf5" if value else b"\xf4"
    if isinstance(value, int):
        return _prefix(0, value) if value >= 0 else _prefix(1, -1-value)
    if isinstance(value, (bytes, str)):
        raw = value.encode("utf-8") if isinstance(value, str) else value
        return _prefix(3 if isinstance(value, str) else 2,len(raw)) + raw
    if isinstance(value, list):
        require(len(value) <= 64)
        return _prefix(4,len(value)) + b"".join(dumps(v,depth+1) for v in value)
    require(isinstance(value,dict) and len(value)<=64)
    require(all(type(k) is int and 0 <= k <= 255 for k in value))
    return _prefix(5,len(value)) + b"".join(
        dumps(k,depth+1) + dumps(value[k],depth+1) for k in sorted(value))


def loads(raw):
    require(len(raw)<=TOTAL, "TOO_LARGE")
    pos = 0

    def take(n):
        nonlocal pos
        require(pos+n<=len(raw))
        pos += n
        return raw[pos-n:pos]

    def get(depth=0):
        require(depth<=4)
        major, ai = divmod(take(1)[0],32)
        if major==7 and ai in (20,21):
            return ai==21
        require(major<6 and ai<28)
        size = ai if ai<24 else int.from_bytes(take(1 << (ai-24)), "big")
        if major==0:
            return size
        if major==1:
            return -1-size
        if major==2:
            return take(size)
        if major==3:
            try:
                return take(size).decode("utf-8")
            except UnicodeDecodeError:
                raise Fault("BAD_PACKET") from None
        require(size<=64)
        if major==4:
            return [get(depth+1) for _ in range(size)]
        out = {}
        for _ in range(size):
            key = get(depth+1)
            require(type(key) is int and 0<=key<=255 and key not in out)
            out[key] = get(depth+1)
        return out

    decoded = get()
    require(pos==len(raw) and dumps(decoded)==raw)
    return decoded


@dataclass(frozen=True)
class Frame:
    cmd: int
    sid: int
    seq: int
    body: bytes
    flags: int = 0
    part: int = 0
    count: int = 1

    def check(self):
        require(self.flags in (0,1,3) and 0<self.seq<2**32 and 0<=self.sid<2**32)
        require(0<=self.cmd<=255 and 0<=self.part<self.count<=16)
        require(len(self.body)<=MAX, "TOO_LARGE")

    def line(self):
        self.check()
        data = HEADER.pack(b"CF",1,self.flags,self.cmd,0,self.sid,self.seq,self.part,
                           self.count,len(self.body)) + self.body
        raw = data + struct.pack("<I",crc32c(data))
        return b"@CC1 " + base64.urlsafe_b64encode(raw).rstrip(b"=") + b"\r\n"

    @classmethod
    def parse(cls, line):
        require(len(line)<=317 and line.startswith(b"@CC1 ") and line.endswith(b"\r\n"))
        token = line[5:-2]
        try:
            raw = base64.b64decode(token+b"="*(-len(token)%4), altchars=b"-_",validate=True)
        except binascii.Error:
            raise Fault("BAD_PACKET") from None
        require(len(raw)>=24 and base64.urlsafe_b64encode(raw).rstrip(b"=")==token)
        require(crc32c(raw[:-4]) == int.from_bytes(raw[-4:],"little"), "BAD_CRC")
        magic,v,flags,cmd,res,sid,seq,p,n,length = HEADER.unpack_from(raw)
        require(v==1, "VERSION")
        require(magic==b"CF" and res==0 and length==len(raw)-24)
        frame = cls(cmd,sid,seq,raw[20:-4],flags,p,n)
        frame.check()
        return frame


class Stream:
    def __init__(self):
        self.buf = bytearray()
        self.skip = False
        self.last = 0

    def feed(self, chunk):
        now = time.monotonic()
        if self.buf and now-self.last > .3:
            self.buf.clear()
            self.skip = True
        self.last = now
        frames = []
        for byte in chunk:
            if not self.skip:
                self.buf.append(byte)
                if len(self.buf)>317:
                    self.buf.clear()
                    self.skip = True
            if byte == 10:
                if not self.skip:
                    try:
                        frames.append(Frame.parse(bytes(self.buf)))
                    except Fault:
                        pass
                self.buf.clear()
                self.skip = False
        return frames
