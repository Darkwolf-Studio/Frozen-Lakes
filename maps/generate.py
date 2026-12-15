"""Build shore-clipped 320-unit ice tiles from the player's exterior water and landscape records."""
import argparse
import json
import math
from pathlib import Path
import struct
from collections import Counter
from basins import water_masks, flood
import outlets
import seasonal
from exterior import load
from esm import plugin_masters, records

TAMRIEL = ('skyrim.esm', 0x3c)
SOLSTHEIM = ('dragonborn.esm', 0x800)
DAYSPRING = ('dawnguard.esm', 0x1db8)
WORLDS = {"Tamriel","DLC2SolstheimWorld","DLC1HunterHQWorld"}
# Each seed starts on water. Bounds clip river mouths at the same elevation.
BASINS = {
    TAMRIEL: [
        ("Lake Ilinalta",(-118,-163),(-170,-218,0,-133)),
        ("Lake Geir",(300,-203),(250,-222,340,-169)),
        ("Lake Honrich",(523,-304),(410,-346,560,-265)),
        ("Lake Yorgrim",(275,124),(238,111,300,146)),
        ("Mara's Eye Pond",(339,27),None),
        ("Clearpine Pond",(-340,294),None),
        ("Nightgate Inn pond",(241,148),None),
        ("Fort Neugrad lake",(117,-295),None),
        ("Stony Creek Cave lake",(542,-77),None),
        ("Sleeping Tree pool",(-124,-58),None),
    ],
    SOLSTHEIM: [
        ("Lake Fjalding",(209,195),None),
        ("Southern Solstheim pond",(196,120),None),
    ],
    DAYSPRING: [("Dayspring Canyon lake",(-9,-39),(-24,-55,5,-20))],
}
PLACED = [
    ("Clearspring Tarn", TAMRIEL, (133404,-55681,8860), 4000),
    ("Evergreen Grove", TAMRIEL, (-50513,-66574,-962), 2600),
]


def format_id(fid):
    plugin,num=fid
    plugin={'skyrim.esm':'Skyrim.esm','dragonborn.esm':'Dragonborn.esm',
            'dawnguard.esm':'Dawnguard.esm'}.get(plugin,plugin)
    return f"{plugin}|0x{num:X}"


def read_placed(paths):
    shapes={}
    sheets={}
    for path in paths:
        deps=plugin_masters(path)
        def form(v):
            return deps[v>>24],v&0xffffff
        for tag,id,flags,w,c,fields in records(path,{b'ACTI',b'REFR'}):
            raw=form(id)
            if tag==b'ACTI':
                model=fields.get(b'MODL',b'').lower()
                if model.startswith(b'water\\water') and b'OBND'in fields:
                    shapes[raw]=struct.unpack('<6h',fields[b'OBND'])
                continue
            if raw in sheets:
                del sheets[raw]
            if flags&(0x20|0x800) or b'NAME' not in fields or b'DATA' not in fields or b'XESP' in fields:
                continue
            base=form(int.from_bytes(fields[b'NAME'],'little'))
            if base not in shapes:
                continue
            px,py,z,rx,ry,rz=struct.unpack('<6f',fields[b'DATA'])
            for label,world,(ax,ay,az),radius in PLACED:
                if w and form(w)==world and (px-ax)**2+(py-ay)**2<radius**2 and abs(z-az)<80 and abs(rx)+abs(ry)<.03:
                    scale=struct.unpack('<f',fields.get(b'XSCL',b'\x00\x00\x80?'))[0]
                    sheets[raw]=(world,label,px,py,z,rz,scale,shapes[base])
    return sheets


def land_at(ground,world,px,py):
    cx,cy=math.floor(px/4096),math.floor(py/4096)
    h=ground.get((world,cx,cy))
    if h is None:
        return math.inf
    x,y=(px-cx*4096)/128,(py-cy*4096)/128
    i,j=int(x),int(y)
    u,v=x-i,y-j
    a,b,c,d=map(float,(h[j,i],h[j,i+1],h[j+1,i],h[j+1,i+1]))
    if (i+j)%2==0:
        return a+(b-a)*u+(d-b)*v if u>v else a+(d-c)*u+(c-a)*v
    return a+(b-a)*u+(c-a)*v if u+v<1 else d+(c-d)*(1-u)+(b-d)*(1-v)


def discover_closed_pools(world,levels,tags,ground,already):
    """Identify additional inland basins that are physically bounded on every side.

    Streams running between different water planes have an open contour where
    terrain continues below a plane's edge. Require a closed rim and separation
    from other levels. Avoid towns' artificial canals, volcanic pools and marsh.
    """
    found={}
    materials={p:z for z,points in levels.items() for p in points}
    for z,wet in levels.items():
        left=set(wet)
        while left:
            part=flood(left,next(iter(left)))
            left.difference_update(part)
            if not 14<=len(part)<=1500 or any((world,x,y) in already for x,y in part):
                continue
            xs,ys=zip(*part)
            width,height=max(xs)-min(xs)+1,max(ys)-min(ys)+1
            if width*width+height*height>6*len(part) or min(width,height)<3:
                continue
            if any(any(word in tags[p][1].lower() for word in ('marsh','volcan','lava','trough')) or
                   'markarthlocation' in tags[p][2].lower() for p in part):
                continue
            rim={(x+a,y+b) for x,y in part for a,b in ((0,1),(0,-1),(1,0),(-1,0))
                 if (x+a,y+b) not in part}
            if any(not math.isfinite(q:=land_at(ground,world,x*320,y*320)) or q<z-8 for x,y in rim):
                continue
            if any((x+dx,y+dy) in materials and abs(materials[x+dx,y+dy]-z)>1
                   for x,y in rim for dx,dy in ((0,1),(0,-1),(1,0),(-1,0))):
                continue
            mx,my=sum(xs)/len(xs),sum(ys)/len(ys)
            centre=min(part,key=lambda p:((p[0]-mx)**2+(p[1]-my)**2,p))
            title=f"Enclosed pond at {centre[0]},{centre[1]}"
            found.update({(world,x,y):(z,title,None) for x,y in part})
    return found


def extend_banks(tiles, curves, z, ground, cells, water_types, world, box):
    """Carry the ice under the bank where a tile side would end in water.

    Keep authored channels intact. A bank can span two additional grid squares
    on the shallow shelves around Ilinalta. It must share the same water plane
    and have terrain below the top of the ice. Match LakeModel.h at runtime.
    """
    x0,y0,x1,y1=box
    offsets=[(i,j) for i in (-1,0,1) for j in (-1,0,1)]
    protected={(x+i,y+j) for x,y in curves for i,j in offsets}
    probes=[(dx,dy) for i in range(-160,161,40)
            for dx,dy in ((i,-160),(i,160),(-160,i),(160,i))]
    result=set(tiles)
    layer=result.copy()
    for _ in range(2):
        candidates={(x+i,y+j) for x,y in layer for i,j in offsets} - result - protected
        layer=set()
        for x,y in candidates:
            if not (x0<=x<=x1 and y0<=y<=y1) or (x<-138 and y<-178):
                continue
            px,py=x*320,y*320
            cell=cells.get((world,px//4096,py//4096))
            if (not cell or not cell.flags & 2 or not abs(cell.level-z)<.5
                    or 'volcan' in water_types.get(cell.water,'').lower()):
                continue
            if any(land_at(ground,world,px+i,py+j)<z+12 for i,j in probes):
                layer.add((x,y))
        result.update(layer)
    return result


def collect(data, sheets, basins=None, edge_table=None, bank_tiles=None):
    result={}
    for world,seeds in (BASINS if basins is None else basins).items():
        if world not in data[0]:
            continue
        levels,tags = water_masks(world,data,allow_inherited=world==DAYSPRING)
        level_at={p:z for z,ts in levels.items() for p in ts}
        wet=set(level_at)
        for label,seed,box in seeds:
            if seed not in level_at:
                # A custom winning landscape can shift or remove the basin.
                continue
            z=level_at[seed]
            available=levels[z]
            if box:
                x0,y0,x1,y1=box
                available={p for p in available if x0<=p[0]<=x1 and y0<=p[1]<=y1}
            if label=="Lake Ilinalta":
                available={p for p in available if p[0]>=-138 or p[1]>=-178}
            if label=="Lake Honrich":
                available={p for p in available if p[0]>=446 or p[1]<=-295}
            part=flood(available,seed)
            if box:
                cuts=[(-1,0,-x0),(1,0,x1),(0,-1,-y0),(0,1,y1)]
                if label=="Lake Ilinalta": cuts.append((-1,0,138))
                if label=="Lake Honrich": cuts.append((0,1,-295))
                part,curves=outlets.carve(part,cuts,wet,seed[0]+seed[1])
                if world==TAMRIEL and label=="Lake Ilinalta":
                    extended=extend_banks(part,curves,z,data[2],data[1],data[3],world,box)
                    if bank_tiles is not None:
                        bank_tiles.update((world,x,y) for x,y in extended-part)
                    part=extended
                if edge_table is not None:
                    edge_table.update({(world,x,y):v for (x,y),v in curves.items() if (x,y) in part})
            for gx,gy in part:
                result[world,gx,gy]=(z,label,None)
        result.update(discover_closed_pools(world,levels,tags,data[2],result))
    depths={}
    for ref,(world,label,px,py,z,angle,scale,bounds) in sheets.items():
        a,b,_,c,d,_=bounds
        radius=scale*math.hypot(max(-a,c),max(-b,d))
        cosine,sine=math.cos(angle),math.sin(angle)
        for gx in range(math.ceil((px-radius)/320),math.floor((px+radius)/320)+1):
            for gy in range(math.ceil((py-radius)/320),math.floor((py+radius)/320)+1):
                dx,dy=gx*320-px,gy*320-py
                # Skyrim positive Z rotation is clockwise in world XY.
                u=(cosine*dx-sine*dy)/scale
                v=(sine*dx+cosine*dy)/scale
                margin=min(u-a,c-u,v-b,d-v)*scale
                key=world,gx,gy
                if margin<0 or depths.get(key,-1)>=margin or land_at(data[2],world,gx*320,gy*320)>=z-4:
                    continue
                result[key]=(z,label,ref)
                depths[key]=margin
    return result


def write(rows,out):
    out.parent.mkdir(exist_ok=True,parents=True)
    tmp=out.with_suffix('.tmp')
    with tmp.open('w',encoding='ascii',newline='\n') as f:
        f.write('# Frozen Lakes surfaces v1: grid X, grid Y, water Z, world, optional placed water reference\n')
        for (world,gx,gy),(z,label,ref) in sorted(rows.items()):
            line=f'{gx}\t{gy}\t{z:.4f}\t{format_id(world)}'
            f.write(line+(f'\t{format_id(ref)}' if ref else '')+'\n')
    tmp.replace(out)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--data',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--override',type=Path,action='append',default=[],help='Additional winning plugin, in load order')
    p.add_argument('--basins',type=Path,help='Additional basin seeds as a JSON array; see README')
    args=p.parse_args()
    inputs=[args.data/n for n in ('Skyrim.esm','Update.esm','Dawnguard.esm','HearthFires.esm','Dragonborn.esm') if (args.data/n).is_file()]+args.override
    basins={w:list(entries) for w,entries in BASINS.items()}
    worlds=set(WORLDS)
    custom_climates={}
    if args.basins:
        for item in json.loads(args.basins.read_text(encoding='utf-8')):
            file,local=item['world'].split('|',1)
            world=file.lower(),int(local,0)
            worlds.add(item['worldEditorID'])
            if 'climate' in item:
                custom_climates[world,item['name']]=item['climate']
            basins.setdefault(world,[]).append((item['name'],tuple(item['seed']),item.get('bounds')))
    edges={}
    bank_tiles=set()
    rows=collect(load(inputs,worlds),read_placed(inputs),basins,edges,bank_tiles)
    if not rows:
        raise SystemExit('No qualifying lakes found in the supplied game data')
    write(rows,args.out)
    outlets.write(args.out.with_name("FrozenLakeEdges.tsv"),edges,format_id)
    seasonal.write(args.out.with_name("FrozenLakeBasins.tsv"),rows,edges,format_id,custom_climates,bank_tiles)
    print(json.dumps(dict(sorted(Counter(r[1] for r in rows.values()).items())),indent=2))
