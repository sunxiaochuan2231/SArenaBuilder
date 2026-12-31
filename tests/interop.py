"""Compare exported SGPK coordinates with little-endian NBT using StructGenPack's reference reader."""
import sys
from pathlib import Path
import subprocess
import struct

sys.path.insert(0, str(Path(sys.argv[1]) / "reference" / "python"))
from sgpk_reader import Reader
from sgpk_writer import write_sgpk

exe = Path("build/windows/x64/release/streamtest.exe").resolve()
work = Path("work")
work.mkdir(exist_ok=True)
sample = work / "external.sgpk"
palette = [{"name": "minecraft:air", "states":[]}, {"name":"minecraft:stone","states":[]}]
write_sgpk(sample, [{"name":"negative", "size":[63,25,42],"min":[-17,-2,-4],
                   "palette":palette,"grid":[1 if i%17==0 else -1 for i in range(63*25*42)],"edition":2}], 256)
out = subprocess.check_output([exe,sample])
assert b"solid=3892 " in out, out
print(out.decode())
for name, pos in [("bad-index", 48), ("bad-pack", -2)]:
    raw = bytearray(sample.read_bytes())
    raw[pos] ^= 1
    damaged = work / (name+".sgpk")
    damaged.write_bytes(raw)
    assert subprocess.run([exe, damaged]).returncode != 0
print("Rejected damaged header / data")
for filename in sys.argv[2:]:
    original = Path(filename)
    subprocess.run([exe, original], check=True)
    r = Reader(work / (original.stem+".sgpk"))
    grid = r.decode_grid(0)
    # Fixture structures are format 2 with exactly one air entry at palette index 0.
    # The converted palette has an additional structure_void at index 1.
    data = original.read_bytes()
    pos = data.index(b"block_indices")+len("block_indices")
    assert data[pos] == 11
    n, = struct.unpack_from("<i",data,pos+5)
    assert n == len(grid)
    src = memoryview(data)[pos+9:pos+9+n*4].cast("i")
    assert all((new == -1 if old == 0 else new == old+1) for old,new in zip(src,grid))
    print(original.name, "verified", n, "cells")
