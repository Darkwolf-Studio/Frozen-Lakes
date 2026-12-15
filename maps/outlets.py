"""Shape the outlet across the measured width of wet river contacts."""
import math

SAMPLES=4
PITCH=320

def grouped(values):
    group=[]
    for value in sorted(values):
        if group and value!=group[-1]+1:
            yield group
            group=[]
        group.append(value)
    if group: yield group

def carve(tiles, axis_limits, water_points, seed):
    edges={}
    remaining=set(tiles)
    for dx,dy,edge in axis_limits:
        # Local axes use n pointing downriver and s pointing towards the left bank.
        sx,sy=-dy,dx
        contact=[x*sx+y*sy for x,y in tiles if x*dx+y*dy==edge and (x+dx,y+dy) not in tiles and (x+dx,y+dy) in water_points]
        for run in grouped(contact):
            if len(run)<2: continue
            lo,hi=run[0]-.5,run[-1]+.5
            width=hi-lo
            # Preserve the banks; the stronger current in the middle keeps a
            # longer, wandering channel open. The crest is sampled continuously
            # across tile boundaries, including the small fracture-scale offset.
            phase=seed*.819+edge*.379+run[0]*.237
            def front(s):
                u=max(0.,min(1.,(s-lo)/width))
                taper=math.sin(math.pi*u)**.83
                retreat=min(4.5,.46*width+.35)
                crest=retreat*(.80+.19*math.sin(math.tau*u+phase))
                fracture=.30*math.sin(s*1.74+phase)+.10*math.sin(s*4.9-phase)
                return edge+.5-taper*(crest+fracture)
            for x,y in tiles:
                n,s=x*dx+y*dy,x*sx+y*sy
                if s not in run or n<edge-6 or n>edge: continue
                sample=tuple(round((front(s-.5+j/SAMPLES)-n)*1024) for j in range(SAMPLES+1))
                if max(sample)<=-512:
                    remaining.discard((x,y))
                elif min(sample)<512:
                    edges[x,y]=(dx,dy,*sample)
    return remaining,edges

def pieces(profile):
    """Clipped CCW convex strips in normalized -0.5..+0.5 tile space."""
    dx,dy,*ys=profile
    result=[]
    for i in range(SAMPLES):
        a,b=i/SAMPLES-.5,(i+1)/SAMPLES-.5
        ha,hb=ys[i]/1024,ys[i+1]/1024
        if max(ha,hb)<=-.5: continue
        polygon=[(-.5,a),(.5,a),(.5,b),(-.5,b)]
        def inside(p):
            n,s=p
            return ha+(hb-ha)*(s-a)/(b-a)-n
        pts=[]
        for p,q in zip(polygon,polygon[1:]+polygon[:1]):
            v,w=inside(p),inside(q)
            if v>=0: pts.append(p)
            if (v>=0)!=(w>=0):
                t=v/(v-w)
                pts.append((p[0]+t*(q[0]-p[0]),p[1]+t*(q[1]-p[1])))
        xy=[(round(dx*n-dy*s,6),round(dy*n+dx*s,6)) for n,s in pts]
        xy=list(dict.fromkeys(xy))
        if len(xy)>2 and sum(x*y1-y*x1 for (x,y),(x1,y1) in zip(xy,xy[1:]+xy[:1]))>1e-8:
            result.append(xy)
    return result

def read(path):
    table={}
    if path.exists():
        for line in path.read_text().splitlines():
            if not line or line.startswith('#'): continue
            world,x,y,kind,*profile=line.split()
            table[world.lower(),int(x),int(y)]=(int(kind),tuple(map(int,profile)))
    return table

def write(out,edges,format_id):
    kinds={p:i for i,p in enumerate(sorted(set(edges.values())))}
    if len(kinds)>(4096-0x802)//2: raise ValueError("Too many outlet mesh variants for the light plugin")
    text=['# world gridX gridY variant downstreamX downstreamY and five edge ordinates (1/1024 of a tile)']
    for (world,x,y),p in sorted(edges.items()):
        text.append(' '.join(map(str,(format_id(world),x,y,kinds[p],*p))))
    out.write_text('\n'.join(text)+'\n',encoding='ascii',newline='\n')
