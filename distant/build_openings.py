"""Bake the remaining lake sheet, including a physical lip around each opening."""
from functools import lru_cache
import math
import random

import shapely
from shapely.geometry import LineString, Polygon, box
from shapely.geometry.polygon import orient

from outlets import pieces

SQUARE = box(-.5, -.5, .5, .5)
# Adjacent sheets always meet at the same two points on their shared edge.
PORT_WIDTH = .148


def connector(cx, cy, direction, heat):
    dx, dy = direction
    tx, ty = -dy, dx
    start = cx*dx + cy*dy
    lateral = cx*tx + cy*ty
    sides = [[], []]
    steps = 9 if heat else 4
    for i in range(steps+1):
        t = i/steps
        distance = start + (.5-start)*t
        center = lateral * (1-t)**1.25 + .018*math.sin(math.pi*2*t)
        width = min(.494-abs(center), PORT_WIDTH + .030*(1-t) - .020*math.sin(math.pi*t))
        for side, sign in zip(sides, (-1, 1)):
            offset = center + sign*width
            side.append((distance*dx + offset*tx, distance*dy + offset*ty))
    return Polygon(sides[0]+list(reversed(sides[1])))


def fracture(points, anchor):
    """Chip the brittle perimeter between primary fracture corners.

    Each notch opens outwards. The old load-bearing cutout remains clear
    for an actor, and the tile never loses the lip left by the old outline.
    Do this before merging so adjacent damage doesn't redraw existing chips.
    """
    rng = random.Random(0xD138 + anchor)
    result = []
    for (x,y),(u,v) in zip(points,points[1:]+points[:1]):
        dx,dy = u-x,v-y
        length = math.hypot(dx,dy)
        nx,ny = dy/length,-dx/length
        result.append((x,y))
        # Keep a few flat split planes between groups of splinters.
        count = min(6,max(1,int(length / rng.uniform(.031,.058))))
        for k in range(1,count):
            t = (k + rng.uniform(-.26,.26))/count
            a,b = x+dx*t,y+dy*t
            amplitude = min(.040, .44*length*min(t,1.-t), .491-max(abs(a),abs(b)))
            if amplitude < .003: continue
            chip = amplitude*rng.uniform(.1,.32) if k%2==0 else amplitude*rng.uniform(.58,1.)
            result.append((a+nx*chip,b+ny*chip))
    return result


@lru_cache(maxsize=None)
def opening(style, anchor, mask, detailed=True):
    cx, cy = (anchor%3-1)/3, (anchor//3-1)/3
    phase = .77*anchor + .39
    heat = style == 1
    n = (64 if detailed else 32) if heat else 13
    points = []
    for i in range(n):
        angle = math.tau*i/n + phase
        if heat:
            r = .94 + .075*math.sin(3*angle+phase) + .043*math.cos(5*angle-phase)
        else:
            angle += .075*math.sin(i*5.27+phase)
            r = .92 + .135*math.sin(i*2.48+phase) + .080*math.cos(i*4.39-phase)
        # Squeeze the outward flank of off-centre holes into the sheet. This
        # leaves a curved sliver at the edge until the adjoining sheet breaks.
        ux, uy = r*math.cos(angle), r*math.sin(angle)
        x = cx + ux*min(.357, (.498-math.copysign(1,ux)*cx)/1.145)
        y = cy + uy*min(.330, (.498-math.copysign(1,uy)*cy)/1.145)
        points.append((x,y))
    if detailed and not heat:
        points = fracture(points,anchor)
    parts = [Polygon(points)]
    for i, direction in enumerate(((-1,0),(1,0),(0,-1),(0,1))):
        if mask & (1 << i):
            parts.append(connector(cx,cy,direction,heat))
    result = shapely.set_precision(shapely.union_all(parts), .00001)
    assert result.geom_type == 'Polygon' and not result.interiors and result.is_valid
    assert SQUARE.covers(result)
    for i,(dx,dy) in enumerate(((-1,0),(1,0),(0,-1),(0,1))):
        tx,ty=-dy,dx
        end=lambda sign: ((dx+tx*sign)*.5,(dy+ty*sign)*.5)
        side=LineString([end(-1),end(1)])
        crossing=result.intersection(side)
        assert abs(crossing.length-(2*PORT_WIDTH if mask & (1<<i) else 0.))<1e-6
        assert not crossing.length or crossing.centroid.distance(side.centroid)<1e-6
    return orient(result, sign=1)


def cut(sheet,style,anchor,mask):
    hole = opening(style,anchor,mask)
    cap = sheet.difference(hole)
    if sheet is not SQUARE:
        # An existing save names the same outlet/front forms. A splinter
        # touching a formerly missed thin strip must not shift later IDs.
        old = opening(style,anchor,mask,False)
        old_cap = sheet.difference(old)
        if ((sheet.area-old_cap.area < 1e-10) != (sheet.area-cap.area < 1e-10)
                or cap.area < 1e-9):
            return old,old_cap
    return hole,cap


def footprint(profile):
    if profile is None:
        return SQUARE
    return shapely.union_all([Polygon(p) for p in pieces(profile)])


def cap_mesh(cap):
    coords, ids, faces = [], {}, []
    for tri in shapely.constrained_delaunay_triangles(cap).geoms:
        if tri.area < 1e-12:
            continue
        face = []
        for x,y in list(orient(tri, sign=1).exterior.coords)[:3]:
            pt = (round(x,8),round(y,8))
            if pt not in ids:
                ids[pt] = len(coords)
                coords.append(pt)
            face.append(ids[pt])
        faces.append(tuple(face))
    area = sum(Polygon([coords[i] for i in face]).area for face in faces)
    assert math.isclose(area, cap.area, abs_tol=1e-7), (area,cap.area)
    return coords, faces


def build(out, profiles, write_object, first_form):
    families = [(-1,SQUARE)] + [(k,footprint(profiles[k])) for k in sorted(profiles)]
    rows = ['# outlet style bin mask localFormHex meshPath openingOutlineXY']
    created = 0
    for kind, sheet in families:
        for style in range(2):
            for anchor in range(9):
                for mask in range(16 if kind == -1 else 1):
                    hole,cap = cut(sheet,style,anchor,mask)
                    if abs(sheet.area-cap.area) < 1e-10:
                        # This hit bin cannot touch this strip of ice. The
                        # fallback remains exactly the original outlet.
                        form = 0x802 + 2*kind
                        model = f'Outlets\\edge_{kind}'
                    else:
                        form = first_form + created
                        if form > 0xFFF:
                            raise ValueError('Physical lake shapes exceed the ESL FormID budget')
                        assert cap.area > 1e-9, (kind,style,anchor,mask,'empty outlet')
                        model = f'Openings\\hole_{form:04x}'
                        coords, faces = cap_mesh(cap)
                        write_object(out/'meshes/Snowrim/Lakes'/f'{model}.nif',coords,faces)
                        created += 1
                    contour = ';'.join(f'{x:.5f},{y:.5f}' for x,y in list(hole.exterior.coords)[:-1])
                    rows.append(f'{kind}\t{style}\t{anchor}\t{mask}\t0x{form:03X}\tSnowrim\\Lakes\\{model}.nif\t{contour}')
    sidecar = out/'SKSE/Plugins/FrozenLakeHoles.tsv'
    sidecar.parent.mkdir(parents=True, exist_ok=True)
    sidecar.write_text('\n'.join(rows)+'\n', encoding='ascii', newline='\n')
    return created
