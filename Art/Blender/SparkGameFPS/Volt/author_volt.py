"""Volt Yard. Original arcade emitters, armored gloves and practice range.
Run with Blender in background, two CPU threads. Coordinates in the builders are
Spark world metres, +X right, +Y up, camera looking along +Z. No external media.
"""
import bpy, bmesh, math, sys, argparse, collections, hashlib, json
from math import sin, cos, pi, tau, sqrt
from mathutils import Vector, Matrix
from pathlib import Path

args=argparse.ArgumentParser()
args.add_argument('--out',type=Path,required=True)
args.add_argument('--shots',nargs='+',default=['hip','aim','reload','rack'])
args.add_argument('--kit',type=Path,help='Optional repo Assets/Models for the authored range sightline study')
args.add_argument('--draft',action='store_true')
args.add_argument('--export-only',action='store_true')
args=args.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
root=args.out.resolve()
kit=root/'Models'/'Volt'
kit.mkdir(exist_ok=True,parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.preferences.filepaths.save_version=0
S=bpy.context.scene
S.unit_settings.system='METRIC'
S.render.engine='CYCLES'
S.cycles.device='CPU'
S.render.threads_mode='FIXED';S.render.threads=2
S.render.image_settings.file_format='PNG';S.render.film_transparent=False
S.render.image_settings.color_mode='RGB';S.render.image_settings.color_depth='8'
S.world=bpy.data.worlds.new('Dawn');S.world.color=(.05,.18,.30)
S.view_settings.view_transform='Raw';S.view_settings.look='None'
S.cycles.samples=2 if args.draft else 6;S.cycles.use_denoising=False
S.cycles.max_bounces=0;S.render.use_persistent_data=False
# These are diffuse coefficients for the engine's Basic path, which writes UNORM.
pal={
    'night':'0a1120','carbon':'192539','alloy':'314663','cold':'6586aa','slate':'4c667c',
    'smoke':'a0b8ca','pearl':'dae0e3','chalk':'fff1bc','amber':'ffad28','ember':'e44a21','ochre':'a4311d',
    'glass':'15739f','teal':'13738e','aqua':'5affff','sky':'58a6c7','plum':'693865','signal':'ff6c54',
    'steel':'537279','olive':'6c814b','lime':'bdff76','sand':'af7251','leather':'74413c','seam':'485365',
    'paint':'decea1','road':'495c64','paver':'3c4b55','blue':'357fd0','coral':'f45c54','pulse':'efad49',
}
def rgb(k):
    a=pal[k];return tuple(int(a[i:i+2],16)/255.0 for i in (0,2,4))
def collection(name):
    col=bpy.data.collections.new(name);S.collection.children.link(col);return col
source=collection('01 Volt | editable metre-scale pieces')
installed=collection('02 Volt | OBJ readback')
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
    lines=['# Volt Yard | original SparkEngine SparkGameFPS art','mtllib '+tag+'.mtl','o '+tag]
    lines+=['v '+fmt([a/b for a,b in zip(p,scale)]) for p in points]
    lines+=['vt '+fmt(p) for p in uv]; lines+=['vn '+fmt(p) for p in ns]
    mtl=['# Volt Yard | solid faceted diffuse palette']
    for k,tri in sorted(groups.items()):
        lines+=['usemtl Vy_'+k]+tri
        mtl+=['','newmtl Vy_'+k,'Kd '+fmt(rgb(k)),'Ks 0.15 0.15 0.15','Ns 28','d 1','illum 2']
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

# Each emitter is an original arcade prop in a right-handed grip. The camera
# looks down positive Z. Keep the common optical axis at local y = 0.112 m.
collection_keys=['kite','swift','beacon','forge','perch','atlas','vortex']
def cuff(a,b,r,paint):
    d=Vector(b)-Vector(a)
    tube(a,b,r,'carbon',10,r*.69)
    for t,k,v in ((.19,'alloy',1.04),(.32,paint,.97),(.47,'alloy',.92),(.65,'cold',.86),(.74,'night',.86)):
        u=Vector(a)+t*d
        tube(u,u+(.05 if t>.6 else .125)*d,r*v,k,10,r*v*.98)
def glove(z,paint,palm):
    # Wrist rolls in from below. Four separate armored knuckles and a thumb
    # wrap around the side of the power pod. Each finger has a separate cap.
    if palm:
        cuff((.188,-.283,-.203),(.022,-.123,-.027),.077,paint)
        egg((.02,-.101,-.011),(.061,.071,.065),'alloy',9,6)
        for i in range(4):
            egg((-.007,-.062-i*.025,.023-i*.005),(.047,.018,.028),'carbon',8,5)
        return
    cuff((-.187,-.287,-.096),(-.071,-.089,z),.076,'ember')
    egg((-.022,-.075,z),(.070,.046,.071),'carbon',10,6)
    egg((-.065,-.062,z),(.032,.056,.071),'alloy',9,6)
    for i in range(4):
        u=z-.047+i*.03
        egg((-.062,-.044+.009*sin(i),u),(.025,.032,.019),'night',7,5)
        box(-.087,-.051,u,.012,.031,.026,'slate',.004)
        box(-.094,-.043,u,.004,.009,.019,'amber' if i==0 else 'cold')
    tube((-.074,-.044,z-.052),(-.061,.001,z+.04),.021,'carbon',8,.016)
    egg((-.064,-.001,z+.036),(.017,.023,.024),'seam',8,5)
for i,key in enumerate(collection_keys):
    begin(key)
    coat=['amber','teal','pearl','ember','glass','olive','ochre'][i]
    stripe=['chalk','aqua','ember','amber','pearl','lime','signal'][i]
    span=[.49,.37,.20,.53,.67,.46,.39][i]
    breadth=[.061,.057,.041,.066,.053,.079,.081][i]
    tail=[-.155,-.119,-.051,-.144,-.144,-.136,-.157][i]
    back=tail+.039
    heavy=i>=5
    # Cloth wrap, trigger hand, bevelled armature and panel seams.
    glove(0,coat,True)
    box(0,-.079,.006,.056,.17,.098,'carbon',.012)
    box(0,-.002,(.127+tail)/2,breadth*1.92,.114,.127-tail,'alloy',.021)
    box(0,.011,(.129+back)/2,breadth*2.04,.096,.129-back,coat,.018)
    box(0,.019,(.136+tail)/2,breadth*1.29,.074,.136-tail,'alloy',.012)
    box(0,.055,(.151+tail)/2,breadth*1.17,.016,.151-tail,'night',.005)
    box(0,.009,tail-.003,breadth*1.84,.099,.014,'carbon',.021)
    # Visible tail readout. It is a decorative power emblem, never an ammo counter.
    if i!=2:
        box(0,.007,tail-.011,breadth*1.52,.069,.011,'alloy',.016)
        box(0,.008,tail-.018,breadth*1.27,.051,.007,'night',.012)
        for d in (-1,1):
            panel([(d*.004,.024),(d*breadth*.47,.009),(d*breadth*.47,-.001),(d*.004,.012)],tail-.023,.003,'aqua')
            box(d*breadth*.72,.026,tail-.018,.009,.009,.005,'slate',.002)
        box(0,-.01,tail-.022,.031,.005,.004,coat)
    # Chromatic armored fins and wraparound rail segments break up the side.
    for d in (-1,1):
        x=d*breadth
        box(x,.007,tail+.02,.014,.067,.047,'slate',.004)
        box(x,.012,tail+.021,.016,.041,.028,stripe,.005)
        box(x*.91,.042,(.12+tail)/2,.016,.023,.12-tail,'cold',.005)
        box(x*1.02,.004,.032,.011,.023,.091,'night',.005)
        box(x*1.12,.004,.034,.005,.009,.075,'aqua',.002)
        if i!=2:
            for q in range(3):
                box(x*1.066,.021,back+.023+.017*q,.009,.034,.009,'night',.003)
        tube((x*.78,.038,tail-.009),(x*.78,.038,tail+.009),.005,'smoke',6)
        box(x*.58,.068,tail+.053,.008,.012,.069,coat,.002)
    for j in range(4):
        z=tail+.016+(.026 if i!=2 else .009)*j
        box(0,.065,z,breadth*.71,.007,.005,'slate',.002)
    # The aperture stays empty. The game's real crosshair remains visible through it.
    lens=.039 if i!=4 else .052
    aperture=.030 if i!=4 else .041
    eye=.112
    sight_z=.025 if i!=4 else -.012
    box(0,.066,sight_z,.065,.019,.083,'alloy',.005)
    box(0,.076,sight_z,.052,.021,.06,'night',.005)
    ring(0,eye,sight_z,lens,aperture,.052,'carbon',16)
    ring(0,eye,sight_z-.025,lens+.002,lens-.004,.009,'cold',16)
    ring(0,eye,sight_z-.031,aperture+.003,aperture,.004,'aqua',16)
    for d in (-1,1):
        box(d*(lens+.001),eye-.011,sight_z-.001,.013,.038,.045,coat,.004)
        box(d*(lens+.001),eye-.007,sight_z-.026,.006,.014,.007,stripe,.002)
    if i==4:
        ring(0,eye,.116,.046,.038,.207,'alloy',16)
        for j in range(3):ring(0,eye,.087+j*.061,.052,.044,.017,coat,16)
    # Distinct profile, foregrip length and energy jacket for each loadout family.
    tube((0,.007,.08),(0,.007,span),breadth*.64,'carbon',10)
    if i==2:
        box(0,.011,.157,.074,.071,.11,coat,.014)
        box(0,.052,.145,.053,.015,.111,'ember',.006)
        for d in (-1,1):
            box(.036*d,.011,.15,.011,.045,.049,'alloy',.004)
    else:
        glove(.164 if i==1 else .193,coat,False)
        body_end=span*(.89 if heavy else .76)
        tube((0,.002,.079),(0,.002,body_end),breadth,'alloy',10,breadth*.78)
        for d in (-1,1):
            box(d*breadth*.73,.008,(body_end+.106)/2,.025,.072,body_end-.106,coat,.009)
            box(d*breadth*.77,.051,(body_end+.145)/2,.023,.012,body_end-.145,'night',.005)
        for j in range(5 if heavy else 4):
            z=.148+.035*j
            if z<body_end:box(0,.054,z,breadth*1.15,.022,.017,'night' if j%2 else 'cold',.005)
        if i==3:
            for d in (-1,1):
                tube((d*.03,.002,.24),(d*.03,.002,span+.01),.03,'alloy',10)
                tube((d*.03,.002,span-.08),(d*.03,.002,span+.015),.031,coat,10)
        if i==5:
            for z in (.187,.294,.391):
                disk(0,.003,z,.078,.047,coat,12)
                disk(0,.003,z+.031,.079,.012,stripe,12)
        if i==6:
            for j in range(5):
                a=tau*j/5
                disk(.045*cos(a),.045*sin(a),.38,.024,.26,'cold',8)
            for z in (.34,.43,.493):disk(0,.008,z,.077,.019,coat,12)
        disk(0,.007,span-.044,breadth*.69,.048,'cold',12)
        disk(0,.007,span-.011,breadth*.78,.021,stripe,12)
        disk(0,.007,span+.012,breadth*.72,.026,'night',12)
    finish()

# Perimeter outside the active lanes. No collision volume or simulated entities.
# Keep a gap around the center structure, which has its own editable JSON material.
pal.update({'haze':'89c3d1','water':'378eaf','depth':'1f668f','peak':'356084','shore':'344666',
            'high':'194c79','bright':'bcded9','foam':'e2eed9','comet':'ffda72','nightfall':'325475',
            'dust':'467288','stripe':'72b1bc','ink':'243449','coal':'172940','apron':'455d6a'})
begin('range')
# A continuous cylindrical horizon avoids the bright seams of a square sky box.
for a,c,k in ((-80,49,'haze'),(49,94,'sky'),(94,161,'water'),(161,248,'depth'),(248,520,'high')):
    b=len(verts)
    ring(0,0,0,424,423,c-a,k,72)
    transform(b,(pi/2,0,0),(0,(a+c)*.5,0))
for j in range(4):
    b=len(verts)
    if j==0:
        disk(-163,157,316,36,.35,'comet',48)
        disk(-163,157,315,31,.45,'chalk',48)
        ring(-163,157,314,43,42,.5,'bright',48)
    # Thin torn cirrus bands step down at the ends.
    for x,y,w,h in ((-164,131,76,3),(-104,117,45,1.5),(172,116,36,2),(64,138,35,2),(127,82,77,4),(-39,65,24,1)):
        panel([(x-w,y),(x+.85*w,y),(x+w,y+h),(x-w*.77,y+h)],291,.5,'bright')
        panel([(x-w*.55,y-4),(x+w*.15,y-4),(x+w*.19,y-3),(x-w*.50,y-3)],289,.5,'haze')
    for i in range(11):
        x=-265+53*i
        h=33+19*cos(i*3.38+j)+11*sin(i*2.75+j*.2)
        z=246+5*(i%2)
        panel([(x-71,-29),(x-22,h*.78),(x,h),(x+21,h*.58),(x+67,-29)],z,1,'dust')
        panel([(x-22,h*.78),(x,h),(x+12,h*.76),(x-4,h*.87),(x-9,h*.82)],z-1,.22,'stripe')
        x=-164+i*32
        h=14+10*sin(i*2+j)+9*cos(i*.86+j)
        panel([(x-32,-25),(x-23,h*.78),(x-5,h),(x+8,h*.86),(x+39,-25)],172+i,1,'peak')
    for i in range(12):
        x=-143+i*26
        h=10+5*sin(i*1.67+j)+3*sin(i*4+j)
        box(x,h*.5-12,148,26,h+24,8,'shore')
        box(x-6,h-1.5,143,4,6,4,'nightfall')
        box(x,h-2.5,143.65,20,.7,.99,'steel')
    # Beacons live above the skyline to mark the four spawn-to-center axes.
    for u,x in enumerate((-101,-70,73,124)):
        if j%2 and u in (0,3):continue
        if j==0 and u==1:continue
        h=((33,22,30,15) if j==0 else (17,33,15,27))[u];z=132+(u%2)*5
        box(x,h*.5,z,8,h,7,'ink',1.6)
        box(x+2,h*.5,z-4,1.4,h,1.2,'ember')
        box(x,h-3,z,10,5,9,'coal',.9)
        box(x,h-.5,z,12,2,10,'ember',.6)
        box(x,h+2,z,9,3,8,'ink',.8)
        box(x,h+2,z-4,7,1,.5,'aqua')
        stalk(x,h+8,z,.38,12,'ink',6)
        stalk(x,h+15,z,.44,2,'comet',6)
    transform(b,(0,j*pi/2,0))
tile(0,515,0,852,852,'high')
# Cap rails and a direction beacon frame the existing, fully exposed west/east walls.
# The surface material remains authored independently on the original building.
for d in (-1,1):
    x=d*4.77
    for z in (-5.055,5.055):
        box(x,3.44,z,.52,7.14,.49,'ink',.09)
        box(x,1.48,z,.6,2.95,.55,'road',.09)
        box(x,4.36,z,.53,2.58,.52,'ember',.08)
        box(x,5.93,z,.56,.33,.55,'comet')
    z=d*5.08
    box(0,3.62,z,9.48,.22,.38,'ink')
    box(0,6.6,z,9.52,.49,.3,'ink')
    box(0,6.86,z,10.18,.15,.39,'ember')
    box(0,5.13,z,2.21,1.31,.32,'coal',.31)
    box(0,5.13,z,2.4,.69,.31,'coal')
    for r in (-1,1):
        box(r*3.1,6.62,z,.68,.12,.35,'aqua')
        box(r*2.27,6.62,z,.42,.12,.35,'aqua')
        box(r*1.84,6.62,z,.12,.12,.35,'aqua')
        b=len(verts)
        box(0,0,0,.79,.27,.14,'comet')
        transform(b,(0,0,.68*r),(r*.26,5.09,z+d*.2))
tile(0,7.12,0,11.02,11.02,'ink',depth=.29)
tile(0,7.32,0,10.73,10.73,'road',depth=.16)
for x,h in ((2.52,3.84),(2.01,2.04)):
    stalk(x,7.31+h/2,-2.18,.09,h,'ink',8)
    stalk(x,7.31+h*.27,-2.18,.17,h*.6,'cold',8)
    stalk(x,7.31+h*.56,-2.18,.26,.36,'ember',8)
    stalk(x,7.31+h,-2.18,.11,.19,'comet',8)
panel([(2.6,9.79),(3.67,9.72),(4.93,9.89),(4.56,10.34),(4.91,10.75),(3.67,10.66),(2.6,10.84)],-2.18,.09,'ember')
panel([(2.6,9.98),(2.87,9.97),(2.87,10.69),(2.6,10.74)],-2.26,.04,'chalk')

# Ground paint sits above both terrain layers but below the feet and spawn pads.
# A broken radius frames the pad without obscuring the actual blade of the ramp.
for j in range(4):
    b=len(verts)
    tile(0,-.46,-15.7,10.5,16.4,'apron',cut=1.4)
    for d in (-1,1):
        tile(d*4.63,-.42,-16.3,.1,12.6,'stripe')
        tile(d*2.55,-.42,-12.96,.11,8.25,'paint')
        if j%2==0:  # Only north and south lanes have a pair of kit cover props.
            tile(d*4,-.253,-16,3.21,1.48,'ink',depth=.485,cut=.26)
            tile(d*4,-.021,-16,3.1,1.39,'paver',depth=.04,cut=.27)
        for i in range(4):
            tile(d*3.3,-.4,-11.2-i*1.1,.67,.16,'stripe',rot=.32*d)
        for i in range(5):
            tile(d*1.38,-.39,-17.88-i*.29,.46,.143,'amber' if i<2 else 'paint',rot=.15*d)
    for z in (-11.7,-14.2,-16.7):
        for d in (-1,1):
            tile(d*.36,-.42,z,.83,.134,'stripe' if z!=-16.7 else 'paint',rot=.42*d,cut=.014)
    for d in (-1,1):
        tile(d*1.66,-.42,-15.65,.91,.08,'stripe')
        tile(d*1.66,-.42,-15.89,.91,.08,'stripe')
    pad(0,-.43,-20,2.88,2.81,'paint')
    pad(0,-.412,-20,2.74,2.56,'ember' if j%2==0 else 'blue')
    # The two side pads are offset to clear the existing field barricades.
    transform(b,(0,j*pi/2,0),(0,0,1.6 if j%2 else 0))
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
        sun=dot(n,Vector((-.35,-.45,.80)).normalized())
        fill=dot(n,geo.outputs['Incoming'])
        diffuse=vec('SCALE',(1,.97,.90),None,None,sun)
        facing=vec('SCALE',(.35,.3325,.308),None,None,fill)
        light=vec('ADD',vec('ADD',diffuse,facing),(.312+em,.30+em,.276+em))
        color=vec('MULTIPLY',light,rgb)
    else:color=(*rgb,1)
    node('ShaderNodeOutputMaterial',node('ShaderNodeEmission',color))
    return m


glow=collections.defaultdict(lambda:.13,{'range':.19})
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
presentation=collection('03 Volt | stage placement')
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


def clear():
    for ob in list(presentation.objects):bpy.data.objects.remove(ob,do_unlink=True)
def draw(key,aim=0,reload=0,kick=0):
    ob=place(key,0,0,0)
    # Same camera-local Euler order as DirectXMath row-vector Rz * Rx * Ry.
    yaw=-.19*(1-aim)-.14*reload
    pitch=-.045*(1-aim)-.052*kick+.115*reload
    roll=-.065*(1-aim)+.82*reload
    x=.19*(1-aim)-.032*reload;y=-.198+.086*aim+.011*kick-.019*reload;z=.435-.048*aim-.043*kick
    local=Matrix.Translation((x,y,z))@Matrix.Rotation(yaw,4,'Y')@Matrix.Rotation(pitch,4,'X')@Matrix.Rotation(roll,4,'Z')
    swap=Matrix(((1,0,0,0),(0,0,1,0),(0,1,0,0),(0,0,0,1)))
    f=math.tan(math.radians(45))/math.tan(math.radians(29))
    ob.matrix_world=swap@Matrix.Translation((0,2,-20))@Matrix.Diagonal((f,f,1,1))@local@swap

def rack():
    cam((-.54,.92,-2.49),(0,-.018,.079),37)
    for ix,key in enumerate(collection_keys):
        place(key,(ix-3)*.43,0,0,yaw=8)
S.render.resolution_x=1264;S.render.resolution_y=681
C.data.clip_start=.025
if not args.draft:
    source.hide_viewport=True;installed.hide_viewport=True
    rack()
    bpy.context.view_layer.update()
    bpy.ops.wm.save_as_mainfile(filepath=str(root/'Volt.blend'),compress=True)
    clear()
# Only the optional compositions below consult the repo's existing kit.
# Preserve original geometry and samples in the .blend without any imported context.
backdrop=collection('04 Preview only | representative spawn placements')
if args.kit:
    context=[]
    for name,x,z,r in (('cover_barrier',-4,-16,0),('cover_barrier',4,-16,0),
           ('spawn_pad',0,-20,0),('radar_terminal',6,-12,pi),('ammo_crate',-5.5,-12.5,.25),('ammo_crate',-4.74,-12.48,-.15),
           ('target_dummy',-4.75,-3.52,pi),('target_dummy',5.2,1.5,pi),('cover_barrier',-7,-7,.35),('cover_barrier',7,-2,-.35),
           ('weapon_rack',-8.5,-10,.5),('fps_tactical_command_bunker',-12.5,4.8,2.7),
           ('fps_armory_supply_gantry',12,-4,3.64),('fps_range_target_carousel',-12,-5.5,.7)):
        context.append(('FPS/Kit/'+name,(x,0,z),math.degrees(r),(1,1,1),(1,1,1),0))
    context.append(('building_small',(0,0,0),0,(1.2,1,1.2),(.67,.64,.61),0))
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
        if not o.data.materials:o.data.materials.append(unlit(key,tuple(tint[:3]),True,em))
        for col in list(o.users_collection):col.objects.unlink(o)
        backdrop.objects.link(o);o.location=(pos[0],pos[2],pos[1]);o.scale=(ss[0],ss[2],ss[1])
        o.rotation_euler=(0,0,-math.radians(yaw))

    bpy.ops.mesh.primitive_plane_add(size=100,location=(0,0,-.5))
    ground=bpy.context.object;ground.data.materials.append(unlit('Ground',(.545,.381,.231)))
    for col in list(ground.users_collection):col.objects.unlink(ground)
    backdrop.objects.link(ground)
for shot in args.shots:
    clear()
    S.render.resolution_percentage=80 if args.draft else 100
    backdrop.hide_render=shot=='rack'
    if shot=='rack':
        rack()
    else:
        cam((0,2,-20),(0,2,0),90)
        place('range',0,0,0)
        draw(shot if shot in collection_keys else 'kite',float(shot=='aim'),float(shot=='reload'),float(shot=='kick'))
    print('CPU preview',shot,flush=True)
    S.render.filepath=str(root/(('check-' if args.draft else '')+shot+'.png'))
    bpy.ops.render.render(write_still=True)
