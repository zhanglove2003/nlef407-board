"""Isolated in-memory endpoint. No physical serial or network transport."""
from datetime import datetime
import ipaddress
import json
import re
import secrets
import time

from wire import (CHUNK, CODE, ERR, MAX, SPEC, TOTAL, Fault, Frame, crc32c, dumps,
                  loads, require)

FIELDS = {f["key"]: f for f in SPEC["fields"]}
NAMES = {f["id"]: key for key,f in FIELDS.items()}
DEFAULTS = {key:f["initial"] for key,f in FIELDS.items()}
COMMANDS = {v:k for k,v in CODE.items()}
ERRORS = {v:k for k,v in ERR.items()}


def pack(values):
    require(isinstance(values,dict) and values.keys() <= FIELDS.keys(),"INVALID_FIELD")
    return {FIELDS[k]["id"]:v for k,v in values.items()}


def unpack(values):
    require(isinstance(values,dict) and values.keys() <= NAMES.keys(),"INVALID_FIELD")
    return {NAMES[k]:v for k,v in values.items()}


def validate(values):
    require(isinstance(values,dict) and values.keys()==FIELDS.keys(),"INVALID_FIELD")
    for key,f in FIELDS.items():
        v,kind,rules = values[key],f["type"],f["rules"]
        try:
            ok = type(v) is type(f["initial"])
            if ok and kind in ("int","centi"):
                ok = rules[0]<=v<=rules[1]
            elif ok and kind=="choice":
                ok = v in rules
            elif ok and kind=="text":
                ok = rules[0]<=len(v.encode())<=rules[1] and v.isprintable() and bool(v.strip())
                if key=="ssid":
                    ok = ok and ";" not in v
            elif ok and kind=="ipv4":
                addr = ipaddress.IPv4Address(v)
                ok = not (addr.is_multicast or addr.is_unspecified or addr.is_loopback
                          or int(addr)==0xffffffff)
            elif ok and kind=="host":
                ok = len(v)<=63 and all(re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?",s)
                                        for s in v.split("."))
            elif ok and kind=="utc":
                ok = len(v)==20 and datetime.strptime(v,"%Y-%m-%dT%H:%M:%SZ").year>=2000
        except (ValueError,UnicodeError):
            ok = False
        require(ok, "INVALID_FIELD",key)
    require(values["temp_min"]<values["temp_max"],"INVALID_FIELD","temp_min")
    if values["ip_mode"]=="Static":
        net = ipaddress.IPv4Interface(f"{values['address']}/{values['prefix']}").network
        for key in ("address","gateway"):
            ip = ipaddress.IPv4Address(values[key])
            require(ip in net and ip not in (net.network_address,net.broadcast_address),
                    "INVALID_FIELD",key)
        require(values["address"]!=values["gateway"],"INVALID_FIELD","gateway")
    return values


def export_template(values):
    validate(values)
    public = {key:values[key] for key in SPEC["template"]}
    return json.dumps({"schema":1,"board":"nlef407-sim","values":public},indent=2)


def import_template(text):
    def unique(pairs):
        result = dict(pairs)
        require(len(result)==len(pairs),"INVALID_FIELD")
        return result

    try:
        require(len(text.encode())<=32768,"TOO_LARGE")
        doc = json.loads(text,object_pairs_hook=unique)
        require(isinstance(doc,dict) and set(doc)=={"schema","board","values"} and
                type(doc["schema"]) is int and doc["schema"]==1 and
                doc["board"]=="nlef407-sim","VERSION")
        patch = doc["values"]
        require(isinstance(patch,dict) and patch.keys()<=set(SPEC["template"]),"INVALID_FIELD")
        validate(DEFAULTS | patch)
        return patch
    except (ValueError,RecursionError,UnicodeError):
        raise Fault("BAD_PACKET") from None


def parts(data):
    require(0<len(data)<=TOTAL,"TOO_LARGE")
    return [data[i:i+CHUNK] for i in range(0,len(data),CHUNK)]


def number():
    return secrets.randbelow(2**32-1)+1


class Device:
    def __init__(self,version=1,schema=1):
        self.version, self.schema = version,schema
        self.current, self.previous = dict(DEFAULTS), None
        self.revision, self.network_tests = 0,0
        self.results = {}
        self.fault = ""
        self.power_cycle()

    def power_cycle(self):
        self.sid = self.last_seq = 0
        self.cached = self.tx = self.incoming = self.outgoing = None

    def exchange(self,line):
        f = Frame.parse(line)
        require(f.flags==0)
        if self.cached and line==self.cached[0]:
            return self.cached[1]
        cmd = COMMANDS.get(f.cmd)
        try:
            if cmd=="HELLO":
                require(f.sid==0 and f.seq==1,"BAD_SEQUENCE")
                self.power_cycle()
                self.sid = number()
            else:
                require(self.sid and f.sid==self.sid,"AUTH_REQUIRED")
                require(f.seq==self.last_seq+1,"BAD_SEQUENCE")
            require(cmd in {"GET_PART","PUT_PART"} or f.count==1,"TRANSFER")
            body = loads(f.body)
            require(isinstance(body,dict))
            response = dumps(self.handle(cmd,body,f))
            if len(response)>MAX:
                chunks = parts(response)
                ticket = number()
                self.outgoing = (ticket,chunks,time.monotonic())
                response = dumps({250:ticket,251:len(response),252:crc32c(response)})
            flags = 1
        except (KeyError,TypeError,ValueError,Fault) as exc:
            code = exc.code if isinstance(exc,Fault) else "BAD_PACKET"
            err = {0:ERR[code]}
            if isinstance(exc,Fault) and exc.field in FIELDS:
                err[1] = FIELDS[exc.field]["id"]
            response,flags = dumps(err),3
        reply = Frame(f.cmd,self.sid,f.seq,response,flags,f.part,f.count).line()
        if f.sid==self.sid and f.seq==self.last_seq+1 or cmd=="HELLO" and flags==1:
            self.last_seq = f.seq
            self.cached = (line,reply)
        if cmd=="EXIT" and flags==1:
            self.power_cycle()
        return reply

    def handle(self,cmd,b,f):
        if cmd=="HELLO":
            require(b=={0:1} and self.version==1,"VERSION")
            return {0:1,1:self.schema}
        if cmd=="GET_CAPS":
            return {0:"sim-v1",1:self.schema,2:list(NAMES),3:MAX,4:TOTAL,5:False}
        if cmd in ("PING","EXIT"):
            return {}
        if cmd=="GET_CONFIG":
            return {0:self.revision,1:pack(self.current)}
        if cmd=="GET_STATUS":
            return {0:self.revision,1:self.previous is not None,2:self.tx is not None}
        if cmd=="TEST_NETWORK":
            self.network_tests+=1
            return {0:"SIMULATED_ONLY"}
        if cmd=="GET_PART":
            require(self.outgoing is not None,"TRANSFER")
            ticket,chunks,start = self.outgoing
            require(ticket==b[0] and len(chunks)==f.count and time.monotonic()-start<5,"TRANSFER")
            self.outgoing = (ticket,chunks,time.monotonic())
            return {0:ticket,1:chunks[f.part]}
        if cmd=="PUT_PART":
            require(type(b[0]) is int and b[1]==CODE["STAGE"] and type(b[2]) is bytes
                    and 0<len(b[2])<=CHUNK, "TRANSFER")
            if f.part==0:
                require(self.incoming is None or time.monotonic()-self.incoming[3]>=5,"BUSY")
                self.incoming = (b[0],f.count,[],time.monotonic())
            require(self.incoming is not None,"TRANSFER")
            tid,count,chunks,start = self.incoming
            if (time.monotonic()-start>=5 or tid!=b[0] or count!=f.count or
                    len(chunks)!=f.part or (f.part<count-1 and len(b[2])!=CHUNK)):
                self.incoming = None
                raise Fault("TRANSFER")
            chunks.append(b[2])
            self.incoming = (tid,count,chunks,time.monotonic())
            return {0:len(chunks)}
        if cmd=="FINISH_PARTS":
            require(self.incoming is not None,"TRANSFER")
            tid,count,chunks,start = self.incoming
            self.incoming = None
            raw = b"".join(chunks)
            require(len(chunks)==count and tid==b[0] and len(raw)==b[1] and
                    crc32c(raw)==b[2] and time.monotonic()-start<5,"TRANSFER")
            merged = loads(raw)
            require(isinstance(merged,dict))
            return self.handle("STAGE",merged,f)
        if cmd not in {"BEGIN","ROLLBACK","FACTORY_RESET","TX_STATUS","ABORT",
                       "COMMIT","STAGE","VALIDATE","PREVIEW"}:
            raise Fault("UNSUPPORTED")
        tid = b[0]
        require(type(tid) is bytes and len(tid)==16)
        if cmd=="TX_STATUS":
            if tid in self.results:
                return {0:"COMMITTED",1:self.results[tid][0]}
            if self.tx and self.tx["id"]==tid:
                return {0:self.tx["state"],1:self.revision}
            return {0:"UNKNOWN",1:self.revision}
        if cmd in ("BEGIN","ROLLBACK","FACTORY_RESET"):
            require(self.tx is None and tid not in self.results,"BUSY")
            require(type(b[1]) is int and b[1]==self.revision,"STALE_REV")
            candidate = self.current
            if cmd=="ROLLBACK":
                require(self.previous is not None,"NO_HISTORY")
                candidate = self.previous
            if cmd=="FACTORY_RESET":
                candidate = DEFAULTS
            self.tx = dict(id=tid,base=b[1],kind=cmd,value=dict(candidate),state="STAGED")
            return {}
        if cmd=="COMMIT" and tid in self.results:
            rev,token = self.results[tid]
            require(b[1]==token,"BAD_STATE")
            return {0:rev}
        t = self.tx
        require(t and tid==t["id"],"TX_UNKNOWN")
        if cmd=="ABORT":
            self.tx = self.incoming = None
            return {}
        require(t["base"]==self.revision,"STALE_REV")
        if cmd=="STAGE":
            require(t["kind"]=="BEGIN","BAD_STATE")
            patch = unpack(b[1])
            t["value"] = validate(t["value"] | patch)
            t["state"]="STAGED"
            return {}
        if cmd=="VALIDATE":
            validate(t["value"])
            t.update(token=secrets.token_bytes(16),state="VALIDATED")
            return {0:t["token"]}
        if cmd=="PREVIEW":
            require(t["state"] in ("VALIDATED","PREVIEWED"),"BAD_STATE")
            t["state"]="PREVIEWED"
            return {0:pack({k:[self.current[k],v] for k,v in t["value"].items()
                            if self.current[k]!=v})}
        require(t["state"]=="PREVIEWED" and b[1]==t["token"],"BAD_STATE")
        if self.fault=="before_marker":
            self.fault=""
            self.power_cycle()
            raise ConnectionError("POWER_LOSS")
        # The simulated commit marker swaps snapshots atomically. No file writes.
        if t["kind"]=="FACTORY_RESET" or t["value"]!=self.current:
            self.previous = None if t["kind"]=="FACTORY_RESET" else self.current
            self.current = t["value"]
            self.revision+=1
        self.results[tid] = (self.revision,t["token"])
        if len(self.results)>16:
            del self.results[next(iter(self.results))]
        self.tx = None
        if self.fault=="after_marker":
            self.fault=""
            self.power_cycle()
            raise ConnectionError("POWER_LOSS")
        return {0:self.revision}


class Client:
    def __init__(self,device):
        self.device = device
        self.fault = ""
        self.parts_sent = self.parts_read = 0
        self.sid = self.seq = self.rev = 0
        self.tx = self.token = None
        self.active = False

    def connect(self):
        self.sid = self.seq = 0
        self.active = False
        self.tx = self.token = None
        info = self.request("HELLO",{0:1})
        require(info=={0:1,1:1},"VERSION")
        caps = self.request("GET_CAPS")
        require(caps[0]=="sim-v1" and caps[1]==1 and caps[2]==list(NAMES)
                and caps[3]==MAX and caps[4]==TOTAL and caps[5] is False,"VERSION")
        self.caps = dict(profile=caps[0],fields=caps[2],schema=caps[1])
        return self.caps

    def request(self,cmd,body=None,part=0,count=1):
        raw = dumps(body if body is not None else {})
        if len(raw)>MAX:
            require(cmd=="STAGE","TOO_LARGE")
            chunks = parts(raw)
            ticket = number()
            for i,data in enumerate(chunks):
                ack = self.request("PUT_PART",{0:ticket,1:CODE[cmd],2:data},i,len(chunks))
                require(ack[0]==i+1,"TRANSFER")
                self.parts_sent+=1
            return self.request("FINISH_PARTS",{0:ticket,1:len(raw),2:crc32c(raw)})
        self.seq += 1
        packet = Frame(CODE[cmd],self.sid,self.seq,raw,0,part,count).line()
        mode,self.fault = self.fault,""
        for attempt in range(3):
            self.retries = attempt
            if mode=="timeout" or (mode=="drop" and not attempt):
                continue
            line = self.device.exchange(packet)
            if not attempt and mode=="lose_ack":
                continue
            if not attempt and mode=="crc":
                line = line[:9]+(b"A" if line[9]!=65 else b"B")+line[10:]
            try:
                frame = Frame.parse(line)
            except Fault as e:
                if e.code=="BAD_CRC":
                    continue
                raise
            require(frame.seq==self.seq and frame.cmd==CODE[cmd] and frame.flags in (1,3)
                    and (cmd=="HELLO" or frame.sid==self.sid) and
                    (frame.part,frame.count)==(part,count),"BAD_SEQUENCE")
            result = loads(frame.body)
            require(isinstance(result,dict))
            if frame.flags==3:
                raise Fault(ERRORS.get(result[0],"BAD_PACKET"),NAMES.get(result.get(1),""))
            if cmd=="HELLO":
                require(frame.sid>0)
                self.sid = frame.sid
            if 250 in result:
                ticket,size,check = result[250],result[251],result[252]
                require(MAX<size<=TOTAL and cmd in ("GET_CONFIG","PREVIEW"),"TRANSFER")
                total = (size+CHUNK-1)//CHUNK
                joined = bytearray()
                for i in range(total):
                    piece = self.request("GET_PART",{0:ticket},i,total)
                    require(piece[0]==ticket and type(piece[1]) is bytes and len(piece[1])<=CHUNK,"TRANSFER")
                    joined.extend(piece[1])
                    self.parts_read+=1
                require(len(joined)==size and crc32c(joined)==check,"TRANSFER")
                return loads(bytes(joined))
            return result
        raise Fault("TIMEOUT")

    def read(self):
        data = self.request("GET_CONFIG")
        self.rev = data[0]
        return validate(unpack(data[1]))

    def abort(self):
        if self.active:
            self.request("ABORT",{0:self.tx})
        self.active = False
        self.token = None

    def stage(self,patch,action="BEGIN"):
        require(action in ("BEGIN","ROLLBACK","FACTORY_RESET"),"UNSUPPORTED")
        self.abort()
        self.tx = secrets.token_bytes(16)
        self.request(action,{0:self.tx,1:self.rev})
        self.active = True
        if action=="BEGIN":
            self.request("STAGE",{0:self.tx,1:pack(patch)})
        self.token = self.request("VALIDATE",{0:self.tx})[0]
        return unpack(self.request("PREVIEW",{0:self.tx})[0])

    def commit(self):
        require(self.token is not None,"BAD_STATE")
        self.rev = self.request("COMMIT",{0:self.tx,1:self.token})[0]
        self.active = False
        return self.rev

    def status(self,tid):
        answer = self.request("TX_STATUS",{0:tid})
        return dict(state=answer[0],rev=answer[1])

    def test_network(self):
        return self.request("TEST_NETWORK")[0]


if __name__=="__main__":
    client = Client(Device())
    print("Profile:",client.connect()["profile"])
    client.read()
    print("Preview:", client.stage({"period":5}))
    client.fault = "lose_ack"
    print("Revision:",client.commit(),"retries:",client.retries)
    print("Commit state:",client.status(client.tx)["state"])
    print("Network test invocations:",client.device.network_tests)
