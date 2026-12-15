"""Build physical outlet, break and melt meshes with matching collision."""
from pathlib import Path
from collections import Counter
import math,sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'maps'))
from outlets import pieces

def mesh_data(profile):
    verts=[];index={};tris=[]
    for poly in pieces(profile):
        for pt in poly:
            if pt not in index: index[pt]=len(verts);verts.append(pt)
        idx=[index[p] for p in poly]
        tris.extend((idx[0],idx[i],idx[i+1]) for i in range(1,len(idx)-1))
    return verts,tris

def add_draw(f,points,tris,crack=False,rims=()):
    from pyn.nifdefs import BSTriShapeBuf
    from pyn.nifconstants import NiAVFlags,ShaderFlags1,ShaderFlags2,VertexFlags
    props=BSTriShapeBuf()
    props.flags=int(NiAVFlags.SELECTIVE_UPDATE|NiAVFlags.SELECTIVE_UPDATE_TRANSF|NiAVFlags.SELECTIVE_UPDATE_CONTR|NiAVFlags.NO_ANIM_SYNC_S)
    props.hasVertices=props.hasNormals=props.hasUV=props.hasFullPrecision=1
    props.hasVertexColors=0
    props.vertexDesc=int(VertexFlags.VERTEX|VertexFlags.UV|VertexFlags.NORMAL|VertexFlags.TANGENT)
    verts=[(x*640,y*640,32.099+int(crack)) for x,y in points]
    uv=[(x+.5,.5-y) for x,y in points]
    normals=[(0,0,1)]*len(verts)
    faces=list(tris)
    for a,b in rims:
        x,y,z=verts[a]; xx,yy,_=verts[b]
        dx,dy=xx-x,yy-y
        length=math.hypot(dx,dy)
        i=len(verts)
        verts.extend(((x,y,z),(x,y,0.),(xx,yy,0.),(xx,yy,z)))
        faces.extend(((i,i+1,i+2),(i,i+2,i+3)))
        normals.extend([(dy/length,-dx/length,0.)]*4)
        u0,v0=uv[a];u1,v1=uv[b]
        uv.extend(((u0,v0),(u0+dy/length*.05,v0+dx/length*.05),
                   (u1+dy/length*.05,v1+dx/length*.05),(u1,v1)))
    name='fractures' if crack else 'ice'
    shape=f.createShapeFromData(name,verts,faces,uv,normals,props=props,parent=f.root)
    shape.name=name
    p=shape.shader.properties
    p.bBSLightingShaderProperty=1;p.bslspShaderType=p.Shader_Type=0;p.shaderFlags=1
    p.Shader_Flags_1=int(ShaderFlags1.SPECULAR|ShaderFlags1.RECEIVE_SHADOWS|ShaderFlags1.ZBUFFER_TEST)
    p.Shader_Flags_2=int(ShaderFlags2.DOUBLE_SIDED|ShaderFlags2.NO_FADE)|(0 if crack else int(ShaderFlags2.ZBUFFER_WRITE))
    p.textureClampMode=3;p.Alpha=1.;p.Glossiness=32.;p.Spec_Str=.32
    for i in range(3):p.Spec_Color[i]=1.
    shape.set_texture("Diffuse",r'textures\Snowrim\Lakes\ice_cracked_d.dds' if crack else r'textures\Snowrim\Lakes\ice_clear_d.dds')
    shape.set_texture("Normal",r'textures\Snowrim\Lakes\ice_clear_n.dds')
    shape.save_shader_attributes()
    if crack:
        shape.has_alpha_property=True
        a=shape.alpha_property.properties;a.alpha_blend=True;a.alpha_test=False
        a.source_blend_mode=6;a.dst_blend_mode=7;a.threshold=0
        shape.save_alpha_property()
    shape.write_properties()
    return verts[:len(points)]

def write_object(path,profile,cracked):
    write_geometry(path,*mesh_data(profile),cracked=cracked,draw_rim=False)

def write_geometry(path,points,tris,cracked=False,draw_rim=True):
    from pyn.nifconstants import HAVOC_SCALE_FACTOR,BSXFlagsValues,SkyrimHavokMaterial,hkMotionType,hkQualityType,hkDeactivatorType,hkSolverDeactivation
    from pyn.nifdefs import PynBufferTypes,bhkRigidBodyProps
    from pyn.pynifly import NifFile,BSXFlags,bhkMoppBvTreeShape
    path.parent.mkdir(parents=True,exist_ok=True)
    f=NifFile(); f.initialize("SKYRIMSE",str(path),root_type="BSFadeNode",root_name="SnowrimLakeSheet")
    BSXFlags.New(f,name="BSX",flags=int(BSXFlagsValues.HAVOC),parent=f.root)
    edges=Counter((a,b) for tri in tris for a,b in zip(tri,tri[1:]+tri[:1]))
    exposed=[(a,b) for a,b in edges if (b,a) not in edges]
    rims=[(a,b) for a,b in exposed if not any(points[a][i]==points[b][i] and
           abs(points[a][i])==.5 for i in (0,1))] if draw_rim else []
    verts=add_draw(f,points,tris,rims=rims)
    if cracked:add_draw(f,points,tris,True)
    n=len(points)
    faces=list(tris)+[(c+n,b+n,a+n) for a,b,c in tris]
    for a,b in exposed:
        faces.extend(((a,b+n,b),(a,a+n,b+n)))
    verts=verts+[(x,y,0.) for x,y,_ in verts]
    mat=int(SkyrimHavokMaterial.ICE)
    coll=bhkMoppBvTreeShape.Create(f,[(x/HAVOC_SCALE_FACTOR,y/HAVOC_SCALE_FACTOR,z/HAVOC_SCALE_FACTOR) for x,y,z in verts],faces,'SKYRIMSE',radius=.005,material=mat,face_materials=[mat]*len(faces),parent=None)
    obj=f.root.add_collision(body=None,flags=129,collision_type=PynBufferTypes.bhkCollisionObjectBufType)
    body=bhkRigidBodyProps();body.shapeID=coll.id
    body.collisionFilter_layer=body.collisionFilterCopy_layer=1
    body.mass=0.;body.motionSystem=int(hkMotionType.FIXED);body.qualityType=int(hkQualityType.FIXED)
    body.deactivatorType=int(hkDeactivatorType.NEVER);body.solverDeactivation=int(hkSolverDeactivation.OFF)
    body.numShapeKeysInContactPointProps=3;body.worldObjCapFlags=0x80000000;body.unknownInt1=279380096
    body.rotation[3]=1.
    obj.add_body(body);f.save()
    g=NifFile(str(path))
    assert g.root.collision_object and len(g.shapes)==1+int(cracked)
    # Compare the physical triangles against the visual cap after Havok packing.
    shape=g.shapes[0]
    assert len(shape.verts)==len(points)+4*len(rims) and list(map(tuple,shape.tris[:len(tris)]))==tris
    solid=g.root.collision_object.body.shape.child
    assert solid is not None
    hv,ht=solid.vertices,solid.triangles
    actual=[tuple(x*HAVOC_SCALE_FACTOR for x in row[:3]) for row in hv]
    assert all(any(max(abs(a-b) for a,b in zip(p,q))<.19 for q in actual) for p in verts)
    assert len(ht)==len(faces)

def build(out,edges):
    profiles={kind:profile for kind,profile in edges.values()}
    assert set(profiles)==set(range(len(profiles)))
    for kind,prof in sorted(profiles.items()):
        for cracked in (False,True):
            label=f"edge_{kind}"+('_cracked' if cracked else '')+'.nif'
            write_object(out/'meshes/Snowrim/Lakes/Outlets'/label,prof,cracked)
    from build_openings import build as build_holes
    build_holes(out,profiles,write_geometry,max(0x900,0x802+len(profiles)*2))
    return len(profiles)
