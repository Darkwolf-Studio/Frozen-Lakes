"""Bake the moving seasonal shoreline and its matching physical openings."""
from pathlib import Path
import math
import random

from shapely.geometry import Polygon
from shapely.geometry.polygon import orient
from shapely.ops import unary_union

from build_edges import write_geometry
from build_openings import SQUARE, cap_mesh, opening


# Clockwise names are avoided here: corners go counterclockwise from southwest.
CORNERS = ((-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5))
SIDES = ((0., -.5), (.5, 0.), (0., .5), (-.5, 0.))
INWARD = ((0., 1.), (-1., 0.), (0., -1.), (1., 0.))
FRONT_VARIANT_BASE = 64


def contour_arc(start, end, key):
    """Meet either neighbor exactly at the midpoint, perpendicular to its edge."""
    a, b = SIDES[start], SIDES[end]
    dx, dy = b[0] - a[0], b[1] - a[1]
    length = math.hypot(dx, dy)
    rng = random.Random(59273 * key + 877 * start + 1429 * end)
    enter_span, exit_span = rng.uniform(.18, .29), rng.uniform(.18, .29)
    c = tuple(a[i] + INWARD[start][i] * enter_span for i in range(2))
    d = tuple(b[i] + INWARD[end][i] * exit_span for i in range(2))
    broad_bend = rng.uniform(-.103, .103)
    phase = rng.uniform(0, math.tau)
    roughness = rng.uniform(.012, .024)
    points = []
    for k in range(1, 12):
        t = k / 12
        u = 1 - t
        # Taper both the deflection and its derivative at shared boundaries.
        offset = math.sin(math.pi * t) ** 2 * (
            broad_bend + .037 * math.sin(math.tau * t + phase) + rng.uniform(-roughness, roughness))
        xy = [u**3 * a[i] + 3*u*u*t * c[i] + 3*u*t*t * d[i] + t**3 * b[i] for i in range(2)]
        points.append((round(xy[0] - offset * dy / length, 5), round(xy[1] + offset * dx / length, 5)))
    return points


def front_polygons(key):
    """One contour for each connected run of frozen corners, in local tile space."""
    mask = key & 15
    solid = [bool(mask & 1 << i) for i in range(4)]
    polygons = []
    for first in range(4):
        if not solid[first] or solid[(first-1) % 4]:
            continue
        entry = (first-1) % 4
        ring = [SIDES[entry]]
        i = first
        while solid[i]:
            ring.append(CORNERS[i])
            if not solid[(i+1) % 4]:
                break
            i = (i+1) % 4
        ring.append(SIDES[i])
        ring.extend(contour_arc(i, entry, key))
        poly = orient(Polygon(ring), sign=1)
        assert poly.is_valid and .001 < poly.area < 1 and SQUARE.covers(poly)
        polygons.append(poly)
    assert len(polygons) == (2 if mask in (5, 10) else 1)
    assert len(polygons) == 1 or polygons[0].disjoint(polygons[1])
    return polygons


def ring_text(poly):
    return ';'.join(f'{x:.5f},{y:.5f}' for x,y in list(poly.exterior.coords)[:-1])


def build(data):
    sidecars = data / 'SKSE/Plugins'
    holes_file = sidecars / 'FrozenLakeHoles.tsv'
    # Repeated builds keep every pre-existing damage/outlet FormID.
    hole_rows = [r for r in holes_file.read_text(encoding='ascii').splitlines()
                 if r.startswith('#') or (r.strip() and int(r.split()[0]) < FRONT_VARIANT_BASE)]
    next_id = 1 + max(int(r.split()[4], 16) for r in hole_rows if not r.startswith('#'))
    keys = [mask + 16 * variation for variation in range(2) for mask in range(1, 15)]
    if next_id + len(keys) * 20 > 0x1000:
        raise ValueError('Not enough light-plugin FormIDs to bake seasonal meshes')
    front_rows = ['# key clearFormHex crackedFormHex meshPath solidContoursXY']
    meshes = data / 'meshes/Snowrim/Lakes'
    for key in keys:
        polys = front_polygons(key)
        sheet = unary_union(polys)
        points, faces = cap_mesh(sheet)
        clear_id = next_id
        model = f'Fronts\\front_{key}'
        write_geometry(meshes / f'{model}.nif', points, faces)
        write_geometry(meshes / f'{model}_cracked.nif', points, faces, cracked=True)
        next_id += 2
        front_rows.append(f'{key}\t0x{clear_id:03X}\t0x{clear_id+1:03X}\tSnowrim\\Lakes\\{model}.nif\t' +
                          '|'.join(ring_text(p) for p in polys))
        for style in range(2):
            for anchor in range(9):
                hole = opening(style, anchor, 0)
                remaining = sheet.difference(hole)
                if sheet.area - remaining.area < 1e-10:
                    form, rim = clear_id, model
                else:
                    form = next_id
                    next_id += 1
                    rim = f'Openings\\hole_{form:04x}'
                    verts, tris = cap_mesh(remaining)
                    write_geometry(meshes / f'{rim}.nif', verts, tris)
                hole_rows.append(f'{FRONT_VARIANT_BASE+key}\t{style}\t{anchor}\t0\t0x{form:03X}\t'
                                 f'Snowrim\\Lakes\\{rim}.nif\t{ring_text(hole)}')
    (sidecars / 'FrozenLakeFronts.tsv').write_text('\n'.join(front_rows)+'\n', encoding='ascii', newline='\n')
    holes_file.write_text('\n'.join(hole_rows)+'\n', encoding='ascii', newline='\n')


if __name__ == '__main__':
    import argparse
    import sys
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('data', type=Path)
    parser.add_argument('pynifly', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.pynifly))
    build(args.data)
