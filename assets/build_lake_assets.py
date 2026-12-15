"""Build the two base ice meshes and three lake textures."""
import argparse
import hashlib
import math
import random
import struct
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

from PIL import Image, ImageDraw
from lake_material import bake


MESH_SHA256 = "98f3d075d89e82ddf3a8a39d430bbe539521a5141e9ca0aee4260330e10c484f"
TEXDIR = r"textures\Snowrim\Lakes"
CRACK_TEXTURE_SIZE = 2048


def sized(data):
    return struct.pack("<I", len(data)) + data


def texture_set(diffuse):
    slots = [f"{TEXDIR}\\{diffuse}", f"{TEXDIR}\\ice_clear_n.dds"] + [""] * 7
    return struct.pack("<I", len(slots)) + b"".join(sized(slot.encode()) for slot in slots)


def mesh(original, cracked):
    # Preserve the original's verified Havok and geometry blocks. An intact
    # sheet is opaque and writes depth. Only the local fissures use blending.
    if hashlib.sha256(original).hexdigest() != MESH_SHA256:
        raise ValueError("Unexpected source mesh; use ice_surface_tile_01.nif from the source archive")
    count_pos = original.index(b"\n") + 10
    count, = struct.unpack_from("<I", original, count_pos)
    c = count_pos + 8
    for _ in range(3):
        c += 1 + original[c]
    type_count, = struct.unpack_from("<H", original, c)
    c += 2
    types = []
    for _ in range(type_count):
        size, = struct.unpack_from("<I", original, c)
        types.append(original[c+4:c+4+size].decode())
        c += 4 + size
    prefix = bytearray(original[:c])
    indexes = list(struct.unpack_from(f"<{count}H", original, c))
    c += 2 * count
    sizes = struct.unpack_from(f"<{count}I", original, c)
    c += 4 * count
    strings_pos = c
    strings, _ = struct.unpack_from("<II", original, c)
    c += 8
    for _ in range(strings):
        c += 4 + struct.unpack_from("<I", original, c)[0]
    groups, = struct.unpack_from("<I", original, c)
    c += 4 + groups * 4
    strings_section = original[strings_pos:c]
    blocks = []
    for length in sizes:
        blocks.append(bytearray(original[c:c+length]))
        c += length
    expected = ("BSFadeNode", "BSTriShape", "BSLightingShaderProperty", "BSShaderTextureSet", "NiAlphaProperty")
    assert tuple(types[indexes[i]] for i in (0,7,8,9,10)) == expected
    base, shader = blocks[7], blocks[8]
    assert struct.unpack_from("<II",base,92)==(8,10)
    struct.pack_into("<I",base,96,0xffffffff)  # No NiAlphaProperty on the ice body.
    struct.pack_into("<I",shader,20,1|8|16)   # ZBUFFER_WRITE, NO_FADE, DOUBLE_SIDED
    struct.pack_into("<f",shader,88,.32)        # Spec_Str
    blocks[9] = texture_set("ice_clear_d.dds")
    if cracked:
        overlay = bytearray(base)
        # A named second leaf sits just above the ice and keeps tile-local UV.
        struct.pack_into("<I",overlay,0,0)
        struct.pack_into("<f",overlay,24,1.0)
        struct.pack_into("<II",overlay,92,count+1,10)
        decal_shader=bytearray(shader)
        struct.pack_into("<I",decal_shader,20,8|16)
        struct.pack_into("<I",decal_shader,40,count+2)
        assert struct.unpack_from("<III",blocks[0],76)==(1,7,0)
        blocks[0][76:] = struct.pack("<IIII",2,7,count,0)
        blocks.extend([overlay,decal_shader,texture_set("ice_cracked_d.dds")])
        indexes.extend(indexes[7:10])
    count=len(blocks)
    struct.pack_into("<I",prefix,count_pos,count)
    header = struct.pack(f"<{count}H{count}I",*indexes,*(len(x) for x in blocks))
    return b"".join([prefix,header,strings_section,*blocks,original[c:]])


def compress(image, name, fmt, texconv, out):
    with TemporaryDirectory() as temp:
        path = Path(temp)/(name+".png")
        image.save(path)
        subprocess.run([str(texconv), "-nologo", "-y", "-m", "0", *(["-srgbi"] if fmt.endswith("_SRGB") else []), "-f", fmt,
                        "-o", str(out), str(path)], check=True)


def cracked_texture(texconv, output):
    w = h = CRACK_TEXTURE_SIZE
    core, rim = (Image.new("L", (w, h), 0) for _ in range(2))
    core_pen, rim_pen = ImageDraw.Draw(core), ImageDraw.Draw(rim)
    rng = random.Random(187367)
    origin = (w / 2, h / 2)

    def fissure(start, angle, length, steps, width, branches):
        x, y = start
        for i in range(steps):
            angle += rng.uniform(-.24, .24)
            distance = length / steps * rng.uniform(.83, 1.17)
            nx, ny = x + math.cos(angle)*distance, y + math.sin(angle)*distance
            fade = 1 - i / steps
            thickness = max(1, round(width*fade))
            rim_pen.line((x-2, y-2, nx-2, ny-2), fill=round(120+92*fade), width=thickness+3)
            core_pen.line((x, y, nx, ny), fill=round(138+96*fade), width=thickness)
            if branches and i in (2, 5):
                fissure((nx, ny), angle+rng.choice((-1,1))*rng.uniform(.55,1.04),
                        length*rng.uniform(.19,.34), 5, width*.48, False)
            x, y = nx, ny

    # Several short edges surround the impact chip. Unequal rays terminate
    # at different corners instead of converging on a single symmetric point.
    ox, oy = origin
    chip = [(ox-10,oy-3), (ox-4,oy-9), (ox+7,oy-5),
            (ox+12,oy+3), (ox+1,oy+7), (ox-7,oy+5)]
    rim_pen.polygon([(x-2,y-2) for x,y in chip], fill=219)
    core_pen.line(chip+[chip[0]], fill=230, width=3)
    for corner, angle in ((3,.11),(4,.94),(4,1.83),(5,2.69),
                          (0,3.17),(1,4.14),(2,5.37)):
        fissure(chip[corner], angle+rng.uniform(-.14,.14),
                w*rng.uniform(.21,.40), 11, rng.uniform(7.5,11.5), True)
    lip = Image.new("RGBA", (w,h), (202,217,218,0))
    lip.putalpha(rim)
    dark = Image.new("RGBA", (w,h), (43,64,70,0))
    dark.putalpha(core)
    compress(Image.alpha_composite(lip,dark), "ice_cracked_d", "BC7_UNORM_SRGB", texconv,output)


def build(ice_ng, texconv, out):
    original = (ice_ng / "docs/distribution/meshes/IceNG/ice/ice_surface_tile_01.nif").read_bytes()
    texout = out / "textures/Snowrim/Lakes"
    meshout = out / "meshes/Snowrim/Lakes"
    texout.mkdir(parents=True, exist_ok=True)
    meshout.mkdir(parents=True, exist_ok=True)
    bake(Path(__file__).parent / "materials", texout, texconv, compress)
    cracked_texture(texconv, texout)
    for state in ("clear", "cracked"):
        (meshout/f"lake_{state}.nif").write_bytes(mesh(original,state=="cracked"))


if __name__ == "__main__":
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("ice_ng","texconv","output"):
        p.add_argument(name,type=Path)
    args=p.parse_args()
    build(args.ice_ng,args.texconv,args.output)
