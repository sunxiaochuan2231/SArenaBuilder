"""Check the isolated fixture's mirror-X + clockwise 90-degree export with the upstream reader."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(sys.argv[1]) / "reference" / "python"))
from sgpk_reader import Reader
src = Reader(Path("work/SunCourt.sgpk"))
dst = Reader(Path("work/server/mods/SArenaBuilder/structures/Fixture.sgpk"))
a, b = src.decode_grid(0), dst.decode_grid(0)
w, h, d = src.structures[0]["size"]
assert list(dst.structures[0]["size"]) == [d,h,w]
def spec(p, transform):
    states = {s["key"]:s["value"] for s in p["states"]}
    if transform:
        if "weirdo_direction" in states:
            states["weirdo_direction"] = "3210"[int(states["weirdo_direction"])]
        if "pillar_axis" in states:
            axis = states["pillar_axis"]
            states["pillar_axis"] = {"x":"z","z":"x","y":"y"}[axis]
        if "minecraft:corner" in states:
            states["minecraft:corner"] = states["minecraft:corner"].replace("left", "L").replace("right","left").replace("L","right")
    return p["name"], states
pa = [spec(p,True) for p in src.palettes[0]]
pb = [spec(p,False) for p in dst.palettes[0]]
n = 0
for i, code in enumerate(a):
    x, rest = divmod(i,h*d)
    y, z = divmod(rest,d)
    other = b[((d-1-z)*h+y)*w+w-1-x]
    if code <= 0:
        assert other <= 0,(x,y,z,code,other)
    else:
        assert other > 0 and pa[code] == pb[other],(x,y,z,pa[code],pb[other])
        n += 1
print("Export verified:",len(a),"cells,",n,"solid, all states and positions match.")
