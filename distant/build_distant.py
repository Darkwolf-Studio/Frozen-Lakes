"""Generate original, render-only SSE ice geometry from the lake tile map."""
from argparse import ArgumentParser
from collections import defaultdict
from pathlib import Path
import math
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"maps"))
import outlets

SIDE = 16
PITCH = 320
# Offset independent axes on a 16-tile lattice. Each streaming chunk is
# affine inside its bounds, so merged and individual surfaces agree exactly.
# Keep this in sync with the native lake_uv::coordinate.
U_SEED = 0x38C1
V_SEED = 0x970D

def anchor(index, seed):
    n = ((index ^ seed) * 0x9e3779b1) & 0xffffffff
    n ^= n >> 16
    n = (n * 0x85ebca77) & 0xffffffff
    return ((n >> 23) - 256) / 192.0

def coordinate(grid, seed):
    block = math.floor(grid / SIDE)
    t = (grid - block*SIDE) / SIDE
    return grid * (7/16) + (1-t)*anchor(block, seed) + t*anchor(block+1, seed)

LIFT = 12.0  # Fixed world-space freeboard, matching Lake::surface_z.
DIFFUSE = r"textures\Snowrim\Lakes\ice_clear_d.dds"
NORMAL = r"textures\Snowrim\Lakes\ice_clear_n.dds"


def chunk_map(path):
    chunks=defaultdict(dict)
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        gx,gy,h,world,*_=line.split('\t')
        x,y=int(gx),int(gy)
        file,form=world.lower().split('|')
        key=f'{file}_{int(form,0):x}', x//SIDE, y//SIDE
        coord=x%SIDE,y%SIDE
        if coord in chunks[key]:
            raise ValueError(f"Duplicate lake tile {world}, {x}, {y}")
        chunks[key][coord]=float(h)+LIFT
    return chunks


def rectangles(cells):
    """A rectangle may consume only present, equal-height neighbouring cells."""
    left=dict(cells)
    while left:
        x,y=min(left,key=lambda p:(p[1],p[0]))
        h=left[x,y]
        w=1
        while left.get((x+w,y))==h:
            w+=1
        d=1
        while all(left.get((x+i,y+d))==h for i in range(w)):
            d+=1
        for yy in range(y,y+d):
            for xx in range(x,x+w):
                del left[xx,yy]
        yield x,y,w,d,h


def geometry(cells, edges=None, chunk=(0, 0)):
    ox, oy = chunk[0]*SIDE, -chunk[1]*SIDE
    u0, v0 = math.floor(coordinate(ox, U_SEED)), math.floor(coordinate(oy, V_SEED))
    def project(x,y):
        return coordinate(ox+x,U_SEED)-u0, coordinate(oy-y,V_SEED)-v0
    vertices=[]; uv=[]; triangles=[]
    edges=edges or {}
    for x,y,w,d,z in rectangles({k:v for k,v in cells.items() if k not in edges}):
        a=x*PITCH-PITCH/2
        b=y*PITCH-PITCH/2
        c=a+w*PITCH
        e=b+d*PITCH
        first=len(vertices)
        vertices.extend([(a,b,z),(c,b,z),(c,e,z),(a,e,z)])
        uv.extend([project(u,v) for u,v in
                   [(x,y),(x+w,y),(x+w,y+d),(x,y+d)]])
        triangles.extend([(first,first+1,first+2),(first,first+2,first+3)])
    for (x,y),profile in sorted(edges.items()):
        z=cells[x,y]
        for polygon in outlets.pieces(profile):
            first=len(vertices)
            for a,b in polygon:
                vertices.append(((x+a)*PITCH,(y+b)*PITCH,z))
                uv.append(project(x+a+.5,y+b+.5))
            triangles.extend((first,first+i,first+i+1) for i in range(1,len(polygon)-1))
    return vertices,uv,triangles


def write_mesh(path,cells,edges=None,chunk=(0,0)):
    from pyn.nifconstants import NiAVFlags, ShaderFlags1, ShaderFlags2, VertexFlags
    from pyn.nifdefs import BSTriShapeBuf
    from pyn.pynifly import NifFile
    path.parent.mkdir(parents=True,exist_ok=True)
    f=NifFile()
    f.initialize("SKYRIMSE",str(path),root_type="NiNode",root_name="Lake")
    static_flags=int(NiAVFlags.SELECTIVE_UPDATE|NiAVFlags.SELECTIVE_UPDATE_TRANSF|
                     NiAVFlags.SELECTIVE_UPDATE_CONTR|NiAVFlags.NO_ANIM_SYNC_S)
    f.root.properties.flags=static_flags
    f.root.write_properties()
    p=BSTriShapeBuf()
    p.flags=static_flags
    p.hasVertices=p.hasNormals=p.hasUV=p.hasFullPrecision=1
    p.hasVertexColors=0
    p.vertexDesc=int(VertexFlags.VERTEX|VertexFlags.UV|VertexFlags.NORMAL|VertexFlags.TANGENT)
    vertices,uv,triangles=geometry(cells,edges,chunk)
    shape=f.createShapeFromData("ice",vertices,triangles,uv,[(0.,0.,1.)]*len(vertices),
                                props=p,parent=f.root)
    shape.name="ice"
    shader=shape.shader.properties
    shader.bBSLightingShaderProperty=1
    shader.bslspShaderType=shader.Shader_Type=0
    shader.shaderFlags=1
    shader.Shader_Flags_1=int(ShaderFlags1.SPECULAR|ShaderFlags1.RECEIVE_SHADOWS|ShaderFlags1.ZBUFFER_TEST)
    shader.Shader_Flags_2=int(ShaderFlags2.DOUBLE_SIDED|ShaderFlags2.NO_FADE|ShaderFlags2.ZBUFFER_WRITE)
    shader.textureClampMode=3
    shader.Alpha=1.
    shader.Glossiness=32.
    for i in range(3):shader.Spec_Color[i]=1.
    shader.Spec_Str=.32
    shape.set_texture("Diffuse",DIFFUSE)
    shape.set_texture("Normal",NORMAL)
    shape.save_shader_attributes()
    shape.write_properties()
    f.save()


def mesh_path(root,key):
    world,x,y=key
    return root/"meshes/Snowrim/Lakes/Distant"/world/f"{x}_{y}.nif"


def verify(path,cells,edges=None,chunk=(0,0)):
    from pyn.nifconstants import ShaderFlags1, ShaderFlags2
    from pyn.pynifly import NifFile
    f=NifFile(str(path))
    assert f.game=="SKYRIMSE" and len(f.shapes)==1
    s=f.shapes[0]
    assert s.name=="ice" and s.blockname=="BSTriShape"
    assert b"bhk" not in path.read_bytes()
    assert not s.has_alpha_property
    assert s.shader.properties.Shader_Flags_1 & int(ShaderFlags1.ZBUFFER_TEST)
    assert s.shader.properties.Shader_Flags_2 & int(ShaderFlags2.DOUBLE_SIDED)
    assert s.shader.properties.Shader_Flags_2 & int(ShaderFlags2.ZBUFFER_WRITE)
    assert s.textures.get("Diffuse")==DIFFUSE and s.textures.get("Normal")==NORMAL
    vertices,uv,faces=geometry(cells,edges,chunk)
    assert len(s.tris)==len(faces) and len(s.verts)==len(vertices)
    assert all(max(abs(a[i]-b[i]) for i in (0,1))<.008 for a,b in zip(s.uvs,uv))
    for face,want in zip(s.tris,faces):
        assert tuple(face)==want
    for vertex,want in zip(s.verts,vertices):
        assert all(abs(float(a)-b)<0.01 for a,b in zip(vertex,want)),(vertex,want)
    covered={}
    full={k:v for k,v in cells.items() if not edges or k not in edges}
    for i in range(0,4*sum(1 for _ in rectangles(full)),4):
        a,b,z=vertices[i]
        c,e,_=vertices[i+2]
        for x in range(round((a+PITCH/2)/PITCH),round((c+PITCH/2)/PITCH)):
            for y in range(round((b+PITCH/2)/PITCH),round((e+PITCH/2)/PITCH)):
                assert (x,y) not in covered
                covered[x,y]=z
    assert covered==full


if __name__=="__main__":
    arg=ArgumentParser(description=__doc__)
    for name in ("map","data","pynifly"):
        arg.add_argument(name,type=Path)
    arg.add_argument("--near-output",type=Path,help="Output Data folder for physical outlet meshes, opening meshes and opening lookup (defaults to the distant output)")
    args=arg.parse_args()
    sys.path.insert(0,str(args.pynifly))
    chunks=chunk_map(args.map)
    table=outlets.read(args.map.with_name("FrozenLakeEdges.tsv"))
    edge_chunks=defaultdict(dict)
    for (world,x,y),(kind,profile) in table.items():
        plugin,fid=world.split("|")
        key=f"{plugin}_{int(fid,0):x}",x//SIDE,y//SIDE
        edge_chunks[key][x%SIDE,y%SIDE]=profile
    from build_edges import build
    kinds=build(args.near_output or args.data,table)
    from build_fronts import build as build_fronts
    build_fronts(args.near_output or args.data)
    print(f"{kinds} outlet profiles, {len(table)} clipped tiles",flush=True)
    for key,cells in sorted(chunks.items()):
        out=mesh_path(args.data,key)
        write_mesh(out,cells,edge_chunks[key],key[1:])
        verify(out,cells,edge_chunks[key],key[1:])
    print(f"{len(chunks)} chunks, {sum(map(len,chunks.values()))} ice tiles, "
          f"{sum(len(geometry(c,edge_chunks[k])[2]) for k,c in chunks.items())} triangles")
