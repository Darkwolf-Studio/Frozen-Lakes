"""Assign per-basin freeze order to the lake footprints measured by generate.py."""
from collections import defaultdict, deque
from hashlib import sha256
from pathlib import Path


# Fixed basin IDs are independent of area, water height, sorting and load order.
# Climate is a design class; size is the actual number of mapped tiles in each build.
CATALOG = {
    ("skyrim.esm", 0x3C): {
        "Lake Ilinalta": (1, "mild"),
        "Lake Geir": (2, "mild"),
        "Lake Honrich": (3, "mild"),
        "Lake Yorgrim": (4, "arctic"),
        "Mara's Eye Pond": (5, "cold"),
        "Clearpine Pond": (6, "cold"),
        "Nightgate Inn pond": (7, "arctic"),
        "Fort Neugrad lake": (8, "cold"),
        "Stony Creek Cave lake": (9, "cold"),
        "Sleeping Tree pool": (10, "mild"),
        "Clearspring Tarn": (14, "cold"),
        "Evergreen Grove": (15, "mild"),
        "Enclosed pond at -334,-42": (16, "cold"),
        "Enclosed pond at -476,149": (17, "cold"),
        "Enclosed pond at -67,27": (18, "mild"),
        "Enclosed pond at 310,-8": (19, "cold"),
        "Enclosed pond at 603,-283": (20, "mild"),
    },
    ("dragonborn.esm", 0x800): {
        "Lake Fjalding": (11, "arctic"),
        "Southern Solstheim pond": (12, "cold"),
    },
    ("dawnguard.esm", 0x1DB8): {"Dayspring Canyon lake": (13, "cold")},
}
CLIMATES = {"mild", "cold", "arctic"}
NEIGHBORS = ((1, 0), (-1, 0), (0, 1), (0, -1))


def basin_info(world, label, tiles, custom):
    catalog = CATALOG.get(world, {})
    entry = catalog.get(label)
    if not entry and label.startswith("Enclosed pond at "):
        # Winning landscapes can shift a discovered pond's arithmetic centre.
        # Retain its original ID if the original documented point is still wet.
        for known, value in catalog.items():
            if known.startswith("Enclosed pond at "):
                x, y = map(int, known.rsplit(" ", 1)[-1].split(","))
                if (x, y) in tiles:
                    entry = value
                    break
    if not entry:
        key = f"{world[0]}|{world[1]:X}|{label}".encode("utf-8")
        code = int.from_bytes(sha256(key).digest()[:4], "big")
        entry = (1024 + code % (0x7fffffff - 1024), "cold")
    climate = custom.get((world, label), entry[1])
    if climate not in CLIMATES:
        raise ValueError(f"Unsupported lake climate {climate!r} for {label}")
    return entry[0], climate


def shore_distances(tiles, mouths):
    # A clipped river mouth borders open water. Seed from banks rather than the
    # cut across the channel, then walk inwards without crossing land or islands.
    distance = {}
    for x, y in tiles:
        if (x, y) not in mouths and any((x+dx, y+dy) not in tiles for dx, dy in NEIGHBORS):
            distance[x, y] = 0
    queue = deque(distance)
    while queue:
        x, y = queue.popleft()
        for dx, dy in NEIGHBORS:
            neighbor = (x+dx, y+dy)
            if neighbor in tiles and neighbor not in distance:
                distance[neighbor] = distance[x, y] + 1
                queue.append(neighbor)
    # A disconnected fragment consisting entirely of clipped outlet ice has no
    # measured bank. It belongs at the open-water end of the freeze sequence.
    last = max(distance.values(), default=0) + 1
    for tile in tiles - distance.keys():
        distance[tile] = last
    return distance


def bank_variation(x, y, basin):
    # A coherent secondary order breaks up equal-depth rings along the banks.
    # Integer bilinear interpolation is deterministic on every author machine.
    def height(i, j):
        value = (i*73856093 ^ j*19349663 ^ basin*83492791) & 0xffffffff
        value ^= value >> 16
        return ((value * 0x85ebca77) & 0xffffffff) >> 16

    i, u = divmod(x, 8)
    j, v = divmod(y, 8)
    return ((8-u)*(8-v)*height(i, j) + u*(8-v)*height(i+1, j)
            + (8-u)*v*height(i, j+1) + u*v*height(i+1, j+1))


def bank_ranks(core, fringe):
    """Extend the nearest freeze front under the bank without moving the waterline."""
    ranks = dict(core)
    pending = set(fringe)
    for _ in range(2):
        if not pending:
            break
        layer = {}
        for x, y in pending:
            adjacent = [ranks[x+i, y+j] for i in (-1, 0, 1) for j in (-1, 0, 1)
                        if (x+i, y+j) in ranks]
            if adjacent:
                layer[x, y] = min(adjacent)
        pending.difference_update(layer)
        ranks.update(layer)
    if pending:
        raise ValueError("Bank tile is disconnected from lake water")
    return ranks


def write(path, rows, edges, format_id, custom=None, bank_tiles=()):
    custom = {} if custom is None else custom
    basins = defaultdict(set)
    for (world, x, y), (_, label, _) in rows.items():
        basins[world, label].add((x, y))
    if not set(edges).issubset(rows):
        raise ValueError("Clipped outlets extend beyond the lake map")
    seen = set()
    comments = []
    banks = []
    data = []
    for (world, label), tiles in sorted(basins.items()):
        basin, climate = basin_info(world, label, tiles, custom)
        if basin in seen:
            raise ValueError(f"Duplicate seasonal basin ID {basin} for {label!r}")
        seen.add(basin)
        if any(c in label for c in "\t\r\n"):
            raise ValueError(f"Invalid basin name: {label!r}")
        comments.append((basin, climate, len(tiles), label))
        mouths = {tile for tile in tiles if (world, *tile) in edges}
        # Only the actual lake determines seasonal timing. Counting small
        # extensions under the banks would delay freezing in shallow bays.
        fringe = {(x, y) for x, y in tiles if (world, x, y) in bank_tiles}
        core = tiles - fringe
        distance = shore_distances(core, mouths)
        ordered = sorted(core, key=lambda p: (distance[p], bank_variation(*p, basin), p))
        ranks = {p: (255*i) // max(1, len(core)-1) for i, p in enumerate(ordered)}
        banks.extend((format_id(world), x, y) for x, y in fringe)
        for (x, y), rank in bank_ranks(ranks, fringe).items():
            data.append((format_id(world), x, y, basin, climate, rank))
    lines = ["# Frozen Lakes season map v1",
             "# Tile fields: world gridX gridY basinID climate shoreRank (0=shore, 255=late center)",
             "# Basin fields below: ID climate tileCount name"]
    lines.extend("# basin\t" + "\t".join(map(str, row)) for row in sorted(comments))
    lines.extend("# bank\t" + "\t".join(map(str, row)) for row in sorted(banks))
    lines.extend("\t".join(map(str, row)) for row in sorted(data))
    out = Path(path)
    tmp = out.with_suffix(".tmp")
    tmp.write_bytes(("\n".join(lines) + "\n").encode("utf-8"))
    tmp.replace(out)