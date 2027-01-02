"""Dawn Relay. Original relief ferry, orbital station and approach lights.
Run with Blender in background, two CPU threads. Coordinates in the builders are
Spark world metres, +X right, +Y up, camera looking along +Z. No external media.
"""
import bpy, bmesh, math, sys, argparse, collections, hashlib, json
from math import sin, cos, pi, tau, sqrt
from mathutils import Vector, Matrix
from pathlib import Path

args=argparse.ArgumentParser()
args.add_argument('--out',type=Path,required=True)
args.add_argument('--shots',nargs='+',default=['opening','approach','flight'])
args.add_argument('--kit',type=Path,help='Optional repo Assets/Models/MMOFPS for an outpost composition study')
args.add_argument('--draft',action='store_true')
args.add_argument('--export-only',action='store_true')
args=args.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
root=args.out.resolve()
kit=root/'Models'/'Relay'
kit.mkdir(exist_ok=True,parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
S=bpy.context.scene
S.unit_settings.system='METRIC'
S.render.engine='CYCLES'
S.cycles.device='CPU'
S.render.threads_mode='FIXED';S.render.threads=2
S.render.image_settings.file_format='PNG';S.render.film_transparent=False
S.render.image_settings.color_mode='RGB';S.render.image_settings.color_depth='8'
S.world=bpy.data.worlds.new('Dawn');S.world.color=(.08,.10,.17)
S.view_settings.view_transform='Raw';S.view_settings.look='None'
S.cycles.samples=2 if args.draft else 6;S.cycles.use_denoising=False
S.cycles.max_bounces=0;S.render.use_persistent_data=False
# These are diffuse coefficients for the engine's Basic path, which writes UNORM.
pal={
    'carbon':'111c29', 'alloy':'293949', 'nickel':'475871', 'cold':'64869b', 'smoke':'a3bac4',
    'china':'d7ded7', 'chalk':'fbf6da', 'ochre':'9d3830', 'ember':'de4527', 'amber':'fa8b31', 'signal':'fffba3',
    'aqua':'67fcf6', 'ocean':'117498', 'rim':'3cb5cc', 'night':'0a111e', 'jade':'256574',
    'asphalt':'263858','grid':'34516a','rail':'506270','shadow':'172532',
    'ridge':'303555','bluff':'53465d','dusk':'895462','pale':'df977d','sky':'a5656d','flare':'ffcc6d',
}
def rgb(k):
    a=pal[k];return tuple(int(a[i:i+2],16)/255.0 for i in (0,2,4))
def collection(name):
    col=bpy.data.collections.new(name);S.collection.children.link(col);return col
source=collection('01 Relay | editable metre-scale pieces')
installed=collection('02 Relay | OBJ readback')
assets={}
def begin(name,size=(1,1,1)):
    global tag,scale,verts,faces,paint
    tag=name;scale=Vector(size);verts=[];faces=[];paint=[]
def chunk(points,polys,k):
    start=len(verts)
    verts.extend(Vector(p) for p in points)
    for j,p in enumerate(polys):
        faces.append(tuple(i+start for i in p))
        paint.append(k[j] if isinstance(k,list) else k)
def frame(axis):
    v=Vector(axis).normalized()
    u=v.cross(Vector((0,0,1)) if abs(v.z)<.92 else Vector((1,0,0))).normalized()
    return u,v.cross(u),v
def tube(a,b,r,k,n=10,top=None,phase=0):
    a=Vector(a);b=Vector(b);u,v,d=frame(b-a)
    top=r if top is None else top
    points=[p+(u*cos(j*tau/n+phase)+v*sin(j*tau/n+phase))*s for p,s in ((a,r),(b,top)) for j in range(n)]
    polys=[tuple(reversed(range(n))),tuple(range(n,n*2))]
    polys.extend((j,(j+1)%n,(j+1)%n+n,j+n) for j in range(n))
    chunk(points,polys,k)
def disk(x,y,z,r,d,k,n=16):
    tube((x,y,z-d/2),(x,y,z+d/2),r,k,n)
def stalk(x,y,z,r,h,k,n=12,top=None):
    tube((x,y-h/2,z),(x,y+h/2,z),r,k,n,top)
def egg(c,r,k,n=12,m=7,tilt=0):
    # A low-poly ellipsoid with deliberate, controllable facets.
    points=[];polys=[]
    basis=Matrix.Rotation(tilt,3,'Z')
    for i in range(1,m):
        phi=pi*i/m
        for j in range(n):
            a=tau*j/n
            points.append(Vector(c)+basis@Vector((r[0]*sin(phi)*cos(a), r[1]*cos(phi), r[2]*sin(phi)*sin(a))))
    for i in range(m-2):
        for j in range(n):
            a=i*n+j;b=i*n+(j+1)%n
            polys.append((a,b,b+n,a+n))
    for i,side in ((0,1),(m-2,-1)):
        tip=len(points);points.append(Vector(c)+basis@Vector((0,r[1]*side,0)))
        for j in range(n):polys.append((tip,i*n+j,i*n+(j+1)%n))
    chunk(points,polys,k)
def panel(path,z,thick,k):
    n=len(path);points=[(x,y,z+dz) for dz in (-thick*.5,thick*.5) for x,y in path]
    polys=[tuple(range(n)),tuple(reversed(range(n,n*2)))]
    polys.extend((j,(j+1)%n,(j+1)%n+n,j+n) for j in range(n))
    chunk(points,polys,k)
def box(x,y,z,w,h,d,k,cut=0):
    a=x-w*.5;b=x+w*.5;c=y-h*.5;e=y+h*.5;t=min(cut,w*.42,h*.42)
    if t>0: path=[(a+t,c),(b-t,c),(b,c+t),(b,e-t),(b-t,e),(a+t,e),(a,e-t),(a,c+t)]
    else:path=[(a,c),(b,c),(b,e),(a,e)]
    panel(path,z,d,k)
def ring(x,y,z,r,s,d,k,n=18):
    points=[(x+q*cos(tau*i/n),y+q*sin(tau*i/n),z+dz) for dz in (-d/2,d/2) for q in (r,s) for i in range(n)]
    polys=[]
    for j in range(n):
        a=j;b=(j+1)%n
        for u,v in ((0,1),(1,3),(3,2),(2,0)):polys.append((a+u*n,b+u*n,b+v*n,a+v*n))
    chunk(points,polys,k)
def star(x,y,z,r,k='sun',n=4):
    panel([(x+cos(tau*i/(2*n))*(r if i%2==0 else r*.38),y+sin(tau*i/(2*n))*(r if i%2==0 else r*.38)) for i in range(n*2)],z,.075*r,k)
def zig(x,y,z,w,k):
    panel([(x+w*u,y+w*v) for u,v in ((-.63,-.65),(-.03,-.65),(.64,0),(-.03,.65),(-.63,.65),(.03,0))],z,.012,k)
def finish():
    # Recalculate each disconnected solid before triangulation so every visible surface has consistent winding.
    mesh=bpy.data.meshes.new(tag)
    mesh.from_pydata(verts,[],faces)
    keys=sorted(set(paint))
    for key in keys:
        mat=bpy.data.materials.get(key) or bpy.data.materials.new(key)
        mat.diffuse_color=(*rgb(key),1);mesh.materials.append(mat)
    for i,f in enumerate(mesh.polygons):f.material_index=keys.index(paint[i])
    bm=bmesh.new();bm.from_mesh(mesh);bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces))
    bmesh.ops.triangulate(bm,faces=list(bm.faces));bm.to_mesh(mesh);bm.free()
    mesh.update()
    ob=bpy.data.objects.new(tag,mesh);source.objects.link(ob)
    ns={};uv={};groups=collections.defaultdict(list)
    def index(table,pt):
        key=tuple(round(x,7) for x in pt)
        return table.setdefault(key,len(table)+1)
    def fmt(vals):return ' '.join(f'{x:.7f}'.rstrip('0').rstrip('.') for x in vals)
    points=[v.co for v in mesh.vertices]
    lo=[min(p[i] for p in points) for i in range(3)]
    hi=[max(p[i] for p in points) for i in range(3)]
    for f in mesh.polygons:
        assert len(f.vertices)==3
        a,b,c=[points[i] for i in f.vertices]
        normal=(b-a).cross(c-a)
        if normal.length < 1.e-10:raise ValueError((tag,tuple(a),tuple(b),tuple(c)))
        normal.normalize()
        ni=index(ns,Vector([v*s for v,s in zip(normal,scale)]).normalized())
        axis=max(range(3),key=lambda i:abs(normal[i]))
        corners=[]
        for i in f.vertices:
            uv_idx=index(uv,[(points[i][k]-lo[k])/(hi[k]-lo[k]) for k in range(3) if k!=axis])
            corners.append(f'{i+1}/{uv_idx}/{ni}')
        groups[keys[f.material_index]].append('f '+' '.join(corners))
    lines=['# Dawn Relay | original SparkEngine SparkGameMMOFPS art','mtllib '+tag+'.mtl','o '+tag]
    lines+=['v '+fmt([a/b for a,b in zip(p,scale)]) for p in points]
    lines+=['vt '+fmt(p) for p in uv]; lines+=['vn '+fmt(p) for p in ns]
    mtl=['# Dawn Relay | solid faceted diffuse palette']
    for k,tri in sorted(groups.items()):
        lines+=['usemtl Dr_'+k]+tri
        mtl+=['','newmtl Dr_'+k,'Kd '+fmt(rgb(k)),'Ks 0.15 0.15 0.15','Ns 28','d 1','illum 2']
    for ext,content in [('obj',lines),('mtl',mtl)]:
        (kit/(tag+'.'+ext)).write_bytes(('\n'.join(content)+'\n').encode('ascii'))
    assets[tag]=dict(scale=list(scale),count=len(points),triangles=len(mesh.polygons),materials=keys,
                     lo=lo,hi=hi,uv=len(uv),normals=len(ns))
    # Keep an editable copy in Blender's Z-up modelling frame.
    ob.data.transform(Matrix(((1,0,0,0),(0,0,1,0),(0,1,0,0),(0,0,0,1))))
    ob.data.flip_normals();ob.data.update()
    print('Export',tag,len(points),len(mesh.polygons),len(keys),flush=True)

def transform(start,rot=(0,0,0),p=(0,0,0),s=(1,1,1)):
    m=Matrix.Rotation(rot[2],3,'Z')@Matrix.Rotation(rot[1],3,'Y')@Matrix.Rotation(rot[0],3,'X')@Matrix.Diagonal(Vector(s))
    for j in range(start,len(verts)):verts[j]=Vector(p)+m@verts[j]
def arc(x,y,z,r,h,a,b,t,k,n=20):
    # Continuous circular strip, including its end caps.
    points=[]
    for i in range(n+1):
        phi=a+(b-a)*i/n
        for radius,d in ((r,-t/2),(r,t/2),(h,t/2),(h,-t/2)):
            points.append((x+radius*cos(phi),y+radius*sin(phi),z+d))
    polys=[(3,2,1,0),tuple(4*n+j for j in range(4))]
    for i in range(n):
        for j in range(4):
            a=4*i+j;b=4*i+(j+1)%4
            polys.append((a,b,b+4,a+4))
    chunk(points,polys,k)
def vane(path,y,thick,k):
    start=len(verts);panel(path,0,thick,k);transform(start,(pi/2,0,0),(0,y,0))
def tile(x,y,z,w,d,k,depth=.03,rot=0,cut=.1):
    start=len(verts);box(0,0,0,w,d,depth,k,cut);transform(start,(pi/2,rot,0),(x,y,z))
def pad(x,y,z,r,h,k):
    start=len(verts);ring(0,0,0,r,h,.015,k,48);transform(start,(pi/2,0,0),(x,y,z))

# Meridian relief ferry. Longitudinal cross sections run from the faceted
# rescue capsule through a lifting body to the narrow central exhaust.
begin('meridian')
def hull(stations,k):
    points=[];polys=[]
    for x,y,h,w in stations:
        for u,v in ((-.64,1),(.64,1),(1,.45),(1,-.51),(.48,-1),(-.48,-1),(-1,-.51),(-1,.45)):
            points.append((x,y+h*v,w*u))
    for i in range(len(stations)-1):
        for j in range(8):
            a=i*8+j;b=i*8+(j+1)%8
            polys.append((a,b,b+8,a+8))
    polys+=[tuple(reversed(range(8))),tuple(range(len(points)-8,len(points)))]
    chunk(points,polys,k)
hull([(-14,-.6,.40,.84),(-11,-.4,1.35,1.94),(-6,0,2.5,2.81),(4,0,2.44,2.94),(10,.35,1.6,2.23),(13,.6,.9,1.38)],'alloy')
hull([(-13.9,-.5,.55,.96),(-11,-.48,1.19,2.05),(-6,-.33,2.05,2.9),(-3,-.33,2.06,2.93)],'china')
hull([(-12.2,.38,.20,1.49),(-9.5,1.19,.8,2.12),(-6.5,1.57,1.10,2.45),(-5.7,1.65,1.06,2.41)],'night')
hull([(-11.94,.59,.20,1.4),(-9.6,1.31,.82,2),(-8.74,1.42,.9,2.06)],'ocean')
hull([(-8.45,1.49,.90,2.1),(-6.63,1.71,1.03,2.34),(-6.20,1.71,1.06,2.3)],'ocean')
hull([(-5.89,1.72,1.11,2.4),(-4.2,1.38,1.58,2.84),(-2.15,1.25,1.65,2.94)],'ember')
hull([(-2,1.11,1.74,2.98),(2.5,1.03,1.66,3.0),(6.9,1.01,1.4,2.74)],'china')
hull([(7,.97,1.37,2.7),(9.1,.97,1.3,2.55),(11,.86,1.05,2.01)],'ember')
hull([(-14.13,-.42,.29,.92),(-12.34,-.42,.63,1.7)],'ember')
box(-13.76,-.82,0,.98,.23,1.86,'carbon',.09)
box(-14.24,-.38,0,.09,.17,1.37,'aqua')
box(-4.9,2.96,0,1.2,.17,2.1,'amber')
# Deck radiator gills, raised beacon, aerials, service stencils.
for i in range(9):box(-1.4+.8*i,2.85-i*.043,0,.53,.25,1.7,'alloy',.08)
for d in (-1,1):
    box(1.7,2.72,d*1.31,6.7,.38,.27,'amber',.10)
    for i in range(3):box(-10.8+i*.5,-.31,d*(2.13+.07*i),.29,.46,.12,'carbon')
    tube((-10.25,1.89,d*1.0),(-8.91,2.31,d*1.2),.055,'aqua',6)
    tube((-8.39,2.42,d*1.27),(-6.67,2.78,d*1.5),.06,'aqua',6)
    # Flank hatch, inset observation port and twin climb bars.
    panel([(-9.46,-1.28),(-6,-1.85),(-2.85,-1.85),(-2.85,1.32),(-6,1.32),(-9.46,.12)],d*2.78,.36,'alloy')
    box(-4.99,-.13,d*3.01,3.27,2.98,.23,'ember',.46)
    box(-4.99,.79,d*3.14,2.34,.35,.08,'carbon',.10)
    box(-4.95,.81,d*3.205,1.72,.12,.06,'aqua')
    for y in (-.82,-.18):
        panel([(-6.03,y+.37),(-5.04,y-.02),(-4.05,y+.37),(-4.05,y+.02),(-5.04,y-.42),(-6.03,y+.02)],d*3.18,.08,'chalk')
    for j in range(5):
        box(-2.35+j*.95,-1.3,d*2.95,.76,1.62,.33,'nickel',.17)
        box(-2.35+j*.95,-.79,d*3.11,.38,.18,.07,'aqua')
    # Swept wing roots, orange caps and inset walkway.
    vane([(-3,d*1.85),(2,d*10.47),(5.5,d*10.47),(6.9,d*2.64)],.31,1.18,'alloy')
    vane([(-2.8,d*1.9),(2.22,d*10.22),(5.3,d*10.22),(6.69,d*2.53)],.99,.38,'china')
    vane([(-2.93,d*2.11),(2.09,d*10.46),(3.21,d*10.46),(-1.64,d*2.11)],1.22,.14,'ember')
    vane([(3.58,d*4.18),(3.12,d*7.36),(5.61,d*7.36),(6.23,d*4.18)],1.21,.10,'nickel')
    for j in range(4):tile(4.68-.1*j,1.32,d*(4.48+j*.65),1.79,.35,'alloy')
    vane([(4.4,d*4.4),(7.1,d*5.64),(13.78,d*6.8),(13.88,d*4.67),(8,d*3.61)],.34,.87,'china')
    vane([(7,d*4.6),(10.8,d*5.51),(11.41,d*4.72),(6.7,d*3.84)],.82,.25,'ember')
    # Twin canted vertical stabilizers.
    start=len(verts)
    panel([(7,-.1),(11.3,5.26),(15.77,5.26),(13.32,0),(9.67,-1.41)],0,.43,'ember')
    panel([(8,.19),(10.6,3.46),(13.39,3.46),(12.1,.24)],0,.59,'china')
    panel([(10.96,3.93),(11.42,4.65),(15.7,4.65),(15.32,3.93)],0,.54,'amber')
    panel([(12.02,.1),(14.7,4.3),(15.14,4.3),(13.56,.1)],0,.68,'alloy')
    for j in range(2):box(11.08+.57*j,1.88,0,.29,1.57,.71,'ocean')
    transform(start,(d*.33,0,0),(0,.2,d*5.4))
    # Ducted vector lift. Hollow fans, rotor vanes, inset cyan annuli.
    start=len(verts)
    for r,s,z,depth,k in ((3.63,2.55,0,2.09,'alloy'),(3.75,2.8,.72,.76,'ember'),
                          (3.71,3.5,1.16,.22,'china'),(3.45,2.85,1.17,.24,'amber'),
                          (2.85,2.54,1.06,.29,'carbon'),(2.53,2.44,.97,.12,'aqua'),
                          (3.66,2.55,-.88,.55,'nickel'),(3.37,2.68,-1.23,.19,'aqua')):
        ring(0,0,z,r,s,depth,k,24)
    for i in range(6):
        arc(0,0,1.335,3.4,2.98,i*tau/6,i*tau/6+.60,.09,'carbon',4)
        arc(0,0,1.4,3.28,3.15,i*tau/6+.05,i*tau/6+.48,.09,'aqua',4)
    for i in range(11):
        start1=len(verts)
        panel([(.44,-.08),(.62,.24),(2.55,.49),(2.32,-.04)],.32,.16,'nickel')
        transform(start1,(0,0,tau*i/11))
    disk(0,0,.18,.91,.8,'carbon')
    disk(0,0,.65,.62,.32,'ember')
    ring(0,0,.83,.61,.42,.13,'aqua',14)
    disk(0,0,.92,.24,.26,'chalk',12)
    transform(start,(-pi/2-d*.22,0,.11),(2.8,.64,10.5*d))
    box(3.1,.36,d*14.13,2.5,1.16,.72,'carbon',.3)
    box(3.12,.58,d*14.49,1.55,.37,.24,'aqua',.08)
    tube((10,.32,d*2),(14,.58,d*2.3),1.24,'alloy',12,1.02)
    tube((13,.57,d*2.27),(14.3,.58,d*2.37),1.08,'nickel',12,.91)
    tube((14.3,.58,d*2.37),(14.65,.59,d*2.4),.78,'aqua',12,.7)
    box(6.77,-.75,d*2.96,4.49,1.33,.43,'carbon',.38)
    for j in range(6):box(5.24+.53*j,-.74,d*3.21,.34,.85,.12,'rim')
    box(-4.1,-2.5,d*1.48,3.7,.96,1.3,'carbon',.23)
    box(-4.33,-2.93,d*1.48,2.6,.28,.88,'amber')
    tube((-6,-1.3,d*1.92),(-8.4,-2.67,d*2.3),.12,'nickel',6)
    box(-8.35,-2.59,d*2.26,.54,.4,.38,'signal')
box(7.31,2.47,0,2.21,.57,1.66,'carbon',.13)
for j in (-1,1):tube((7.63,2.41,.53*j),(8.93,4.48,.64*j),.12,'nickel',6,.035)
box(6.76,2.81,0,.62,.23,1.08,'aqua',.08)
finish()

# Ground relief over the existing 72 by 80 metre deck and the command deck.
# Keep the runway open to the original barricades and rover pads.
begin('apron')
for x in range(-5,8):
    for z in range(-7,5):
        tile(x*8,.092,z*8,7.95,7.95,'asphalt' if (x+z)%3 else 'grid',.012,cut=.41)
for i in range(11):
    x=-42.8;z=-51+i*8
    tile(x,.31,z,2.2,7.8,'shadow',.53,cut=.49)
    tile(x,.61,z,1.67,6.82,'rail',.18)
    tile(x,.76,z,1.36,2.3,'amber',.22)
    tile(x,.92,z,1.13,1.16,'china',.12)
    if i%3==0:
        box(x,2,z,2.71,3.94,4.4,'shadow',.46)
        box(x,4,z,2.48,.46,4.1,'rail')
        box(x+1.39,3.1,z,.23,.61,2.37,'aqua')
for x in (-36,41):
    for z in (-52,-34,-16,2,20):
        tile(x,.115,z,.41,17.41,'rail')
for i in range(9):
    for x in (-26,33):
        tile(x,.122,-43+8*i,.48,3.71,'amber')
for cx,cz,r in ((25.5,-26.5,9.6),(7,-7,7.25),(-2,14,10.1)):
    stalk(cx,.116,cz,r,.031,'shadow',36)
    stalk(cx,.137,cz,r*.81,.012,'grid',36)
    pad(cx,.157,cz,r*.93,r*.89,'rail')
    pad(cx,.175,cz,r*.73,r*.7,'nickel')
    for i in range(6):
        start=len(verts)
        a=tau*i/6+.1
        arc(0,0,0,r*.96,r*.90,a,a+.67,.023,'china',6)
        arc(0,0,0,r*.84,r*.79,a,a+.49,.023,'amber',6)
        transform(start,(pi/2,0,0),(cx,.188,cz))
        phi=a+.72
        tile(cx+r*cos(phi),.22,cz+r*sin(phi),.73,1.6,'carbon',.27,-phi)
        tile(cx+r*cos(phi),.38,cz+r*sin(phi),.44,1.11,'aqua',.11,-phi)
for x in (3,13):
    tile(x,.157,-42,.34,25,'china')
    tile(x+(.46 if x==3 else -.46),.167,-42,.17,25,'amber')
    for i in range(7):
        tile(x,.19,-54+i*3.8,.81,1.73,'carbon')
        tile(x,.224,-54+i*3.8,.52,1.46,'rim')
for i in range(4):
    z=-52+i*4.4
    vane([(5,z),(8,z+1.33),(11,z),(11,z+.75),(8,z+2.08),(5,z+.75)],.16,.041,'amber' if i%2 else 'china')
# Warm-white top guides and green inset LEDs along the approach.
for i in range(6):
    tile(7.8+i*1.13,.163,-30.63,.58,.73,'china')
    tile(8.7+i*1.13,.163,-29.4,.48,.63,'rail')
    tile(17.8,.163,-8+4*i,.24,2.82,'aqua')
# Raised perimeter with recessed lamps and cargo clamping posts.
for x,z,rot in [(x,-41,0) for x in (-20,-12,-4,20,28,36)]+[(39,z,pi/2) for z in (-34,-26,-18,-10,-2,6,14)]:
    start=len(verts)
    box(0,.47,0,7.81,.88,.91,'shadow',.32)
    box(0,.98,0,7.69,.36,1.03,'rail',.13)
    for d in (-1,1):
        box(2.48*d,1.22,0,1.32,.16,1.12,'amber')
        box(2.48*d,.56,-.52,1.14,.23,.08,'aqua')
    box(0,1.18,0,1.08,.15,1.14,'china')
    transform(start,(0,rot,0),(x,0,z))
for x,z in ((17,-42),(34,-40),(-1,-42),(40,-10),(40,-30),(40,12)):
    stalk(x,1,z,1.28,1.83,'shadow',8,.86)
    stalk(x,1.85,z,1.02,.59,'amber',8)
    stalk(x,3.36,z,.4,3.65,'rail',8,.27)
    for i in range(3):stalk(x,2.56+i*.82,z,.48,.29,'china',8)
    stalk(x,5.3,z,.81,.34,'carbon',8)
    stalk(x,6.01,z,.52,1.10,'aqua',8)
    stalk(x,6.65,z,.71,.23,'carbon',8)
for x,z in ((22,-37),(27,-37),(32,-37),(32,-32),(-8,-36),(37,-2),(37,-6)):
    box(x,1.46,z,3.8,2.73,3.19,'shadow',.47)
    box(x,1.53,z,3.43,2.68,3.41,'rail',.29)
    for u in (-1,1):
        box(x+u*1.36,1.62,z,.38,3,3.64,'amber',.09)
    box(x,1.73,z-1.74,1.56,.5,.17,'china')
    tile(x,2.95,z,1.44,2.41,'grid')
finish()

# Distant transit loop, Horizon radiators and freestanding faceted basalt
# ridges in front of a short-lived stratospheric glow. The permanent zone
# sky, weather and lighting state are untouched when this set is retired.
begin('highline')
for i,(lo,hi,tone) in enumerate(((-25,36,'f89168'),(36,48,'e37567'),(48,56,'cc6362'),(56,64,'ad575f'),
                               (64,72,'8d5064'),(72,81,'73486a'),(81,91,'5e4266'),(91,103,'4b3b60'),
                               (103,118,'373357'),(118,140,'2b2d4e'),(140,410,'202746'))):
    k='stratum'+str(i);pal[k]=tone
    box(0,(hi+lo)/2,236,1840,hi-lo,.7,k)
for i in range(120):
    x=490*sin(i*2.745);y=74+78*(.5+.5*cos(i*1.347))
    if i%8==1:star(x,y,214,1.48,'signal')
    else:disk(x,y,214,.17+.33*(.5+.5*sin(i*2.73)),.35,'smoke',5)
for i in range(10):
    x=-510+i*106;y=53+10*cos(i*.88);w=54+20*sin(i*1.47)
    panel([(x-w,y),(x-w*.3,y+2.6),(x+w,y+4.1),(x+w*.17,y+1.2)],202,.55,'pale')
    panel([(x-w*.1,y+4),(x+w*.3,y+5.6),(x+w,y+5.8),(x+w*.53,y+4.9)],202,.55,'sky')
def mound(x,z,h,w,material,top):
    n=7
    faces1=[tuple(reversed(range(n))),tuple(range(2*n,3*n))]
    points=[]
    for i,(r,y) in enumerate(((1.1,-12),(.65,h*.70),(.45,h))):
        for j in range(n):
            a=tau*(j+i*.18)/n
            points.append((x+w*(r*cos(a)+.18*i),y+i*sin(a+z)*h*.045,z+w*r*.61*sin(a)))
    mats=[material,top]
    for i in (0,n):
        for j in range(n):
            a=i+j;b=i+(j+1)%n
            faces1.append((a,b,b+n,a+n))
            mats.append(top if i==n and j in (0,3,4) else material)
    chunk(points,faces1,mats)
for i in range(22):
    x=-420+i*40
    mound(x,67,30+13*cos(i*.81)+7*sin(i*4.5),46,'sky','pale')
for i in range(21):
    x=-300+i*30
    mound(x,18,14+6*sin(i*2)+11*(.5+.5*cos(i*.78)),32,'bluff','dusk')
for i in range(18):
    x=-200+i*23
    mound(x,-32,8+8*cos(i*1.8)**2,21,'ridge','bluff')
# A suspended relay track seen against the sanctuary orbital sky.
cx,cy=102,4
for r,s,z,d,k in ((55,48,9,7,'alloy'),(52,51,5,3,'cold'),(50,48,4,1,'amber'),
                  (47,46.4,3,.9,'aqua'),(59,58.25,8,.8,'pale')):
    arc(cx,cy,z,r,s,-.44,pi+.44,d,k,72)
for i in range(13):
    a=i*pi/12
    arc(cx,cy,4,55.5,52.6,a-.103,a+.103,2,'smoke' if i%3 else 'ember',5)
    arc(cx,cy,2.7,54.3,53.6,a-.071,a+.04,1,'alloy',4)
    start=len(verts)
    box(55.6,0,0,7.8,1.55,2.8,'nickel')
    transform(start,(0,0,a),(cx,cy,7))
# Solar collector seen through the loop, surrounded by a thin rim.
disk(cx-5,cy+24,26,20.1,2,'flare',64)
ring(cx-5,cy+24,24.5,21.66,21.02,1,'signal',64)
arc(cx-5,cy+24,23,25,24.7,.3,2.43,.81,'pale',44)
for x,z,h in ((-96,-65,53),(-77,-66,34),(-58,-71,26),(35,-48,32),(41,-42,22),
              (147,-45,28),(160,-62,41),(173,-74,22),(188,-50,39)):
    panel([(x-6,-2),(x-4,h*.71),(x-1,h),(x+3,h),(x+4,h*.26),(x+7,-2)],z,8,'ridge')
    panel([(x-3,.4*h),(x-1,h-2),(x+2,h-2),(x+1,h*.56)],z-4.9,2,'cold')
    box(x+.58,h+.6,z,5,1.33,6,'amber')
    stalk(x+.6,h+4,z,.61,7,'alloy',6)
    stalk(x+.6,h+8,z,.78,1.9,'aqua',6)
    for j in range(5):box(x,h*.23+2.41*j,z-4.3,4.2,.66,.9,'rim' if j%2 else 'pale')
# Foreground shadow belt breaks up the plateau beyond the aircraft.
for i in range(18):
    mound(64+i*5,-169+i*6.5,6.0+3*cos(i),10,'ridge','bluff')
for i in range(18):
    mound(-180+i*18,-85-7*cos(i),6+4*sin(i*.87),19,'ridge','bluff')
for i in range(18):
    x=i*22-230
    box(x,1.1,-105,21.92,4.5,14,'alloy')
    box(x,3.6,-105,21.2,.8,12,'nickel')
    for j in range(3):box(x+j*2-8,2,-112,1.2,.91,1,'amber')
for i in range(14):
    mound(-149+i*6,-171+i*6,7.6+3*sin(i),13,'ridge','bluff')
# Anchor the prop inside Sanctuary Haven. The distant geometry itself is
# presentation-only and the whole set is removed before local deployment.
transform(0,p=(0,0,math.hypot(10.8,27)))
finish()

def digest(f):return hashlib.sha256(f.read_bytes()).hexdigest()
def unlit(name,rgb,basic=False,em=0):
    m=bpy.data.materials.new(name)
    tree=m.node_tree
    tree.nodes.clear()
    def node(kind,*inputs,**kwargs):
        nd=tree.nodes.new(kind)
        for key,val in kwargs.items():setattr(nd,key,val)
        for i,v in enumerate(inputs):
            if isinstance(v,bpy.types.NodeSocket):tree.links.new(v,nd.inputs[i])
            elif v is not None:nd.inputs[i].default_value=v
        return nd.outputs[0] if len(nd.outputs) else None
    def dot(a,b):
        n=tree.nodes.new('ShaderNodeVectorMath')
        n.operation='DOT_PRODUCT'
        tree.links.new(a,n.inputs[0])
        if isinstance(b,bpy.types.NodeSocket):tree.links.new(b,n.inputs[1])
        else:n.inputs[1].default_value=b
        return node('ShaderNodeMath',n.outputs['Value'],0,operation='MAXIMUM')
    def vec(op,*args):return node('ShaderNodeVectorMath',*args,operation=op)
    if basic:
        # Approximation of the basic forward path on UNORM, no shadow or reflection.
        geo=tree.nodes.new('ShaderNodeNewGeometry')
        n=geo.outputs['Normal']
        sun=dot(n,Vector((-.904,-.410,.120)).normalized())
        fill=dot(n,geo.outputs['Incoming'])
        diffuse=vec('SCALE',(.85,.612,.357),None,None,sun)
        facing=vec('SCALE',(.35,.3325,.308),None,None,fill)
        light=vec('ADD',vec('ADD',diffuse,facing),(.2475+em,.216+em,.189+em))
        color=vec('MULTIPLY',light,rgb)
    else:color=(*rgb,1)
    node('ShaderNodeOutputMaterial',node('ShaderNodeEmission',color))
    return m


glow={'meridian':.22,'highline':.27,'apron':.18}
readback={}
for key,record in assets.items():
    fn=kit/(key+'.obj')
    kd={}
    for row in fn.with_suffix('.mtl').read_text().splitlines():
        if row.startswith('newmtl '):paint_name=row.split()[1]
        if row.startswith('Kd '):kd[paint_name]=tuple(map(float,row.split()[1:]))
    record['obj_sha256']=digest(fn);record['mtl_sha256']=digest(fn.with_suffix('.mtl'))
    assert 'FINISHED' in bpy.ops.wm.obj_import(filepath=str(fn),forward_axis='Z',up_axis='Y')
    objects=list(bpy.context.selected_objects)
    assert len(objects)==1
    obj=objects[0]
    M=obj.matrix_world.copy()
    obj.data.transform(Matrix.Diagonal((-1,1,1,1))@M);obj.data.flip_normals()
    obj.matrix_world=Matrix.Identity(4)
    obj.data.update()
    assert len(obj.data.vertices)==record['count']
    assert len(obj.data.polygons)==record['triangles']
    assert len(obj.data.uv_layers)==1 and all(f.area>0 for f in obj.data.polygons)
    assert all(len(f.vertices)==3 for f in obj.data.polygons)
    assert set(m.name.split('.')[0] for m in obj.data.materials)==set(kd)
    for i,m in enumerate(obj.data.materials):
        k=m.name.split('.')[0]
        obj.data.materials[i]=unlit(key+' | '+k,kd[k],True,glow[key])
    for col in list(obj.users_collection):col.objects.unlink(obj)
    installed.objects.link(obj)
    readback[key]=obj
    obj.hide_render=True
    v=[(p.co.x,p.co.z,p.co.y) for p in obj.data.vertices]
    for j in range(3):
        assert abs(min(a[j] for a in v)*record['scale'][j]-record['lo'][j])<.0001,(key,j,record['lo'],v[0])
        assert abs(max(a[j] for a in v)*record['scale'][j]-record['hi'][j])<.0001,(key,j,record['hi'][j],max(a[j] for a in v))
(root/'inventory.json').write_bytes((json.dumps(assets,indent=2)+'\n').encode())
print('Independent OBJ readback complete',flush=True)
if args.export_only:sys.exit(0)
for col in (source,installed):col.hide_render=True
presentation=collection('03 Relay | stage placement')
def place(key,x,y,z,scale=None,yaw=0,roll=0):
    ob=readback[key].copy();presentation.objects.link(ob);ob.hide_render=False
    ob.location=(x,z,y)
    ss=scale or (1,1,1)
    ob.scale=(ss[0],ss[2],ss[1])
    ob.rotation_euler=(Matrix.Rotation(-math.radians(yaw),3,'Z')@Matrix.Rotation(-math.radians(roll),3,'Y')).to_euler()
    return ob
def cam(loc,aim,fov):
    x,y,z=loc;u,v,w=aim
    C.location=Vector((x,z,y))
    C.rotation_euler=(Vector((u,w,v))-C.location).to_track_quat('-Z','Y').to_euler()
    C.data.sensor_fit='VERTICAL';C.data.lens=C.data.sensor_height/(2*math.tan(math.radians(fov)*.5))
bpy.ops.object.camera_add();C=bpy.context.object;S.camera=C
C.data.sensor_height=24;C.data.clip_end=1600

# Editable file contains only original pieces. Existing MMOFPS assets are
# optionally placed afterwards to estimate overlap against the real overview.
def clear():
    for ob in list(presentation.objects):bpy.data.objects.remove(ob,do_unlink=True)
def frame_at(t):
    x=229+4*sin(.16*t);y=50+.6*sin(.24*t);z=3774+2*(1-cos(.16*t))
    cam((x,y,z),(253,28.5,3834),60)
    if 'apron' in assets:place('apron',246,24,3840)
    if 'highline' in assets:place('highline',303.2,24,3959.5,yaw=21.8014)
    if 'meridian' in assets:place('meridian',266.5+.8*sin(.24*t),36+.38*sin(.56*t),3813,scale=(1.04,)*3,yaw=5+1.8*sin(.16*t))
if not args.draft:
    source.hide_viewport=True;installed.hide_viewport=True
    S.render.filepath='//Dawn-Relay.png'
    S.render.resolution_x=1264;S.render.resolution_y=681;S.render.resolution_percentage=100
    frame_at(0)
    bpy.ops.wm.save_as_mainfile(filepath=str(root/'Relay.blend'),compress=True)
    clear()
backdrop=collection('04 Offline study only')
if args.kit:
    context=[
        ["../Plane",[246,24.02,3840],0,[72,1,80],[0.31,0.35,0.41,1],0],
        ["../Plane",[262,24.05,3826],0,[28,1,28],[0.42,0.47,0.54,1],0],
        ["buildings/sanc_plaza_core",[280,24,3868],0,[0.85,0.85,0.85],[0.72,0.86,1,1],0.3],
        ["buildings/sanc_holo_tree",[258,24,3824],15,[1,1,1],[0.42,0.88,1,1],0.75],
        ["buildings/sanc_holo_tree",[270,24,3842],-25,[1,1,1],[0.5,0.92,0.96,1],0.75],
        ["buildings/sanc_spawn_pad",[256,23.2,3812],0,[1.15,1,1.15],[0.58,0.8,1,1],0.45],
        ["buildings/sanc_terminal",[261,24,3818],150,[1,1,1],[0.7,0.86,1,1],0.5],
        ["buildings/warpgate_auc",[246,24.52,3882],16,[0.82,0.82,0.82],[0.66,0.78,0.98,1],0.22],
        ["buildings/cap_tower",[272,24,3858],-25,[1,1,1],[0.84,0.78,0.64,1],0.18],
        ["buildings/outpost_tower",[224,24.02,3846],35,[2.3,2.3,2.3],[0.76,0.78,0.82,1],0],
        ["buildings/comms_relay",[220,24,3864],40,[1,1,1],[0.68,0.76,0.88,1],0.15],
        ["buildings/barracks",[227,24,3826],68,[1,1,1],[0.74,0.72,0.68,1],0],
        ["buildings/landing_pad",[244,24,3854],14,[1,1,1],[0.6,0.65,0.72,1],0],
        ["Kit/vehicle_pad",[253,24.06,3833],-18,[1,1,1],[0.86,0.88,0.92,1],0],
        ["Kit/field_rover",[253,24.24,3833],-151,[1,1,1],[0.92,0.73,0.42,1],0],
        ["Kit/field_rover",[267.2,24.05,3820.5],115,[1.25,1.25,1.25],[0.46,0.74,1,1],0],
        ["Kit/deployable_barricade",[246.5,24.05,3820.5],-145,[1.05,1.05,1.05],[0.92,0.76,0.36,1],0],
        ["Kit/deployable_barricade",[250.5,24.05,3819.5],-155,[1.05,1.05,1.05],[0.92,0.76,0.36,1],0],
        ["Kit/comms_relay",[265,24.05,3835],-35,[1,1,1],[0.58,0.84,0.98,1],0.25],
        ["Kit/supply_drop_pod",[238.5,24.05,3837.5],25,[1.05,1.05,1.05],[0.94,0.6,0.26,1],0.2],
        ["characters/colossus",[250.5,24.06,3835.5],-155,[1.08,1.08,1.08],[0.42,0.64,0.98,1],0],
        ["characters/soldier",[256.2,24.06,3814.8],-150,[1.05,1.05,1.05],[0.94,0.38,0.38,1],0],
        ["characters/soldier",[240.8,24.06,3835.2],-130,[1.05,1.05,1.05],[0.68,0.86,0.98,1],0],
        ["characters/char_striker",[248.2,24.06,3822.4],-140,[1.05,1.05,1.05],[0.76,0.48,0.96,1],0],
        ["characters/char_bulwark",[252.2,24.06,3821.4],-152,[1.08,1.08,1.08],[0.94,0.78,0.36,1],0],
        ["Kit/tf_twin_aa_turret_emplacement",[236.5,24.05,3818.5],-125,[1.4,1.4,1.4],[1,0.68,0.34,1],0.06],
        ["Kit/tf_dropship_landing_beacon_pad",[271.5,24.06,3813.5],-135,[1.18,1.18,1.18],[0.42,0.83,1,1],0.16],
        ["Kit/tf_phased_radar_array",[254,24.05,3846],-137,[2.5,2.5,2.5],[0.72,0.89,1,1],0.11],
        ["Kit/tf_field_power_turbine",[279,24.05,3844],-125,[1,1,1],[1,1,1,1],0],
        ["Kit/outpost_bunker",[236,24.05,3842],-155,[1.8,1.8,1.8],[0.86,0.94,0.72,1],0],
        ["Kit/defense_turret",[225,24.05,3818],-155,[1.6,1.6,1.6],[0.64,0.84,1,1],0],
        ["Kit/defense_turret",[278,24.05,3831],-145,[1.6,1.6,1.6],[1,0.72,0.4,1],0],
        ["Kit/deployable_barricade",[229,24.05,3810],180,[1.7,1.4,1.7],[0.78,0.86,0.66,1],0],
        ["Kit/deployable_barricade",[233.4,24.05,3810],180,[1.7,1.4,1.7],[0.78,0.86,0.66,1],0],
        ["Kit/deployable_barricade",[237.8,24.05,3810],180,[1.7,1.4,1.7],[0.78,0.86,0.66,1],0],
        ["Kit/deployable_barricade",[242.2,24.05,3810],180,[1.7,1.4,1.7],[0.78,0.86,0.66,1],0],
        ["Kit/deployable_barricade",[246.6,24.05,3810],180,[1.7,1.4,1.7],[0.78,0.86,0.66,1],0],
        ["Kit/energy_barrier",[254,24.05,3810],180,[1.6,1.6,1.6],[0.42,0.82,1,1],0.35],
        ["Kit/supply_drop_pod",[269,24.05,3824],-150,[1.25,1.25,1.25],[1,0.7,0.4,1],0],
        ["Kit/supply_drop_pod",[271.2,24.05,3824.8],-150,[1.25,1.25,1.25],[1,0.7,0.4,1],0],
        ["Kit/supply_drop_pod",[273.4,24.05,3825.6],-150,[1.25,1.25,1.25],[1,0.7,0.4,1],0],
        ["buildings/spawn_shelter",[272,24,3808],0,[2.5,3.5,2.5],[1,1,1,1],0],
        ["props/barrier_a",[256,24,3840],0,[2,2,2],[1,1,1,1],0],
        ["props/barrier_a",[384,24,3840],0,[2,2,2],[1,1,1,1],0],
    ]
    for ix,(key,pos,yaw,ss,tint,em) in enumerate(context):
        fn=args.kit/(key+'.obj');kd={}
        libs=[l[7:].strip() for l in fn.read_text().splitlines() if l.startswith('mtllib ')]
        for lib in libs:
            for row in (fn.parent/lib).read_text().splitlines():
                row=row.strip()
                if row.startswith('newmtl '):name=row.split()[1]
                if row.startswith('Kd '):kd[name]=tuple(map(float,row.split()[1:4]))
        assert 'FINISHED' in bpy.ops.wm.obj_import(filepath=str(fn),forward_axis='Z',up_axis='Y')
        objects=list(bpy.context.selected_objects)
        if len(objects)>1:
            bpy.context.view_layer.objects.active=objects[0];bpy.ops.object.join()
        o=objects[0];o.data.transform(Matrix.Diagonal((-1,1,1,1))@o.matrix_world.copy());o.data.flip_normals()
        o.matrix_world=Matrix.Identity(4);o.data.update()
        for i,m in enumerate(o.data.materials):
            name=m.name.split('.')[0] if m else ''
            o.data.materials[i]=unlit(key+' | '+name,tuple(c*t for c,t in zip(kd.get(name,(1,1,1)),tint)),True,em)
        for col in list(o.users_collection):col.objects.unlink(o)
        backdrop.objects.link(o);o.location=(pos[0],pos[2],pos[1]);o.scale=(ss[0],ss[2],ss[1])
        o.rotation_euler=(0,0,-math.radians(yaw))
    bpy.ops.mesh.primitive_plane_add(size=880,location=(320,3776,24))
    ground=bpy.context.object;ground.data.materials.append(unlit('Plateau',(.41,.32,.23)))
    for col in list(ground.users_collection):col.objects.unlink(ground)
    backdrop.objects.link(ground)
for shot in args.shots:
    clear()
    backdrop.hide_render=shot=='flight'
    S.render.resolution_percentage=78 if args.draft else 100
    S.render.resolution_x=1264;S.render.resolution_y=681
    if shot=='flight':
        place('meridian',0,0,0)
        cam((-23,12,-29),(0,0,0),38)
    else:
        frame_at({'opening':0,'approach':29.45,'early':9.8,'wide':49.1}[shot])
        if shot=='wide':S.render.resolution_x=1600
    print('CPU preview',shot,flush=True)
    S.render.filepath=str(root/(('check-' if args.draft else '')+shot+'.png'))
    bpy.ops.render.render(write_still=True)
