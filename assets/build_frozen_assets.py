"""Build the standalone ESL-flagged lake plugin and stage only its runtime assets.

Pass the prepared lake art, map, and distant-geometry Data directories with
repeated --data arguments, or a single Data directory containing those assets.
"""
import argparse
import math
from pathlib import Path, PurePosixPath
import shutil
import struct


LAKE = PurePosixPath("Snowrim/Lakes")
SEASONS_FILE = "Seasons/FrozenLakes_SNOW.ini"
WINTER_FILE = "Seasons/FrozenLakes_WIN.ini"

# The steaming water is an animated mesh above the water plane. Its rim and
# the mineral bed use separate records. Do not exempt ordinary rocks or snow.
HOT_WATER = (0xF0469, 0xF046A, 0xF046B)
HOT_RIMS = (0x52B86, 0x3B4D9, 0x713C6, 0x7D44F)


def winter_pools():
    # Override the automatic LSnow01 substitution only for the mineral bed.
    return (b"; Keep the hot spring bed visible through shallow water.\n"
            b"[LandTextures]\n0x8F998~Skyrim.esm|0x8F998~Skyrim.esm\n")


TABLES = {
    "FrozenLakes.tsv": "SnowrimLakes.tsv",
    "FrozenLakeEdges.tsv": "SnowrimLakeEdges.tsv",
    "FrozenLakeHoles.tsv": "SnowrimLakeHoles.tsv",
    "FrozenLakeBasins.tsv": "FrozenLakeBasins.tsv",
    "FrozenLakeFronts.tsv": "FrozenLakeFronts.tsv",
}
TEXTURES = ("ice_clear_d.dds", "ice_clear_n.dds", "ice_cracked_d.dds")


def find(roots, relative, fallback=None):
    for path in (relative, fallback):
        if path:
            matches = [root / path for root in roots if (root / path).is_file()]
            if len(matches) > 1:
                raise ValueError(f"Ambiguous input: {path} in {matches}")
            if matches:
                return matches[0]
    raise FileNotFoundError(relative)


def rows(text):
    for line in text.splitlines():
        if line.strip() and not line.lstrip().startswith("#"):
            yield line.split()


def models(tables):
    far = set()
    tiles = set()
    for x, y, z, world, *placed in rows(tables["FrozenLakes.tsv"]):
        x, y = int(x), int(y)
        if (world, x, y) in tiles or not math.isfinite(float(z)) or len(placed) > 1:
            raise ValueError(f"Invalid lake tile {world} {x} {y}")
        tiles.add((world, x, y))
        plugin, local = world.split("|")
        far.add(LAKE / "Distant" / f"{plugin.lower()}_{int(local, 16):x}" / f"{x//16}_{y//16}.nif")

    seasonal_tiles = set()
    basins = {}
    for world, x, y, basin, climate, rank in rows(tables["FrozenLakeBasins.tsv"]):
        tile = world, int(x), int(y)
        basin = int(basin)
        if (tile not in tiles or tile in seasonal_tiles or not 1 <= basin <= 0x7fffffff
                or climate not in {"mild", "cold", "arctic"} or not 0 <= int(rank) <= 255
                or basins.setdefault(basin, (world, climate)) != (world, climate)):
            raise ValueError(f"Invalid seasonal basin tile {tile}")
        seasonal_tiles.add(tile)
    if seasonal_tiles != tiles:
        raise ValueError("Seasonal basin coverage does not match the lake map")

    forms = {0x800: ("FrozenLakesIceClear", LAKE / "lake_clear.nif"),
             0x801: ("FrozenLakesIceCracked", LAKE / "lake_cracked.nif")}
    outlets = set()
    variants = {}
    for world, x, y, variant, dx, dy, *front in rows(tables["FrozenLakeEdges.tsv"]):
        tile = world, int(x), int(y)
        variant, dx, dy = int(variant), int(dx), int(dy)
        profile = (dx, dy, *(int(h) for h in front))
        if (tile not in tiles or tile in outlets or variant < 0 or len(front) != 5
                or abs(dx) + abs(dy) != 1 or variants.setdefault(variant, profile) != profile):
            raise ValueError(f"Invalid outlet {tile}")
        outlets.add(tile)
    if set(variants) != set(range(len(variants))):
        raise ValueError("Non-contiguous outlet variants")
    for variant in variants:
        for state, (label, suffix) in enumerate((("Clear", ""), ("Cracked", "_cracked"))):
            forms[0x802 + 2*variant + state] = (
                f"FrozenLakesOutlet{variant}{label}", LAKE / "Outlets" / f"edge_{variant}{suffix}.nif")

    if len(variants) > 64:
        raise ValueError("Outlet and seasonal profile IDs would overlap")
    front_keys = set()
    for key, clear, cracked, mesh, contours in rows(tables["FrozenLakeFronts.tsv"]):
        key = int(key)
        path = PurePosixPath(mesh.replace(chr(92), "/"))
        if key in front_keys or path != LAKE / "Fronts" / f"front_{key}.nif":
            raise ValueError(f"Invalid seasonal mesh {key}")
        rings = contours.split("|")
        if len(rings) != (2 if key & 15 in (5, 10) else 1):
            raise ValueError(f"Invalid seasonal polygon count {key}")
        for ring in rings:
            xy = [p.split(",") for p in ring.split(";")]
            if len(xy) < 3 or any(len(p) != 2 or any(not -.5 <= float(v) <= .5 for v in p) for p in xy):
                raise ValueError(f"Invalid seasonal ice outline {key}")
        for local, suffix in ((int(clear,16), ""), (int(cracked,16), "_cracked")):
            if local in forms or not 0x800 <= local <= 0xfff:
                raise ValueError(f"Invalid seasonal static FormID {local:03X}")
            forms[local] = f"FrozenLakesFront{key}{suffix}", path.with_name(path.stem + suffix + ".nif")
        front_keys.add(key)
    if front_keys != {m + 16*v for v in range(2) for m in range(1,15)}:
        raise ValueError("Incomplete seasonal ice outlines")

    profiles = set()
    for edge, kind, anchor, mask, local, mesh, contour in rows(tables["FrozenLakeHoles.tsv"]):
        key = tuple(map(int, (edge, kind, anchor, mask)))
        form = int(local, 16)
        path = PurePosixPath(mesh.replace(chr(92), "/"))
        xy = [point.split(",") for point in contour.split(";")]
        if (key in profiles or not 0x800 <= form <= 0xfff or len(xy) < 3 or
                any(len(point) != 2 or any(not -.501 <= float(v) <= .501 for v in point) for point in xy)):
            raise ValueError(f"Invalid opening {key}")
        profiles.add(key)
        default = f"FrozenLakesOpening{form:04X}", LAKE / "Openings" / f"hole_{form:04x}.nif"
        if forms.setdefault(form, default)[1] != path:
            raise ValueError(f"Opening {key} does not resolve to its model {path}")
    seasonal_edges = [64 + key for key in front_keys]
    expected = {(edge, kind, anchor, mask) for edge in (-1, *variants, *seasonal_edges)
                for kind in range(2) for anchor in range(9)
                for mask in range(16 if edge == -1 else 1)}
    if profiles != expected:
        raise ValueError("Incomplete break and melt profiles")
    return forms, far


def sub(tag, data):
    return struct.pack("<4sH", tag, len(data)) + data


def record(tag, data, flags=0, form=0):
    return struct.pack("<4sIIIIHH", tag, len(data), flags, form, 0, 44, 0) + data


def plugin(forms):
    # Pre-1.6.1130 runtimes reserve the lower half of the light-plugin ID range.
    if not forms or any(not 0x800 <= local <= 0xfff for local in forms):
        raise ValueError("Static FormIDs must stay in the original ESL range 0x800â€“0xFFF")
    body = bytearray()
    for local, (edid, mesh) in sorted(forms.items()):
        path = str(mesh).replace("/", chr(92))
        fields = sub(b"EDID", edid.encode("ascii") + bytes(1))
        fields += sub(b"OBND", struct.pack("<6h", -320, -320, 0, 320, 320, 34))
        fields += sub(b"MODL", path.encode("ascii") + bytes(1))
        fields += sub(b"DNAM", struct.pack("<fI", 90, 0))
        body.extend(record(b"STAT", fields, form=0x01000000 | local))
    header = sub(b"HEDR", struct.pack("<fII", 1.7, len(forms)+1, max(forms)+1))
    header += sub(b"CNAM", b"Frozen Lakes\0")
    header += sub(b"SNAM", b"Walkable lake ice with breakable and meltable surfaces.\0")
    header += sub(b"MAST", b"Skyrim.esm\0") + sub(b"DATA", bytes(8))
    group = struct.pack("<4sI4sIII", b"GRUP", len(body)+24, b"STAT", 0, 0, 0)
    return record(b"TES4", header, flags=0x200) + group + body


def snow_exclusions(forms):
    # Seasons resolves the base STAT before it clones a snow-projected mesh.
    # Runtime FF references and the load-order prefix are not stable IDs.
    lines = ["; Keep the lake surface and its fracture decals on their own materials.", "[Blacklist]"]
    for local, (_, mesh) in sorted(forms.items()):
        if not 0x800 <= local <= 0xfff or not mesh.is_relative_to(LAKE) or ".." in mesh.parts:
            raise ValueError(f"Unexpected ice static {local:X}: {mesh}")
        lines.append(f"0x{local:X}~FrozenLakes.esp")
    lines.append("; Leave the volcanic pools and their warm rims exposed.")
    lines.extend(f"0x{form:X}~Skyrim.esm" for form in HOT_WATER + HOT_RIMS)
    return ("\n".join(lines) + "\n").encode("ascii")


def build(roots, output):
    tables = {}
    for new, old in TABLES.items():
        folder = PurePosixPath("SKSE/Plugins")
        src = find(roots, folder / new, folder / old)
        tables[new] = src.read_text(encoding="utf-8").replace("# Snowrim lake surfaces v1:", "# Frozen Lakes surfaces v1:")
    forms, far = models(tables)
    meshes = {path for _, path in forms.values()} | far
    relatives = [PurePosixPath("meshes") / m for m in sorted(meshes)]
    relatives += [PurePosixPath("textures") / LAKE / t for t in TEXTURES]
    inputs = {p: find(roots, p) for p in relatives}
    for rel, src in inputs.items():
        dst = output / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        if src.resolve() != dst.resolve():
            shutil.copy2(src, dst)
    extras = {f.relative_to(output).as_posix() for f in output.rglob("*")
              if f.is_file() and f.suffix.lower() in (".esp", ".esm", ".esl")} - {"FrozenLakes.esp"}
    if extras:
        raise ValueError(f"Asset staging contains other plugins: {extras}")
    folder = output / "SKSE/Plugins"
    folder.mkdir(parents=True, exist_ok=True)
    for name, contents in tables.items():
        (folder / name).write_bytes(contents.encode("utf-8"))
    (output / "FrozenLakes.esp").write_bytes(plugin(forms))
    seasons = output / SEASONS_FILE
    seasons.parent.mkdir(parents=True, exist_ok=True)
    seasons.write_bytes(snow_exclusions(forms))
    (output / WINTER_FILE).write_bytes(winter_pools())
    print(f"FrozenLakes.esp: {len(forms)} new statics, {len(meshes)} lake meshes, "
          f"{len(TEXTURES)} textures and {len(tables)} tables")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, action="append", required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    build(args.data, args.out)
