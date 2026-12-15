"""Locate water over real submerged terrain on the same 320-unit lattice as the ice tiles."""
from collections import defaultdict
import math
import numpy as np


def water_masks(world_key, data, allow_inherited=False):
    worlds, cells, terrain, water, locations = data
    sea = worlds[world_key][1]
    out = defaultdict(set)
    cell_tags = {}
    for (world, cx, cy), cell in cells.items():
        if world_key != world or not (cell.flags & 2):
            continue
        z = cell.level
        # Explicit levels for inland water. Unspecified levels inherit the world
        # ocean plane, which extends through the entire map and is not a lake.
        if allow_inherited and (not math.isfinite(z) or abs(z)>100000):
            z=sea
        if not math.isfinite(z) or abs(z) > 100000 or (not allow_inherited and abs(z-sea)<.5):
            continue
        heights = terrain.get((world,cx,cy))
        if heights is None:
            continue
        x = np.arange(math.ceil(cx*4096/320), math.ceil((cx+1)*4096/320))
        y = np.arange(math.ceil(cy*4096/320), math.ceil((cy+1)*4096/320))
        px,py = np.meshgrid(x, y)
        # LAND vertices are 128 units apart. Terrain uses two triangles per
        # square; the centre and four inset corners allow natural shore overlap.
        x0, y0 = 320*px-cx*4096, 320*py-cy*4096
        wet = np.zeros(px.shape,dtype=bool)
        for dx,dy in [(0,0),(-130,-130),(-130,130),(130,-130),(130,130)]:
            vx = np.clip((x0+dx)/128,0,32)
            vy = np.clip((y0+dy)/128,0,32)
            ix = np.minimum(31,vx.astype(int))
            iy = np.minimum(31,vy.astype(int))
            u,v = vx-ix,vy-iy
            a,b,c,d = heights[iy,ix],heights[iy,ix+1],heights[iy+1,ix],heights[iy+1,ix+1]
            # The alternating LAND diagonals are immaterial past boulder-scale
            # detail, but follow the parity of the landscape tessellator here.
            sw_ne = np.where(u>v, a+(b-a)*u+(d-b)*v, a+(d-c)*u+(c-a)*v)
            nw_se = np.where(u+v<1, a+(b-a)*u+(c-a)*v, d+(c-d)*(1-u)+(b-d)*(1-v))
            h = np.where((ix+iy)%2==0,sw_ne,nw_se)
            wet |= h < z - 4
        for gx,gy in zip(px[wet].tolist(),py[wet].tolist()):
            out[z].add((gx,gy))
            cell_tags[gx,gy] = (cell.name,water.get(cell.water,"DefaultWater"),locations.get(cell.location,""))
    return out,cell_tags


def flood(tiles, seed):
    """Follow the same floodplain up to its measured river mouths."""
    island = {seed}
    stack = [seed]
    while stack:
        x,y = stack.pop()
        for nxt in ((x-1,y), (x+1,y), (x,y-1), (x,y+1)):
            if nxt in tiles and nxt not in island:
                island.add(nxt)
                stack.append(nxt)
    return island
