"""Build the Frozen Lakes desktop, source and optional VR downloads."""
import argparse
import configparser
import hashlib
import importlib.util
import os
import shutil
import struct
import tempfile
from pathlib import Path
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

HERE = Path(__file__).resolve().parent
DOCS = "Docs/Frozen Lakes"
VERSION = "1.0.6"
RUNTIME_VERSION = "1.0.5"
DEFAULTS = "runtime/Data/SKSE/Plugins/FrozenLakes.ini"
ICE_DATA = "runtime/Data/SKSE/Plugins"
ICE_SHADER_DATA = "SKSE/Plugins/FrozenWater/"
# The ice shader loads every one of these at data load and stays off if any is missing
ICE_FILES = ("IcePiece.cso", "IcePiece Spec.cso", "IcePiece Opaque.cso", "IcePiece Opaque Spec.cso", "IceShore.cso", "IceShore Spec.cso", "cracks.dds", "bubbles.dds", "skin.dds", "floes.dds", "drift.dds")
# Bytes per 4 x 4 block of the compressed formats the shader's loader reads, and per texel of the plain ones (DXGI numbers): exactly the
# formats Dds::SizeOf in runtime/src/FrozenWater/Dds.cpp knows, so a field the runtime would refuse never ships
DDS_BLOCK = {71: 8, 80: 8, 77: 16, 83: 16, 84: 16, 98: 16}
DDS_TEXEL = {28: 4, 10: 8, 11: 8, 13: 8}
SOURCE_ARCHIVE = f"Frozen-Lakes-{VERSION}-Source.zip"
VR_ARCHIVE = f"Frozen-Lakes-{VERSION}-VR-Patch.zip"
UPSTREAM_NOTICES = (
    "CommonLibSSE-GPL", "CommonLibSSE-exceptions", "CommonLibSSE-legacy-MIT",
    "OpenVR", "SKSE-Menu-Framework-SDK", "Splashes-of-Skyrim", "directxmath",
    "directxtk", "fmt", "nlohmann-json", "rapidcsv", "simpleini", "spdlog",
    "toml11", "xbyak",
)


def add(z, name, path):
    entry = ZipInfo(name, (2026, 12, 12, 0, 0, 0))
    entry.compress_type = ZIP_DEFLATED
    with path.open("rb") as src, z.open(entry, "w") as dst:
        shutil.copyfileobj(src, dst, 1024 * 1024)


def runtime_files(assets, source, staging):
    # Derive the manifest from the same lake maps and static forms used by the game.
    path = source / "assets/build_frozen_assets.py"
    spec = importlib.util.spec_from_file_location("frozen_lakes_assets", path)
    builder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(builder)
    items = {f"SKSE/Plugins/{name}": assets / "SKSE/Plugins" / name for name in builder.TABLES}
    tables = {p.name: p.read_text(encoding="utf-8") for p in items.values()}
    forms, distant_meshes = builder.models(tables)
    plugin = assets / "FrozenLakes.esp"
    if plugin.read_bytes() != builder.plugin(forms):
        raise ValueError("The staged ESP does not match the lake geometry tables")
    items["FrozenLakes.esp"] = plugin
    # Recompute from the verified ESP manifest even when using pre-patch assets.
    seasons = staging / builder.SEASONS_FILE
    seasons.parent.mkdir(parents=True, exist_ok=True)
    seasons.write_bytes(builder.snow_exclusions(forms))
    items[builder.SEASONS_FILE] = seasons
    winter = staging / builder.WINTER_FILE
    winter.write_bytes(builder.winter_pools())
    items[builder.WINTER_FILE] = winter
    for mesh in {m for _, m in forms.values()} | distant_meshes:
        key = "meshes/" + mesh.as_posix()
        items[key] = assets / key
    for texture in builder.TEXTURES:
        key = (Path("textures") / builder.LAKE / texture).as_posix()
        items[key] = assets / key
    for key, path in items.items():
        if not path.is_file():
            raise FileNotFoundError(f"Missing referenced lake asset {key}")
    return items


def verify(z, items):
    names = z.namelist()
    if set(names) != set(items) or len({n.lower() for n in names}) != len(names) or z.testzip():
        raise ValueError("Invalid release ZIP")
    for name in names:
        if name.lower().endswith((".zip", ".7z", ".rar", ".tar", ".gz")):
            raise ValueError(f"Nested archive in public download: {name}")
        with z.open(name) as a, items[name].open("rb") as b:
            if hashlib.file_digest(a, "sha256").digest() != hashlib.file_digest(b, "sha256").digest():
                raise ValueError(name)


def verify_game_data(z):
    for name in z.namelist():
        if name.startswith(ICE_SHADER_DATA) and name.endswith(".dds"):
            # The ice shader's own fields: DX10 textures of several formats, read by its own loader
            with z.open(name) as asset:
                data = asset.read()
            verify_ice_texture(name, data)
        elif name.endswith((".nif", ".dds")):
            with z.open(name) as asset:
                verify_game_asset_header(name, asset.read(148))
    esp = z.read("FrozenLakes.esp")
    if esp[:4] != b"TES4" or not (struct.unpack_from("<I", esp, 8)[0] & 0x200):
        raise ValueError("Expected an ESL-flagged standalone plugin")
    end = 24 + struct.unpack_from("<I", esp, 4)[0]
    masters = []
    cursor = 24
    version = None
    while cursor < end:
        field, size = struct.unpack_from("<4sH", esp, cursor)
        cursor += 6
        if field == b"MAST":
            masters.append(esp[cursor:cursor+size].rstrip(b"\0").lower())
        elif field == b"HEDR":
            version = esp[cursor:cursor+4]
        cursor += size
    if version != struct.pack("<f", 1.7):
        raise ValueError("Expected the pre-extended-ESL 1.70 plugin header")
    if masters != [b"skyrim.esm"] or b"SnowrimWinter.esp" in esp or cursor != end:
        raise ValueError("Unexpected master dependency")

    # Validate the shipped exclusions against the plugin, including holes in the ID range.
    tag, size, label = struct.unpack_from("<4sI4s", esp, cursor)
    if tag != b"GRUP" or label != b"STAT" or cursor + size != len(esp):
        raise ValueError("Expected a single lake statics group")
    cursor += 24
    expected = set()
    while cursor < len(esp):
        tag, size, _, form = struct.unpack_from("<4sIII", esp, cursor)
        if tag != b"STAT" or not 0x01000800 <= form <= 0x01000FFF:
            raise ValueError("Unexpected lake static")
        key = f"0x{form & 0xffffff:X}~FrozenLakes.esp"
        if key in expected:
            raise ValueError(f"Duplicate lake static {key}")
        expected.add(key)
        cursor += 24 + size
    pool_forms = (0xF0469, 0xF046A, 0xF046B, 0x52B86, 0x3B4D9, 0x713C6, 0x7D44F)
    expected.update(f"0x{local:X}~Skyrim.esm" for local in pool_forms)
    swaps = [s.strip() for s in z.read("Seasons/FrozenLakes_WIN.ini").decode("ascii").splitlines()
             if s.strip() and not s.lstrip().startswith(";")]
    if swaps != ["[LandTextures]", "0x8F998~Skyrim.esm|0x8F998~Skyrim.esm"]:
        raise ValueError("Expected a winter override for the hot spring bed only")
    lines = z.read("Seasons/FrozenLakes_SNOW.ini").decode("ascii").splitlines()
    entries = [s.strip() for s in lines if s.strip() and not s.lstrip().startswith(";")]
    if (cursor != len(esp) or not expected or entries[:1] != ["[Blacklist]"]
            or len(entries) != len(expected) + 1 or set(entries[1:]) != expected):
        raise ValueError("Seasons exclusions must cover the lake and hot spring statics")


def verify_ice_texture(name, data):
    """A DX10 texture of a format the shader reads, holding every mip its header names."""
    if len(data) < 148 or data[:4] != b"DDS " or data[84:88] != b"DX10":
        raise ValueError(f"{name}: expected a DX10 texture")
    height, width = struct.unpack_from("<II", data, 12)
    if not 0 < width <= 16384 or not 0 < height <= 16384:
        raise ValueError(f"{name}: {width} x {height} is not a texture size the ice shader reads")
    mips = max(struct.unpack_from("<I", data, 28)[0], 1)
    if mips > max(width, height).bit_length():
        raise ValueError(f"{name}: {mips} mips, more than a {width} x {height} texture has")
    fmt = struct.unpack_from("<I", data, 128)[0]
    if fmt not in DDS_BLOCK and fmt not in DDS_TEXEL:
        raise ValueError(f"{name}: DXGI format {fmt} is not one the ice shader reads")
    needed = 0
    for mip in range(mips):
        w, h = max(width >> mip, 1), max(height >> mip, 1)
        needed += ((w + 3) // 4) * ((h + 3) // 4) * DDS_BLOCK[fmt] if fmt in DDS_BLOCK else w * h * DDS_TEXEL[fmt]
    if len(data) - 148 < needed:
        raise ValueError(f"{name}: {len(data) - 148} bytes of texture data, its {mips} mips need {needed}")


def verify_game_asset_header(name, header):
    if name.endswith(".nif"):
        signature = b"Gamebryo File Format, Version 20.2.0.7\n"
        if header.startswith(signature) and len(header) >= len(signature) + 17:
            version, byte_order, user, _, stream = struct.unpack_from("<IBIII", header, len(signature))
            if (version, byte_order, user, stream) == (0x14020007, 1, 12, 100):
                return
        raise ValueError(f"{name}: expected a Skyrim Special Edition stream-100 mesh")
    # The lake diffuse maps are BC7 sRGB. The normal is linear BC7.
    expected = 98 if name.endswith("_n.dds") else 99
    if (len(header) != 148 or header[:4] != b"DDS " or header[84:88] != b"DX10"
            or struct.unpack_from("<I", header, 128)[0] != expected):
        raise ValueError(f"{name}: expected a DX11 BC7 lake texture with DXGI format {expected}")


def verify_runtime(path, vr=False):
    """Read the exported SKSE metadata without executing the candidate DLL."""
    data = path.read_bytes()
    def u32(at):
        return struct.unpack_from("<I", data, at)[0]
    def u16(at):
        return struct.unpack_from("<H", data, at)[0]
    pe = u32(0x3c)
    if data[:2] != b"MZ" or data[pe:pe + 4] != b"PE\0\0" or u16(pe + 4) != 0x8664 or u16(pe + 24) != 0x20b:
        raise ValueError("Expected an x64 Windows runtime")
    first_section = pe + 24 + u16(pe + 20)
    def offset(rva):
        for index in range(u16(pe + 6)):
            section = first_section + index * 40
            base, length, raw = struct.unpack_from("<III", data, section + 12)
            if base <= rva < base + length:
                return raw + rva - base
        raise ValueError("Invalid PE export address")
    exports = offset(u32(pe + 24 + 112))
    addresses, names, ordinals = (offset(address) for address in struct.unpack_from("<III", data, exports + 28))
    entries = {}
    for index in range(u32(exports + 24)):
        start = offset(u32(names + index * 4))
        name = data[start:data.index(b"\0", start)]
        entries[name] = offset(u32(addresses + u16(ordinals + index * 2) * 4))
    if not {b"SKSEPlugin_Version", b"SKSEPlugin_Load", b"SKSEPlugin_Query"} <= entries.keys():
        raise ValueError("Missing SKSE runtime or legacy query export")
    meta = entries[b"SKSEPlugin_Version"]
    expected = VERSION if vr else RUNTIME_VERSION
    major, minor, patch = map(int, expected.split("."))
    packed = major << 24 | minor << 16 | patch << 4
    if (u32(meta), u32(meta + 4), data[meta + 8:meta + 21]) != (1, packed, b"Frozen Lakes\0"):
        raise ValueError(f"Expected Frozen Lakes {expected} in the DLL metadata")
    declared = tuple(v for v in struct.unpack_from("<16I", data, meta + 0x30c) if v)
    vr_host = 1 << 24 | 4 << 16 | 15 << 4
    if vr:
        if declared != (vr_host | 1, vr_host):
            raise ValueError("The VR patch requires the separate 1.4.15-only DLL")
    elif u32(meta + 0x308) != 0 or {vr_host, vr_host | 1}.intersection(declared) or len(declared) < 2:
        raise ValueError("The desktop DLL must declare explicit desktop versions for older SKSE loaders")


def write_player_docs(source, staging):
    guide = staging / "Readme.txt"
    sections = [HERE / "Installation.txt", source / "Compatibility.txt", source / "Coverage.txt"]
    guide.write_text("\n\n".join(p.read_text(encoding="utf-8-sig").strip() for p in sections) + "\n",
                     encoding="utf-8", newline="\n")

    notices = staging / "Licenses.txt"
    credits = [
        ("Frozen Lakes credits", source / "Third-party notices.txt"),
        ("Material credits", source / "assets/materials/Credits.txt"),
        ("Ice NG mesh", source / "Ice NG mesh notice.txt"),
        ("Frozen Lakes code", source / "LICENSE.txt"),
    ]
    credits.extend((name, source / "licenses" / f"{name}.txt") for name in UPSTREAM_NOTICES)
    with notices.open("wb") as output:
        for title, path in credits:
            output.write(f"{title}\n{'=' * len(title)}\n\n".encode("utf-8"))
            output.write(path.read_bytes())
            output.write(b"\n\n")
    return guide, notices


def source_files(source):
    filenames = (
        "Assets-Build.txt", "Compatibility.txt", "Coverage.txt", "Ice NG mesh notice.txt",
        "LICENSE.txt", "Third-party notices.txt", "licenses/Native dependency sources.txt",
        "Read Me.txt", "VR installation.txt", "maps/Coverage.json", "maps/README.txt",
        "assets/materials/Credits.txt", "runtime/CMakeLists.txt", "runtime/Build.ps1",
        "assets/materials/Ice002_4K-JPG_Color.jpg", "assets/materials/Ice002_4K-JPG_NormalDX.jpg",
        "assets/materials/Ice002_4K-JPG_Roughness.jpg", "assets/materials/snow_02_diff_4k.jpg",
        "assets/materials/snow_02_nor_dx_4k.jpg",
        "runtime/README.txt", "runtime/LICENSE.txt", DEFAULTS,
        "dependencies/ports/rapidcsv/portfile.cmake", "dependencies/ports/rapidcsv/vcpkg.json",
        "IceNG-original/docs/distribution/meshes/IceNG/ice/ice_surface_tile_01.nif",
    )
    items = {name: source / name for name in filenames}
    for name in UPSTREAM_NOTICES:
        filename = f"licenses/{name}.txt"
        items[filename] = source / filename
    modules = {
        "assets": ("build_frozen_assets.py", "build_lake_assets.py", "lake_material.py"),
        "distant": ("build_distant.py", "build_edges.py", "build_fronts.py", "build_openings.py"),
        "maps": ("basins.py", "esm.py", "exterior.py", "generate.py", "outlets.py", "seasonal.py", "verify_map.py"),
        "runtime/src": (
            "AmmoImpact.h", "DistantHandoff.h", "DistantIce.cpp", "DistantIce.h", "LakeAlbedo.h",
            "LakeAppearance.cpp", "LakeAppearance.h", "LakeBuild.h", "LakeClimateInput.h", "LakeDraws.h", "LakeEdges.h",
            "LakeGear.cpp", "LakeGear.h", "LakeHoles.h", "LakeMills.cpp", "LakeMills.h", "LakePaths.cpp", "LakePaths.h", "LakePathsModel.h", "LakeShore.h", "LakeStreaming.h", "LakeModel.h", "LakePressure.h", "LakeRuntime.h",
            "LakeSeason.h", "LakeSettings.cpp", "LakeSettings.h", "LakeShock.h", "LakeUV.h", "LakeWater.h",
            "MeleeMesh.h", "MeleeSweep.h", "Plugin.cpp", "SeasonalProviders.h", "StandaloneLakeLighting.h",
        ),
        "runtime/src/FrozenWater": (
            "Base.h", "CellWaters.cpp", "CellWaters.h", "Dds.cpp", "Dds.h", "EspCells.h", "Ice.cpp", "Ice.h", "IceClimate.h", "IceMap.cpp",
            "IceMap.h", "Inflate.h", "WaterKind.h", "WaterTechnique.h",
        ),
        "runtime/shaders": ("IcePiece.hlsl", "IceShore.hlsl"),
        "runtime/shaders/FrozenWater": ("Ice.hlsli", "LakeIce.hlsli", "LakeSnow.hlsli", "ShoreIce.hlsli", "WaterIce.hlsli"),
        "runtime/Data/SKSE/Plugins": ("FrozenWater.ini",),
        "runtime/Data/SKSE/Plugins/FrozenWater": ICE_FILES,
        "runtime/tests": ("AlbedoSample.cpp", "IceCombatTests.cpp", "IceDataTests.cpp", "IlinaltaTests.cpp", "LakeMapSmoke.cpp", "LakeTests.cpp",
                          "MeleeSweepTests.cpp", "MillTests.cpp", "ShoreTests.cpp", "StreamingTests.cpp", "PressureTests.cpp", "RuntimeTests.cpp", "SeasonTests.cpp", "PathTests.cpp", "WeightTests.cpp"),
    }
    for directory, names in modules.items():
        for name in names:
            filename = f"{directory}/{name}"
            items[filename] = source / filename
    items["distribution/package_frozen_lakes.py"] = Path(__file__).resolve()
    items["distribution/Installation.txt"] = HERE / "Installation.txt"
    return items


def write_archive(path, items, game_data=False):
    with ZipFile(path, "w") as z:
        for name, item in sorted(items.items()):
            add(z, name, item)
    with ZipFile(path) as z:
        verify(z, items)
        if game_data:
            verify_game_data(z)


def vr_files(dll, source, notices):
    verify_runtime(dll, vr=True)
    return {"SKSE/Plugins/FrozenLakes.dll": dll,
            f"{DOCS}/VR installation.txt": source / "VR installation.txt",
            f"{DOCS}/Licenses.txt": notices}


def build(assets, dll, source, output, vr_dll=None):
    if source.resolve() in output.resolve().parents:
        raise ValueError("Choose a release output outside the source folder")
    if dll.name != "FrozenLakes.dll":
        raise ValueError("Select the built FrozenLakes.dll")
    verify_runtime(dll)
    defaults = source / DEFAULTS
    config = configparser.ConfigParser()
    with defaults.open(encoding="utf-8-sig") as stream:
        config.read_file(stream)
    if not any(config.get(section, "Mode", fallback="").strip().lower() == "auto" for section in config.sections()):
        raise ValueError("The shipping INI must select automatic seasonal integration")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as staging:
        items = runtime_files(assets, source, Path(staging))
        items["SKSE/Plugins/FrozenLakes.dll"] = dll
        items["SKSE/Plugins/FrozenLakes.ini"] = defaults
        # The ice shader: its compiled pixel shaders, its textures and its settings
        for name in ICE_FILES:
            path = source / ICE_DATA / "FrozenWater" / name
            if not path.is_file():
                raise FileNotFoundError(f"Missing ice shader file {path}")
            items[ICE_SHADER_DATA + name] = path
        items["SKSE/Plugins/FrozenWater.ini"] = source / ICE_DATA / "FrozenWater.ini"
        guide, notices = write_player_docs(source, Path(staging))
        items[f"{DOCS}/Readme.txt"] = guide
        items[f"{DOCS}/Licenses.txt"] = notices
        archives = [(output.name, items, True), (SOURCE_ARCHIVE, source_files(source), False)]
        if vr_dll:
            archives.append((VR_ARCHIVE, vr_files(vr_dll, source, notices), False))
        if len({name.casefold() for name, _, _ in archives}) != len(archives):
            raise ValueError("Choose distinct output filenames for the desktop, source and VR downloads")
        for name, manifest, game_data in archives:
            write_archive(Path(staging) / name, manifest, game_data)
        for name, _, _ in archives:
            os.replace(Path(staging) / name, output.parent / name)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("assets", "dll", "source", "output"):
        cli.add_argument(name, type=Path)
    cli.add_argument("--vr-dll", type=Path, help="Also write the optional VR-only DLL patch alongside the desktop archive")
    args = cli.parse_args()
    build(args.assets, args.dll, args.source, args.output, args.vr_dll)
