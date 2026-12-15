"""Minimal reader for named records, exterior cells and compressed landscape in TES5 plugins."""
import mmap
import struct
import zlib
from pathlib import Path


def plugin_masters(path):
    """Return the file-local form index table, including the plugin itself."""
    with path.open("rb") as stream:
        header = stream.read(24)
        size, = struct.unpack_from("<I", header, 4)
        body = stream.read(size)
    masters = []
    offset = 0
    while offset < len(body):
        tag, length = struct.unpack_from("<4sH", body, offset)
        offset += 6
        if tag == b"MAST":
            masters.append(body[offset:offset + length].rstrip(b"\0").decode("cp1252").lower())
        offset += length
    masters.append(path.name.lower())
    return masters


def records(path, wanted):
    with Path(path).open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
        def scan(start, end, world=0, cell=0):
            pos = start
            while pos < end:
                tag, size, flags, formid = struct.unpack_from("<4sIII", data, pos)
                if tag == b"GRUP":
                    label, kind = flags, formid
                    if size < 24 or pos + size > end:
                        raise ValueError(f"Bad group at {pos}")
                    yield from scan(pos + 24, pos + size, label if kind == 1 else world,
                                    label if kind in (6, 8, 9, 10) else cell)
                    pos += size
                    continue
                if tag in wanted:
                    raw = data[pos + 24:pos + 24 + size]
                    if flags & 0x40000:
                        raw = zlib.decompress(raw[4:])
                    fields = {}
                    i, extended = 0, None
                    while i < len(raw):
                        name, length = struct.unpack_from("<4sH", raw, i)
                        i += 6
                        if name == b"XXXX":
                            extended, = struct.unpack_from("<I", raw, i)
                            i += length
                            continue
                        if extended is not None:
                            length, extended = extended, None
                        fields[name] = raw[i:i + length]
                        i += length
                    yield tag, formid, flags, world, cell, fields
                pos += 24 + size
            if pos != end:
                raise ValueError("Invalid plugin record boundary")
        yield from scan(0, len(data))


def name(fields):
    return fields.get(b"EDID", b"").rstrip(b"\0").decode("utf8", "replace")
