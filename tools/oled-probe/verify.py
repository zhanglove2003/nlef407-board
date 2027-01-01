"""Offline verification on opi only. No board, files outside cwd or Python packages."""
from pathlib import Path
from struct import unpack_from
import subprocess

if not __debug__:
    raise RuntimeError("assertions must be enabled")
base = 0x20010000
image = Path("probe.bin").read_bytes()
elf = Path("probe.elf").read_bytes()
assert elf[:6] == b"\x7fELF\x01\x01" and unpack_from("<HH", elf, 16) == (2, 40)
entry, phoff = unpack_from("<II", elf, 24)
size, count = unpack_from("<HH", elf, 42)
loads = [unpack_from("<8I", elf, phoff + i * size) for i in range(count)]
[(_, off, vma, lma, filesz, memsz, flags, align)] = [p for p in loads if p[0] == 1]
assert vma == lma == base and filesz == memsz == len(image) and flags == 5
assert image == elf[off:off+filesz] and 512 < filesz <= 0x7000 and not filesz % 4
symbols = {name: int(addr,16) for addr, kind, name in
           (l.split() for l in Path("probe.nm").read_text().splitlines())}
v = unpack_from("<128I", image)
assert entry == v[1] == 0x20010201 == (symbols["Reset_Handler"] | 1)
assert v[0] == symbols["__stack_top"] == 0x20018000 and not v[0] % 8
assert base == symbols["vectors"] and not base % 512
assert base + filesz == symbols["__image_end"] <= symbols["__status"] == 0x20017000
assert symbols["__stack_limit"] == v[0]-2048 > symbols["__status"]+4
for index in range(2,128):
    if index in (7,8,9,10,13) or index >= 98:
        assert v[index] == 0
    else:
        assert v[index] == (symbols["Stop_Handler"] | 1)
        assert base+512 <= v[index]-1 < base+filesz
assert image[512:514] == b"\x72\xb6"  # cpsid i
su = [line.split() for line in Path("probe.su").read_text().splitlines()]
assert su and all(row[-1] == "static" for row in su)
# Conservative: all C frames twice, plus two exception frames. No recursion.
budget = 2*sum(int(row[-2]) for row in su) + 2*112
assert budget < 2048
print(f"ELF single SRAM PT_LOAD / BIN / HEX roundtrip OK, {filesz} bytes, last {base+filesz-1:#x}")
print(f"128 vector words OK, MSP={v[0]:#x} Thumb={entry:#x} fault={v[2]:#x} stack estimate={budget}/2048 B")

def decode(fail):
    env = {"LC_ALL":"C"}
    if fail:
        env[fail] = "1"
    # Exact expected pins and transition order, independent of the C constants.
    lines = iter(subprocess.check_output(["./trace"],env=env).splitlines())
    for line in lines:
        if not line.startswith(b"P "):
            yield line.decode()
            continue
        assert line in (b"P 1 2 0", b"P 1 2 1")
        is_data = line.endswith(b"1")
        assert next(lines) == b"P 2 13 0"
        value = 0
        for _ in range(8):
            assert next(lines) == b"P 1 0 0"
            mosi = next(lines)
            assert mosi in (b"P 5 11 0", b"P 5 11 1")
            value = value*2 + mosi.endswith(b"1")
            assert next(lines) == b"P 1 0 1"
        assert next(lines) == b"P 2 13 1" and next(lines) == b"P 1 2 1"
        yield (is_data, value)

def check(fail=None):
    events = decode(fail)
    def expect(value):
        actual = next(events)
        assert actual == value, (actual, value)
    def cmd(*values):
        for value in values:
            expect((False, value))
    def raster():
        pixels = set()
        for p in range(8):
            cmd(0xb0+p, 2, 16)
            for x in range(128):
                data, value = next(events)
                assert data
                for bit in range(8):
                    if value & (1 << bit):
                        pixels.add((x,p*8+bit))
        return pixels
    expect("S 100")
    if fail == "FAIL_CLOCK":
        expect("S e001")
        assert next(events,None) is None
        return
    expect("G")
    expect("W 150")
    cmd(*bytes.fromhex("ae 02 10 40 81 48 a1 c8 a6 a8 3f d3 00 d5 80 d9 f1 da 12 db 40 20 02 8d 14 a4 a6"))
    assert not raster()
    all_xy = {(x,y) for x in range(128) for y in range(64)}
    expected = [{(x,y) for x,y in all_xy if 24 <= x < 104 and start <= y < start+8}
                for start in (4,28,52)]
    expected.append({(x,y) for x,y in all_xy if any(a<=x<a+8 for a in (12,44,76,108))})
    grid = {(x,y) for x,y in all_xy if (x//8+y//8)%2 == 1}
    expected.extend([grid, all_xy-grid, set()])
    frames = []
    for i in range(1 if fail else 14):
        index = i % 7
        tag = i//7 * 16 + index
        frame = raster()
        assert frame == expected[index]
        frames.append(frame)
        expect(f"S {0x300+tag:x}")
        cmd(0xaf)
        expect("W 900")
        cmd(0xae)
        if not fail:
            expect(f"S {0x200+tag:x}")
            expect("W 1300")
    assert not raster()
    cmd(0x8d, 0x10, 0xae)
    expect("T")
    expect("S e002" if fail else "S 600d")
    assert next(events,None) is None
    if not fail:
        assert frames[:7] == frames[7:]
        counts = [len(f) for f in frames[:7]]
        assert counts == [640,640,640,2048,4096,4096,0]
        peak = max(sum(pt in frame for frame in frames) for pt in all_xy)
        assert peak == 6
        print("SPI: DC PB2 / CS PC13 / CLK PB0 / DIN PF11; 14 phases; pixels",counts)
        print("2 passes; peak per pixel <= 5400/30800 ms; nominal ON window 900 ms; final clear + OFF")
        # Render measured bits as monochrome text, never as a guessed panel hue.
        with open("frames.txt","w",encoding="ascii") as out:
            for i, f in enumerate(frames[:7]):
                print(f"FRAME {i} ({len(f)} pixels)",file=out)
                for y in range(64):
                    print("".join("#" if (x,y) in f else "." for x in range(128)),file=out)
for case in (None, "FAIL_TIMER", "FAIL_CLOCK"):
    check(case)
    print("Trace OK:", case or "normal")
print("3/3 host scenarios, 0 failures")
