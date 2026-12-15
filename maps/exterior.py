"""Read winning exterior water levels and landscape heightfields from local game files."""
from dataclasses import dataclass
from pathlib import Path
import struct
import numpy as np
from esm import name, plugin_masters, records


@dataclass
class Cell:
    name: str
    x: int
    y: int
    level: float
    water: tuple | None
    flags: int
    location: tuple | None


def load(paths, worlds):
    world_data, cells, land, water_types, locations = {}, {}, {}, {}, {}
    cell_names = {}
    for path in map(Path, paths):
        deps = plugin_masters(path)
        def form(raw):
            if isinstance(raw, bytes):
                raw = int.from_bytes(raw, "little")
            if not raw:
                return None
            return deps[raw >> 24], raw & 0xffffff
        for kind, raw, flags, wrld, owner, fields in records(path, {b'WRLD',b'CELL',b'LAND',b'WATR',b'LCTN'}):
            fid = form(raw)
            w = form(wrld)
            if kind == b'WRLD':
                if name(fields) in worlds or fid in world_data:
                    if flags & 0x20:
                        world_data.pop(fid, None)
                        continue
                    if b'DNAM' in fields:
                        world_data[fid] = (name(fields), struct.unpack_from('<ff',fields[b'DNAM'])[1], form(fields.get(b'NAM2',b'')))
            elif kind == b'WATR':
                water_types[fid] = name(fields)
            elif kind == b'LCTN':
                locations[fid] = name(fields)
            elif kind == b'CELL' and w in world_data and b'XCLC' in fields:
                x,y = struct.unpack_from('<ii',fields[b'XCLC'])
                key=(w,x,y)
                cell_names[fid]=key
                if flags & 0x20:
                    cells.pop(key, None)
                    continue
                level = struct.unpack_from('<f', fields.get(b'XCLW', b'\xff\xff\x7f\x7f'))[0]
                cells[key] = Cell(name(fields),x,y,level,form(fields.get(b'XCWT',b'')),
                                  int.from_bytes(fields.get(b'DATA',b''),'little'),form(fields.get(b'XLCN',b'')))
            elif kind == b'LAND' and w in world_data:
                key = cell_names.get(form(owner))
                if key is None:
                    continue
                if flags & 0x20 or b'VHGT' not in fields:
                    land.pop(key,None)
                    continue
                f = fields[b'VHGT']
                base, = struct.unpack_from('<f',f)
                heights = np.frombuffer(f,dtype=np.int8,count=1089,offset=4).reshape(33,33).astype(np.float32)
                heights[:,0] = base + heights[:,0].cumsum()
                land[key] = 8 * heights.cumsum(axis=1)
    return world_data,cells,land,water_types,locations
