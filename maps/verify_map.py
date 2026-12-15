"""Check real lakes, shore exclusions, object-backed water, and unique native keys."""
from pathlib import Path
from collections import Counter, defaultdict, deque
import sys
from generate import TAMRIEL, SOLSTHEIM, DAYSPRING, format_id


def verify_seasons(path, water, mouths):
    declared, groups, tiles = {}, defaultdict(dict), set()
    fringe = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("# bank\t"):
            _, world, x, y = line.split("\t")
            point = world, int(x), int(y)
            assert point in water and point not in mouths and point not in fringe
            fringe.add(point)
        if line.startswith("# basin\t"):
            _, ident, climate, count, label = line.split("\t")
            assert label and ident not in declared
            declared[ident] = climate, int(count), label
        if not line or line.startswith("#"):
            continue
        world, x, y, ident, climate, rank = line.split("\t")
        key = world, int(x), int(y)
        assert key not in tiles and key in water
        assert climate == declared[ident][0] and climate in {"mild", "cold", "arctic"}
        tiles.add(key)
        groups[world, ident][key[1:]] = int(rank)
    assert tiles == water and set(ident for world, ident in groups) == set(declared)
    for (world, ident), ranks in groups.items():
        assert len(ranks) == declared[ident][1]
        # The under-bank margin inherits the earliest adjacent freeze time
        # one ring at a time. Verify it separately from the lake's rank bands.
        margin = {p for p in ranks if (world, *p) in fringe}
        core = {p: rank for p, rank in ranks.items() if p not in margin}
        active = set(core)
        for _ in range(2):
            layer = set()
            for p in margin:
                x, y = p
                adjacent = [ranks[x+i, y+j] for i in (-1, 0, 1) for j in (-1, 0, 1)
                            if (x+i, y+j) in active]
                if adjacent:
                    assert ranks[p] == min(adjacent), (world, ident, p)
                    layer.add(p)
            active.update(layer)
            margin.difference_update(layer)
        assert not margin and core
        ranks = core
        n = len(ranks)
        assert sorted(ranks.values()) == [255*i // max(1, n-1) for i in range(n)]
        neighbors = ((-1, 0), (1, 0), (0, -1), (0, 1))
        banks = {p for p in ranks if (world, *p) not in mouths and
                 any((p[0]+dx, p[1]+dy) not in ranks for dx, dy in neighbors)}
        queue = deque(banks)
        distance = dict.fromkeys(banks, 0)
        while queue:
            x, y = queue.popleft()
            for dx, dy in neighbors:
                point = x+dx, y+dy
                if point in ranks and point not in distance:
                    distance[point] = distance[x, y]+1
                    queue.append(point)
        bands = defaultdict(list)
        last = max(distance.values(), default=0)+1
        for point, rank in ranks.items():
            bands[distance.get(point, last)].append(rank)
        previous = -1
        for d in sorted(bands):
            assert min(bands[d]) >= previous, (world, ident, d)
            previous = max(bands[d])
    print(len(groups), "seasonal basins with complete shore-to-center coverage")


def verify(path):
    rows={}
    refs=Counter()
    for line in path.read_text().splitlines():
        if line.startswith('#') or not line.strip():
            continue
        x,y,z,world,*source=line.split('\t')
        key=(world,int(x),int(y))
        assert key not in rows and len(source)<=1
        rows[key]=float(z)
        if source:
            assert int(source[0].split('|0x')[1],16)>0
            refs[source[0]]+=1
    tr,sr,dy=map(format_id,(TAMRIEL,SOLSTHEIM,DAYSPRING))
    for world,x,y,height in [(tr,-118,-163,600),(tr,300,-203,10624),(tr,523,-304,10624),
                               (tr,275,124,-8725),(tr,339,27,-9550),(tr,-340,294,-7729),
                               (tr,241,148,-6600),(tr,117,-295,12608),(tr,542,-77,-3400),
                               (tr,-124,-58,-5980),(sr,209,195,4800),(dy,-9,-39,-5000)]:
        assert (world,x,y) in rows and abs(rows[world,x,y]-height)<.01,(world,x,y)
    # Explicit river reaches: Riverwood, mid Treva, White River east of the lake,
    # and Karth. Also an offshore point and a volcanic hot spring.
    for x,y in [(78,-122),(351,-269),(10,-180),(-415,-10),(-100,500),(421,-83)]:
        assert (tr,x,y) not in rows,(x,y)
    assert any(world==tr and abs(z-8859.5127)<.01 for (world,x,y),z in rows.items())
    assert any(world==tr and abs(z+962.3383)<.01 for (world,x,y),z in rows.items())
    assert len(refs)>=3 and len(rows)>10000
    mouth_rows = path.with_name("FrozenLakeEdges.tsv").read_text().splitlines()
    mouths = {(f[0], int(f[1]), int(f[2])) for line in mouth_rows
              if line and not line.startswith("#") for f in [line.split()]}
    assert mouths <= rows.keys()
    verify_seasons(path.with_name("FrozenLakeBasins.tsv"), set(rows), mouths)
    print(len(rows), 'unique tiles', len(refs), 'placed-water references')


if __name__=='__main__':
    verify(Path(sys.argv[1]))
