"""Skyrail Express | original SparkEngine animation kit, authored in world metres.

Run under Blender 5.2.1 LTS in background mode with two CPU threads. Spark coordinates
are X right, Y up, Z forward. A scene pass emits solid Wavefront groups and pivots.
No third-party geometry, image assets or fonts. See Assets/README.md for the export steps.
"""
import bpy, bmesh
import argparse, collections, hashlib, json, math, random, sys
from math import sin, cos, pi, tau
from mathutils import Vector, Matrix
from pathlib import Path

args=argparse.ArgumentParser()
args.add_argument('--out',type=Path,required=True)
args.add_argument('--study',type=Path,help='Optional director camera table')
args.add_argument('--frames',type=int,nargs='*')
args.add_argument('--previews',type=Path)
args.add_argument('--blend',type=Path,help='Optional self-contained artist scene')
args.add_argument('--size',type=int,default=1024)
args=args.parse_args(sys.argv[sys.argv.index('--')+1:])
root=args.out.resolve()
kit=root/'Assets/Models/Skyrail'
kit.mkdir(exist_ok=True,parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
S=bpy.context.scene
S.unit_settings.system='METRIC'
S.render.engine='CYCLES'
S.cycles.device='CPU'
S.render.threads_mode='FIXED'
S.render.threads=2
S.render.image_settings.file_format='PNG'
S.render.film_transparent=False
S.render.image_settings.color_mode='RGB'
S.render.image_settings.color_depth='8'
S.world=bpy.data.worlds.new('Ion blue')
S.world.color=(.08,.23,.34)
S.view_settings.view_transform='Raw'
S.view_settings.look='None'
S.cycles.samples=3
S.cycles.use_denoising=False
S.cycles.max_bounces=0
S.render.use_persistent_data=False
# Diffuse coefficients for the engine's Basic path. No reliance on alpha sorting.
pal={
    'ink':'111631','iron':'273049','graphite':'33374e','steel':'485477','mist':'96c3cf','sun':'fffab2',
    'ivory':'ffdfad','chalk':'fff3d5','ceramic':'e7c197','gold':'ffa627','saffron':'ffbd31',
    'brass':'c56524','ember':'ef3d1f','paprika':'c32621','cherry':'88182d','coal':'391c30',
    'copper':'a25338','blue':'1b5471','jade':'176375','turquoise':'00b5bf','glass':'028baf',
    'glint':'92fff8','tide':'007485','cyan':'13f7ec','aqua':'00bde0','white':'fffdf0',
    'asphalt':'242740','charcoal':'10152c','tar':'415778','paving':'535173',
    'vermilion':'d03d2e','claret':'77273f','lagoon':'14566a',
    'violet':'58447a','plum':'634665','smoke':'746278','haze':'a994a6','silt':'8e7991',
    'sky':'5297ba','cloud':'dce8ff','pearl':'edc7d7','shadow':'aa90bf','fog':'9fafe2',
    'lawn':'259081','signal':'fb1552','mint':'43ffd6','mistblue':'6893ac','sea':'446382',
}
def rgb(k):
    a=pal[k];return tuple(int(a[i:i+2],16)/255.0 for i in (0,2,4))
def collection(name):
    col=bpy.data.collections.new(name);S.collection.children.link(col);return col
source=collection('01 Skyrail | editable metre-scale pieces')
installed=collection('02 Skyrail | OBJ readback')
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
        axis=max(range(3),key=lambda i:abs(normal[i]))
        corners=[]
        for i in f.vertices:
            shading=mesh.vertices[i].normal if tag=='clouds' else normal
            ni=index(ns,Vector([v*s for v,s in zip(shading,scale)]).normalized())
            uv_idx=index(uv,[(points[i][k]-lo[k])/(hi[k]-lo[k]) for k in range(3) if k!=axis])
            corners.append(f'{i+1}/{uv_idx}/{ni}')
        groups[keys[f.material_index]].append('f '+' '.join(corners))
    lines=['# Skyrail Express | original SparkEngine Cinematic art','mtllib '+tag+'.mtl','o '+tag]
    lines+=['v '+fmt([a/b for a,b in zip(p,scale)]) for p in points]
    lines+=['vt '+fmt(p) for p in uv]; lines+=['vn '+fmt(p) for p in ns]
    mtl=['# Skyrail Express | solid faceted diffuse palette']
    for k,tri in sorted(groups.items()):
        lines+=['usemtl Sr_'+k]+tri
        mtl+=['','newmtl Sr_'+k,'Kd '+fmt(rgb(k)),'Ks 0.15 0.15 0.15','Ns 28','d 1','illum 2']
    for ext,content in [('obj',lines),('mtl',mtl)]:
        (kit/(tag+'.'+ext)).write_bytes(('\n'.join(content)+'\n').encode('ascii'))
    assets[tag]=dict(scale=list(scale),count=len(points),triangles=len(mesh.polygons),materials=keys,
                     lo=lo,hi=hi,uv=len(uv),normals=len(ns))
    # Keep an editable copy in Blender's Z-up modelling frame.
    ob.data.transform(Matrix(((1,0,0,0),(0,0,1,0),(0,1,0,0),(0,0,0,1))))
    ob.data.flip_normals();ob.data.update()
    print('Export',tag,len(points),len(mesh.polygons),len(keys),flush=True)


def wing(vertices,thickness,k):
    # 3D wing section with planform in XZ and an individual height at each corner.
    n=len(vertices)
    p=[(x,y+t,z) for t in (-thickness/2,thickness/2) for x,y,z in vertices]
    f=[tuple(range(n)),tuple(reversed(range(n,n*2)))]
    f.extend((j,(j+1)%n,(j+1)%n+n,j+n) for j in range(n))
    chunk(p,f,k)

def fin(x,path,w,k):
    n=len(path)
    p=[(x+d,y,z) for d in (-w/2,w/2) for z,y in path]
    f=[tuple(range(n)),tuple(reversed(range(n,n*2)))]
    f.extend((j,(j+1)%n,(j+1)%n+n,j+n) for j in range(n))
    chunk(p,f,k)

def hull(x,profile,keys,n=16):
    # Profile rows are (fore/aft, height, half beam, half depth).
    p=[(x+w*math.cos((j+.5)*tau/n),y+h*math.sin((j+.5)*tau/n),z)
       for z,y,w,h in profile for j in range(n)]
    f=[tuple(reversed(range(n))),tuple(range(len(p)-n,len(p)))]
    mats=[keys[0],keys[-1]]
    for i,k in enumerate(keys):
        for j in range(n):
            a=i*n+j
            b=i*n+((j+1)%n)
            f.append((a,b,b+n,a+n))
            mats.append(k[j] if isinstance(k,list) else k)
    chunk(p,f,mats)

def band(x,y,z,r,w,mat,ro=None,n=16):
    tube((x,y,z-w/2),(x,y,z+w/2),r,mat,n,ro)

def medal(x,y,z,r):
    for i,(fraction,mat) in enumerate(((1,'ink'),(.94,'gold'),(.77,'blue'),(.51,'turquoise'))):
        disk(x,y,z-.024*i,r*fraction,.034,mat,18)
    star(x,y,z-.093,r*.60,'sun')

def diamond(x,y,z,w,h,depth,k):
    panel([(x,y+h),(x+w,y),(x,y-h),(x-w,y)],z,depth,k)


# Kestrel. Waterline at the two nacelle centres.
begin('kestrel')
hull(0,[(-2.55,.21,.081,.099),(-2.25,.19,.15,.17),(-1.29,.08,.32,.27),
        (-.39,0,.549,.47),(.46,0,.58,.516),(1.33,.04,.502,.46),
        (1.86,.055,.392,.351),(2.16,.06,.302,.269),(2.36,.06,.16,.158),(2.44,.06,.046,.049)],
     ['brass','ember','paprika','ember','ember','gold','saffron','paprika','gold'])
fin(0,[(-1.80,-.018),(-.87,-.41),(.22,-.591),(1.55,-.30),(1.92,-.125),
       (1.87,.05),(-1.83,.071)],.21,'cherry')
band(0,.06,2.45,.074,.098,'gold',.026)
band(0,.192,-2.48,.134,.086,'gold')
disk(0,.19,-2.534,.102,.037,'ink',12)
disk(0,.19,-2.555,.058,.024,'cyan',12)
hull(0,[(-1.26,.302,.142,.068),(-.84,.436,.302,.216),(-.47,.50,.422,.36),
        (.13,.51,.462,.445),(.55,.464,.424,.386),(.96,.419,.343,.23),(1.26,.355,.137,.066)],
     ['iron','blue','jade','glass','blue','iron'],12)
for z,y,w,h in [(-.845,.435,.306,.222),(-.455,.501,.425,.373),(.525,.467,.441,.403),(.949,.417,.361,.239)]:
    hull(0,[(z-.026,y,w,h),(z+.026,y,w,h)],['gold'],12)
for s in (-1,1):
    tube((s*.17,.867,-.30),(s*.224,.889,.148),.023,'glint',6,.015)
    tube((s*.22,.824,.56),(s*.17,.69,.836),.022,'aqua',5,.01)
    tube((s*.299,.31,-.88),(s*.468,.333,.25),.048,'gold',8)
    tube((s*.47,.326,.23),(s*.334,.309,1.152),.047,'saffron',8,.027)
    tube((s*.38,.071,-1.049),(s*.588,.066,.457),.036,'saffron',6)
    tube((s*.582,.066,.457),(s*.303,.118,2.08),.036,'gold',6,.024)
    for i in range(4):
        z=1.205+i*.139
        x=s*(.532-i*.024)
        fin(x,[(z,.172),(z+.057,.167),(z+.112,-.038),(z+.042,-.038)],.038,'cherry')
    def foil(points,d,col,offset=0):
        wing([(s*x,(x-.37)*.046+offset,z) for x,z in points],d,col)
    foil([(.31,1.024),(.78,1.064),(1.69,.628),(2.782,.138),
          (2.847,-.296),(2.607,-.602),(1.715,-.895),(.46,-1.132)],.168,'ember')
    foil([(.58,1.068),(1.69,.641),(2.799,.154),(2.789,-.041),
          (1.648,.364),(.464,.893)],.19,'saffron')
    foil([(.514,-.872),(1.708,-.709),(2.648,-.476),(2.596,-.621),
          (1.722,-.903),(.485,-1.128)],.185,'cherry')
    for x,w,a,b,col in [(1.021,.22,.747,-1.053,'chalk'),(1.275,.065,.64,-.995,'gold'),
                        (2.245,.225,.313,-.742,'ivory'),(2.492,.081,.228,-.674,'gold')]:
        foil([(x,a),(x+w,a-.089),(x+w,b+.066),(x,b)],.191,col)
    foil([(2.67,.154),(2.835,.11),(2.874,-.302),(2.713,-.482),(2.634,-.44)],.199,'ink')
    egg((s*2.76,.119,-.098),(.108,.12,.192),'brass',10,5)

    # Tapered nacelles with coolant slots, barrel bands and rear jets.
    x=1.67*s
    hull(x,[(-1.103,0,.221,.221),(-.897,0,.257,.257),(-.659,0,.331,.331),
            (-.29,0,.351,.351),(.46,0,.393,.393),(.835,0,.409,.409)],
         ['ink','steel','brass','saffron','ember'])
    for z,r,d,mat in [(-1.067,.25,.077,'gold'),(-.848,.294,.043,'copper'),
                       (-.667,.358,.062,'iron'),(-.373,.375,.049,'brass'),
                       (.397,.412,.071,'ivory'),(.642,.43,.044,'gold'),(.839,.436,.111,'brass')]:
        disk(x,0,z,r,d,mat)
    for j in range(8):
        a=tau*(j+.5)/8
        vx,vy=cos(a),sin(a)
        tube((x+.336*vx,.336*vy,-.625),(x+.366*vx,.366*vy,-.395),.029,'ink',6)
        tube((x+.428*vx,.428*vy,.726),(x+.438*vx,.438*vy,.845),.018,'chalk',5)
    disk(x,0,.918,.404,.061,'ink')
    disk(x,0,.955,.271,.021,'blue')
    ring(x,0,.973,.291,.265,.02,'cyan')
    band(x,0,.993,.198,.128,'brass',.136)
    disk(x,0,-1.106,.192,.037,'turquoise')
    disk(x,0,-1.129,.133,.019,'white')
    wing([(s*.015,.22,-1.541),(s*.97,.286,-1.90),(s*1.148,.341,-2.169),
          (s*.964,.34,-2.345),(s*.033,.235,-2.256)],.1,'paprika')
    wing([(s*.61,.32,-1.754),(s*.84,.355,-1.849),(s*.794,.394,-2.32),(s*.583,.37,-2.31)],.026,'gold')
    fin(s*.887,[(-1.54,.26),(-2.013,1.096),(-2.377,1.156),(-2.413,.872),(-2.26,.04),(-1.924,.072)],
        .114,'ember')
    for f in (-1,1):
        fin(s*.887+f*.059,[(-1.776,.68),(-2.377,.763),(-2.399,.921),(-1.891,.884)],.018,'ivory')
        fin(s*.887+f*.061,[(-2.018,1.032),(-2.389,1.084),(-2.377,1.189),(-2.076,1.17)],.022,'gold')
    tube((s*.887,.31,-1.555),(s*.887,1.137,-2.039),.035,'gold',7)
for i in range(4):
    box(0,.339+i*.057,-1.815+i*.171,.255,.057,.077,'ink',.016)
for y,r,col in [(.394,.112,'brass'),(.458,.095,'gold'),(.524,.057,'cyan')]:
    stalk(0,y,-1.883,r,.073,col,9)
tube((0,.49,-1.87),(0,.98,-2.145),.017,'gold',7)
egg((0,.98,-2.145),(.038,.038,.038),'signal',8,4)

# Fixed landing legs ride on the body. Wheels have individual X-axis pivots.
for s in (-1,1):
    fork=s*1.066
    tube((s*.432,-.201,.39),(fork,-.74,.36),.068,'iron',9,.048)
    tube((s*.459,-.239,.39),(s*.883,-.602,.373),.071,'gold',9,.058)
    tube((s*.49,-.106,-.603),(fork,-.719,.357),.043,'brass',7)
    tube((s*1.667,-.215,.174),(s*1.304,-.744,.36),.048,'iron',8)
    tube((s*1.593,-.348,.212),(s*1.414,-.585,.303),.067,'saffron',8,.058)
    tube((fork,-.75,.36),(s*1.324,-.75,.36),.052,'gold',10)
    tube((s*.077,-.046,-1.742),(s*.105,-.819,-1.98),.032,'iron',8)
    tube((s*.109,.016,-2.263),(s*.105,-.819,-1.98),.031,'brass',8)
    tube((s*.093,-.175,-1.782),(s*.101,-.48,-1.863),.047,'saffron',8)
tube((-.111,-.82,-1.98),(.111,-.82,-1.98),.048,'gold',9)
finish()

begin('rotor')
for j in range(3):
    a=j*tau/3
    def sweep(path,z,h,k):
        panel([(cos(a)*x-sin(a)*y,sin(a)*x+cos(a)*y) for x,y in path],z,h,k)
    sweep([(-.036,.077),(-.147,.471),(-.174,.794),(-.121,.906),(-.029,.918),
           (.071,.692),(.116,.389),(.051,.106)],0,.046,'ink')
    sweep([(-.133,.438),(-.167,.739),(-.124,.751),(-.077,.476),(-.029,.179)],0,.052,'steel')
    sweep([(-.171,.777),(-.125,.909),(-.028,.921),(.029,.778)],0,.056,'saffron')
    sweep([(-.175,.671),(.076,.677),(.053,.744),(-.175,.738)],0,.058,'chalk')
disk(0,0,0,.181,.142,'gold',14)
band(0,0,.108,.145,.128,'ember',.079,14)
disk(0,0,.173,.088,.025,'gold',12)
finish()

begin('exhaust')
band(0,0,-.32,.119,.721,'cyan',.165,10)
band(0,0,-.94,.017,1.074,'aqua',.138,10)
for i in range(4):
    a=i*pi*.5
    c,s=.136*cos(a),.136*sin(a)
    tube((c,s,-.063),(c*.806,s*.806,-.875),.037,'white',6,.009)
    tube((c*.67,s*.67,-.772),(c*.32,s*.32,-2.25+i*.126),.019,'cyan',5,.002)
finish()
for name,k in [('port','signal'),('starboard','mint')]:
    begin(name)
    egg((0,0,0),(.101,.109,.169),k,10,6)
    egg((0,.057,.069),(.068,.061,.09),'white',8,4)
    finish()


# Cut masonry on an octagonal opening. The return edge clears the flight envelope.
def arch(shutter):
    begin('lock' if shutter else 'arch')
    bright='signal' if shutter else 'cyan'
    enamel='paprika' if shutter else 'jade'
    def collar(radius,d,k):
        pts=[(-.75,-1),(.75,-1),(1,-.75),(1,.75),(.75,1),(-.75,1),(-1,.75),(-1,-.75)]
        for i in range(8):
            a,b=pts[i],pts[(i+1)%8]
            panel([(x*r,y*r) for (x,y),r in [(a,radius),(b,radius),(b,radius+.24),(a,radius+.24)]],
                  0,d,k)
    collar(6.56,1.4,'iron')
    collar(6.78,1.48,'gold')
    collar(6.99,1.54,'copper')
    collar(7.21,1.45,'ivory')
    collar(7.43,1.64,'blue')
    collar(7.65,1.61,'gold')
    collar(7.88,1.55,'iron')
    for s in (-1,1):
        x=8.56*s
        box(x,-6.12,0,2.77,30.92,1.91,'ceramic',.29)
        box(x,2.52,0,2.27,18.,2.26,'ivory',.38)
        box(x,2.63,0,1.67,17.26,2.32,'blue',.49)
        box(x,2.46,0,.85,15.52,2.38,enamel,.4)
        for a in (-1,1):
            box(x+a*.611,2.31,0,.078,15.84,2.4,'gold')
        for j in range(3):
            diamond(x,j*1.36-1.3,0,.38,.62,2.45,bright)
        for y in (-14.,-6.,6.,10.87):
            box(x,y,0,3.25,.63,2.67,'iron',.11)
            box(x,y+.14,0,3.39,.15,2.73,'gold')
        for j in range(3):
            box(x,11.41+j*.59,0,2.67-j*.46,.58,2.44-j*.395,['jade','gold',enamel][j],.12)
        stalk(x,14.5,0,.24,3.83,'brass',8,.058)
        stalk(x,15.53,0,.373,1.25,bright,6,.01)
        # Copper stiffeners bolted onto both faces of the jamb.
        for zz in (-1.19,1.19):
            tube((s*4.22,7.8,zz),(x,10.62,zz),.136,'gold',8)
            for y in (-6.,6.):disk(x,y,zz,.47,.56,'gold',10)
            for j in range(3):
                y=3.77-j*3.63
                box(6.857*s,y,zz*.69,.19,2.51,.15,bright)
        for i in range(3):
            box(s*(2.15+i*.99),7.34,0,.71,.85,1.77,enamel,.13)
            diamond(s*(2.15+i*.99),7.34,0,.24,.30,1.82,'gold')
    for z in (-.94,.94):
        disk(0,7.4,z,1.36,.44,'iron',24)
        ring(0,7.4,z,1.24,1.035,.59,'gold',24)
        disk(0,7.4,z,1.041,.53,enamel,24)
        star(0,7.4,z*1.32,.813,'sun',6)
        disk(0,7.4,z*1.39,.22,.12,bright,12)
    # Lower crossgirder suspended over the tracks.
    box(0,-7.81,0,17.76,.92,2.01,'blue',.14)
    for j in range(11):box((j-5)*1.35,-7.8,0,.85,.29,2.19,bright,.085)
    finish()

arch(False)
arch(True)
for name,s in [('west',-1),('east',1)]:
    begin(name)
    box(3.45*s,0,0,6.9,12.8,.39,'iron',.2)
    box(3.7*s,0,0,6.25,12.24,.423,'blue',.33)
    for j in range(5):
        x=(1+j*1.2)*s
        box(x,0,0,1.02,11.94,.462,'jade',.29)
        box(x,0,0,.097,11.4,.51,'steel')
    for t in (-1,1):
        box(s*3.49,t*5.91,0,6.55,.352,.55,'brass')
        tube((.28*s,t*.45,0),(s*5.72,t*5.78,0),.322,'iron',8)
        tube((s*1.032,t*.93,0),(s*5.826,t*5.541,0),.17,'gold',8)
    box(s*.227,0,0,.44,12.71,.61,'cherry')
    box(s*.089,0,0,.159,12.62,.657,'signal')
    for j in range(-5,6):
        y=j*1.064
        panel([(s*.254,y-.386),(s*.83,y-.081),(s*.83,y+.313),(s*.254,y+.054)],0,.659,'saffron')
    box(3.62*s,0,0,3.996,2.376,.554,'ink',.35)
    for i in range(3):
        panel([(s*(x+2.72+i*.989),y) for x,y in ((.461,-.772),(-.14,-.772),(-.74,0),(-.14,.772),
              (.461,.772),(-.123,0))],0,.636,'signal' if i==0 else 'saffron')
    finish()

begin('tower')
for y,h,r1,r2,k in [(-9,18,1.63,1.45,'blue'),(.29,.74,2.74,2.36,'gold'),(.776,.32,2.41,2.41,'jade'),
                     (1.03,.24,2.4,2.2,'ivory'),(1.42,.58,2.15,1.41,'steel'),
                     (2.32,1.41,1.39,1.15,'jade'),(3.1,.51,1.16,.82,'gold'),
                     (3.88,1.081,.814,.817,'glint'),(4.606,.43,1.29,1.125,'iron'),(4.9,.2,1.14,.96,'gold')]:
    stalk(0,y,0,r1,h,k,16,r2)
for j in range(8):
    a=tau*j/8
    dx,dz=sin(a),cos(a)
    tube((2.14*dx,.811,2.14*dz),(.956*dx,4.586,.956*dz),.174,'gold',8,.107)
    tube((1.35*dx,1.232,1.35*dz),(1.21*dx,3.19,1.21*dz),.142,'aqua',6)
finish()

begin('fire')
stalk(0,.87,0,.343,5.74,'cyan',10,.184)
stalk(0,5.179,0,.183,4.62,'glint',10,.012)
for j in range(7):
    a=tau*j/7
    tube((sin(a)*.778,-1.984,cos(a)*.778),(sin(a)*.32,3.52+2*sin(a),cos(a)*.32),
         .049,'gold' if j%2 else 'white',5,.01)
# A radial crown catches the courier's wake when the spire ignites.
for i in range(8):
    a=i*tau/8
    dx,dz=cos(a),sin(a)
    h=2.95+(i%2)*.428
    tube((.136*dx,h-.94,.136*dz),(.881*dx,h+.41,.881*dz),.093,'turquoise',6,.046)
    tube((.881*dx,h+.41,.881*dz),(.116*dx,h+1.054,.116*dz),.048,'gold',6,.02)
    tube((.881*dx,h+.41,.881*dz),(1.04*dx,h+1.216,1.04*dz),.051,'sun',5,.008)
    egg((.881*dx,h+.41,.881*dz),(.098,.169,.098),'glint',6,4)
for i in range(5):
    stalk(0,-.98+i*.431,0,.712-i*.083,.088,'sun',14)
finish()



# The courier service follows a brass viaduct over the cloud floor.
begin('span')
box(0,-.65,0,6.6,.90,19.992,'blue',.23)
box(0,-.22,0,6.9,.22,19.995,'steel',.06)
box(0,-.09,0,1.53,.12,19.996,'iron')
for i in range(10):
    z=i*2-9
    box(0,.04,z,6.42,.16,.27,'copper')
    box(0,.136,z,.91,.091,.153,'saffron')
for s in (-1,1):
    for lane in (1.12,2.65):
        box(s*lane,.163,0,.194,.142,19.998,'gold',.041)
    box(s*3.32,.21,0,.4,.68,19.998,'jade',.1)
    box(s*3.32,.572,0,.23,.079,19.998,'gold')
    box(s*3.287,-.79,0,.105,.19,19.996,'saffron')
    for j in (-1,1):
        x=3.344*s
        z=j*5
        box(x,.43,z,.713,.914,.721,'blue',.08)
        stalk(x,.969,z,.329,.241,'gold',8)
        stalk(x,1.146,z,.225,.292,'glint',8,.075)
        tube((x,-1.096,9.82*j),(x,-8.247,1.24*j),.316,'jade',8)
        tube((x,-1.041,9.156*j),(x,-4.96,1.23*j),.159,'brass',6)
        for i in range(3):
            u=(i+1)*2.47
            box(x,-1-.326*u,(10-u)*j,.247,.73*u,.21,'blue')
    box(s*3.31,-17.68,0,2.76,33.35,3.38,'steel',.63)
    box(s*3.31,-15.54,0,1.26,28.61,3.75,'blue',.571)
    for y in (-1.57,-4.38,-8.27,-15.75):
        box(3.31*s,y,0,3.193,.532,4.31,'ceramic',.13)
        box(3.31*s,y+.23,0,3.377,.162,4.43,'brass')
box(0,-2.226,0,5.82,2.26,3.019,'jade')
box(0,-3.283,0,5.17,.308,3.281,'gold')
finish()

# Mounded banks, alternately mirrored in the scene by a 180 degree heading.
begin('clouds')
gen=random.Random(40)
for j in range(26):
    a=j*tau/26
    x=32*sin(a)*gen.uniform(.64,1.1)
    z=23*cos(a)
    r=gen.uniform(9,17)
    h=gen.uniform(4,10)
    y=gen.uniform(-2.9,2.4)
    egg((x,y,z),(r,h,r*.82),gen.choice(['pearl','cloud','fog','cloud']),14,7)
    if not j%3:egg((x,y-6,z),(r*1.17,h*.87,r*.93),'shadow',10,6)
egg((0,.5,0),(29,7.6,23),'pearl',16,8)
for i in range(8):
    egg((gen.uniform(-29,29),gen.uniform(4,7.2),gen.uniform(-16,16)),
        (gen.uniform(9,16),gen.uniform(4.1,7.41),gen.uniform(7,12)),'cloud',13,7)
finish()

begin('aerie')
# Cantilevered clock city with a hanging mineral keel.
for y,r,h,mat,top in [(-12,1.39,18,'silt',10.7),(-2.16,11.1,2.23,'plum',13.1),
                       (-.617,13.24,.967,'ceramic',13.48),(-.013,13.65,.22,'gold',13.8),
                       (.257,13.236,.42,'lawn',13.44)]:
    stalk(0,y,0,r,h,mat,10,top)
for i in range(12):
    a=i*tau/12
    x=11.28*sin(a);z=11.28*cos(a);h=gen.uniform(3,10)
    stalk(x,-.23-h*.5,z,.56,h,'smoke',5,2.54)
    stalk(x,.664,z,2.518,.623,'ceramic',7,2.29)
    stalk(x,1.55,z,1.326,1.26,'lawn',7,.64)
for i in range(9):
    a=i*tau/8
    x,z=(7.63*cos(a),7.63*sin(a)) if i else (0,0)
    h=gen.uniform(5.06,14.53) if i else 19.272
    r=2.097 if i else 3.261
    stalk(x,h*.5,z,r,h,'fog',8,r*.867)
    for t in (.27,.69,.91):
        stalk(x,t*h,z,r*1.021,.622,'steel',8,r*.979)
        stalk(x,t*h+.374,z,r*1.015,.197,'gold',8)
    stalk(x,h,z,r,.714,'brass',8)
    stalk(x,h+r,z,r*1.17,2*r,'jade' if i%3 else 'blue',8,.16)
    stalk(x,h+2*r+.66,z,.237,1.682,'gold',7,.02)
    for j in range(6):
        dx,dz=sin(j*tau/6)*r,cos(j*tau/6)*r
        tube((x+dx*.979,h*.311,z+dz*.979),(x+dx*.943,h*.641,z+dz*.943),.178,'jade',6)
        tube((x+dx*.943,h*.749,z+dz*.943),(x+dx*.937,h*.861,z+dz*.937),.126,'gold',6)
for i in range(4):
    x=gen.choice([-1,1])*(17+i*3)
    z=gen.uniform(-6,6)
    y=gen.uniform(-5,3)
    stalk(x,y-2.49,z,.426,5.07,'haze',6,2.91)
    stalk(x,y,z,2.77,.97,'lawn',6,2.673)
    stalk(x,y+2.77,z,1.009,4.778,'silt',5,.161)
finish()

begin('liner')
# Postal dirigible, ribbed envelope, underslung gondola and four tail foils.
hull(0,[(-11,0,.213,.185),(-9,0,1.377,1.294),(-5,0,3.218,2.955),
        (2,0,3.70,3.61),(6,0,3.087,2.993),(9,0,1.981,1.786),(10,0,.429,.555)],
     ['copper','jade',['ivory','ivory','ceramic','chalk']*4,'ivory','jade','gold'])
for z,r,h in [(-8.92,1.47,1.45),(-5.08,3.29,3.01),(2.06,3.729,3.69),
              (6,3.156,3.087),(8.96,2.111,1.916)]:
    hull(0,[(z-.118,0,r,h),(z+.118,0,r,h)],['gold'])
for s in (-1,1):
    fin(0,[(-10,.31*s),(-11.5,3.85*s),(-10.28,4*s),(-6.19,.32*s)],.378,'paprika')
    wing([(.371*s,0,-7.16),(4.41*s,0,-9.04),(4.36*s,0,-10.15),(.377*s,0,-9.97)],.26,'gold')
    for i in range(3):tube((1.95*s,-1.726,i*3-3),(.716*s,-4.953,i*2-2),.067,'gold',6)
    for i in range(7):
        z=(i-3)*.784
        box(s*.997,-4.87,z,.105,.401,.481,'blue',.032)
    tube((s*2.893,-1.14,-5.156),(s*3.481,-1.188,1.986),.129,'gold',6)
    tube((s*3.481,-1.188,1.986),(s*2.886,-1.019,6.0),.135,'gold',6)
    tube((s*3.389,1.411,2.062),(s*3.066,1.113,-5.055),.089,'paprika',5)
    fin(3.496*s,[(-.1,-.077),(1.06,1.047),(2.105,-.077),(1.025,-1.054)],.447,'jade')
    fin(3.694*s,[(.49,-.06),(1.06,.493),(1.598,-.06),(1.026,-.618)],.09,'gold')
box(0,-4.976,0,1.86,1.309,5.76,'blue',.39)
box(0,-4.886,0,1.934,.474,5.81,'saffron')
finish()


# Mail terminals at the two far horizons. Fourteen live track spans meet the
# throat of each station, hiding the ends in an arcaded concourse.
begin('terminus')
stalk(0,-16.96,19,6.744,29.216,'smoke',10,19.42)
stalk(0,-2.45,19,19.7,3.93,'silt',10,21.45)
stalk(0,-.64,19,21.3,1.31,'ceramic',10)
box(0,-.21,3.46,7.01,.39,7,'blue')
for s in (-1,1):
    x=5.4*s
    box(x,6.,7.6,3.61,13.7,5.51,'ivory',.27)
    box(x,5.31,7.6,1.32,9.012,5.58,'jade',.56)
    box(x,12.71,7.6,4.092,.94,5.92,'gold')
    stalk(x,15.927,7.6,2.681,5.68,'blue',8,.094)
    for j in range(4):
        u=(9+j*2.086)*s
        y=4.534+j*.764
        stalk(u,y,16,2.515,2*y,'cloud',8)
        stalk(u,2*y+1.357,16,2.8,2.898,'jade',8,.174)
        stalk(u,1.737*y,16,2.61,.88,'gold',8)
box(0,5.26,13.35,8.42,11.27,3.75,'blue',.556)
box(0,10.98,7.6,10.717,2.92,4.226,'jade',.287)
box(0,12.73,7.6,11.484,.573,4.326,'gold',.189)
medal(0,11.42,5.15,1.9)
ring(0,4.639,4.51,4.401,4.129,1.466,'saffron',20)
for i in range(6):
    x=(i-2.5)*3.045
    h=17.8-abs(i-2.5)*2.321
    box(x,h*.5,24,2.959,h,9.33,'ceramic',.62)
    box(x,h*.6,24,1.611,h*.64,9.44,'blue',.54)
    stalk(x,h+2.1,24,1.95,4.21,'gold',8,.04)
finish()

# Latitude/longitude inward dome. Duplicate UVs on the seam for texture wrapping.
def panorama():
    n=64
    m=18
    positions=[]
    for i in range(m+1):
        b=pi*(i/m-.5)*.99995
        for j in range(n):
            a=tau*(j/n-.5)
            positions.append((sin(a)*cos(b),sin(b),cos(a)*cos(b)))
    txt=['# Daybreak | inward dome','mtllib sky.mtl','o sky']
    txt+=['v %.7f %.7f %.7f'%(x*356,y*356,z*356) for x,y,z in positions]
    txt+=['vt %.7f %.7f'%(j/n,i/m) for i in range(m+1) for j in range(n+1)]
    txt+=['vn %.7f %.7f %.7f'%(-x,-y,-z) for x,y,z in positions]
    txt.append('usemtl Sr_Daybreak')
    def idx(i,j):
        v=i*n+j%n+1
        return f'{v}/{i*(n+1)+j+1}/{v}'
    for i in range(m):
        for j in range(n):
            a,b,c,d=idx(i,j),idx(i+1,j),idx(i+1,j+1),idx(i,j+1)
            txt+=['f '+a+' '+b+' '+c,'f '+a+' '+c+' '+d]
    (kit/'sky.obj').write_bytes(('\n'.join(txt)+'\n').encode('ascii'))
    (kit/'sky.mtl').write_bytes(b'# Skyrail Express | daybreak fallback\nnewmtl Sr_Daybreak\nKd 0.6 0.78 0.93\nKs 0 0 0\nNs 1\nd 1\nillum 2\n')
    assets['sky']=dict(scale=[1,1,1],count=len(positions),triangles=2*m*n,materials=['Daybreak'],
                       lo=[-356]*3,hi=[356]*3,uv=(n+1)*(m+1),normals=len(positions))
panorama()


def wheel(key,r):
    begin(key)
    def axle(xa,xb,ra,rb,k,n=24):
        tube((xa*r,0,0),(xb*r,0,0),r*ra,k,n,r*rb)
    axle(-.28,.28,1,1,'ink')
    for s in (-1,1):
        axle(.27*s,.377*s,1,.886,'iron')
        axle(.372*s,.394*s,.889,.863,'ink')
        axle(.39*s,.413*s,.638,.619,'gold')
        axle(.406*s,.432*s,.535,.501,'blue')
        axle(.426*s,.452*s,.231,.206,'saffron')
        axle(.449*s,.472*s,.178,.163,'ivory',8)
        for i in range(5):
            a=i*tau/5
            A=lambda q:(.43*s*r,q*r*sin(a),q*r*cos(a))
            tube(A(.135),A(.544),r*.052,'gold' if i else 'chalk',6)
        # A single balancing stripe provides an asymmetric rotation cue.
        fin(.398*s*r,[(.021*r,.654*r),(.15*r,.64*r),(.187*r,.848*r),(.025*r,.884*r)],.014*r,'gold')
    finish()
wheel('mainwheel',.25)
wheel('tailwheel',.18)

begin('shadow')
# Layered ground contact under the two axles and a dark ellipse under the body.
def shade(x,z,w,d,y,k):
    shape=[(x+cos(tau*i/24)*w,y,z+sin(tau*i/24)*d) for i in range(24)]
    wing(shape,.001,k)
shade(0,-.09,2.091,1.17,0,'asphalt')
shade(0,-.09,1.79,1.062,.0011,'iron')
shade(0,-.019,.57,1.809,.00228,'ink')
for s in (-1,1):
    shade(1.18*s,.36,.386,.465,.00236,'ink')
    shade(1.663*s,.031,.252,.68,.00361,'charcoal')
shade(0,-1.98,.229,.348,.00357,'ink')
finish()


# Departure yard and the elevated postal landing field. Both origin points
# lie on the pavement centre. Painted marks stay below the moving contact patch.
def runway(key,half,arrival):
    begin(key)
    tone='claret' if arrival else 'lagoon'
    side='copper' if arrival else 'jade'
    pulse='mint' if arrival else 'sun'
    box(0,-.86,0,13.12,1.432,half*2,'iron',.48)
    box(0,-.137,0,13.59,.232,half*2,side,.072)
    box(0,-.049,0,11.52,.098,half*2,'paving' if arrival else 'tar')
    def line(x,z,w,d,mat,y=.001):box(x,y,z,w,.0018,d,mat)
    length=half*2
    for s in (-1,1):
        # Chequered shoulders and a dashed optical guide beside each rail.
        line(s*5.273,0,.975,length,tone)
        line(s*4.721,0,.114,length,'ivory',.00221)
        line(s*4.478,0,.044,length,'saffron',.00221)
        line(s*3.62,0,.055,length,'asphalt')
        line(s*2.06,0,.031,length,'asphalt')
        box(s*5.923,-.081,0,.383,.154,length,'gold')
        box(s*6.317,-.018,0,.440,.365,length,tone,.052)
        box(s*6.53,-.081,0,.107,.359,length,'brass')
        box(s*6.577,-.581,0,.089,.286,length,'gold')
        box(s*6.591,-.886,0,.048,.099,length,'saffron')
        count=int(length//2)
        for i in range(count):
            z=-half+(i+.5)*length/count
            line(s*5.31,z,.84,.793,'ceramic' if i%2 else 'gold',.0026)
            if i%2:line(s*3.59,z,.201,.94,'mist',.00272)
            if i%2 or i==0:
                box(6.27*s,.14,z,.556,.272,.683,'iron',.078)
                box(6.27*s,.311,z,.444,.09,.553,'gold',.029)
                box(6.27*s,.435,z,.325,.142,.363,pulse,.05)
                box(6.27*s,.54,z,.28,.078,.313,'white',.036)
        for sign in (-1,1):
            for i in range(5):
                line(s*(1.49+i*.543),sign*(half-2.1),.287,2.472,'ivory',.00252)
            for j in range(4):
                z=sign*(half-5.016-j*.946)
                # Stylized gull chevrons guide the eye downrange.
                tip=2.06*s
                wing([(tip,.003,z),(3.25*s,.003,z-.47),(3.25*s,.003,z-.19),(tip,.003,z+.28)],
                     .0016,'gold' if j<2 else pulse)
        for i in range(7):
            z=(i-3)*half/3.61
            box(s*5.995,-1.133,z,1.577,2.064,.705,side,.17)
            box(s*6.693,-.919,z,.31,1.225,.513,'gold',.111)
            tube((s*6.242,-1.04,z),(s*3.603,-4.582,z),.212,'brass',7)
    for i in range(int(half)):
        z=(i+.5)*length/int(half)-half
        line(0,z,.188,.966,'gold' if arrival else 'chalk',.00144)
        line(0,z+.933,8.757,.029,'asphalt')
    for off in (-1,1):
        for i in range(3):
            z=off*(half-1.358-i*.671)
            wing([(x,.0037,z+v) for x,v in [(-1.1,-.27),(0,.181),(1.1,-.27),(1.1,.009),
                  (0,.417),(-1.1,.009)]],.00128,pulse)
    for i in range(3 if arrival else 5):
        z=(i-1)*13 if arrival else (i-2)*13
        box(0,-3.03,z,8.37,3.61,3.474,tone,.541)
        box(0,-5.15,z,9.17,.75,4.14,'gold',.228)
        box(0,-19.419,z,6.019,28.273,3.376,'steel',1.1)
        box(0,-19.609,z,3.119,28.24,3.635,'blue',.328)
        box(0,-5.93,z,7.237,.49,3.955,'ivory',.113)
        for s in (-1,1):
            tube((s*6.157,-1.337,z),(s*2.907,-9.86,z),.265,'brass',8)
            tube((s*2.77,-8.639,z),(s*3.376,-1.46,z+5.243),.199,'blue',7)
        for y in (-10,-17,-24):box(0,y,z,6.732,.491,4.327,side)
    finish()
runway('takeoff',32,False)
runway('landing',18.5,True)



# The warm coastal terminal receives mail. The blue terminal dispatches it.
# Both have an open apron and a roofline of overlapping gilded shells.
def terminal(name,receive):
    begin(name)
    paint='claret' if receive else 'lagoon'
    glass='jade' if receive else 'glass'
    roof='vermilion' if receive else 'blue'
    lamp='sun' if receive else 'mint'
    box(0,-1.016,0,20.676,2.024,15.3,'blue',.616)
    box(0,-.172,0,20.824,.312,15.55,'gold',.059)
    box(0,-.029,0,20.31,.047,15.272,'ceramic')
    box(0,-6.04,0,14.916,9.275,12.786,'steel',1.81)
    box(0,-19.704,0,8.454,22.67,9.826,'silt',2.691)
    for y in (-3.39,-5.677,-9.324):
        box(0,y,0,15.914,.559,13.81,paint,.163)
        box(0,y+.24,0,16.042,.221,13.944,'gold')
    for s in (-1,1):
        tube((s*9.636,-1.424,-6.86),(s*4.226,-13.355,-4.126),.363,'gold',8,.238)
        box(s*6.908,3.75,1.845,4.264,7.574,9.57,'ceramic',.328)
        for t in range(3):
            y=1.15+t*2.34
            box(s*6.98,y,1.81,4.402,1.19,9.88,glass,.106)
            box(s*6.98,y-.66,1.81,4.584,.113,10.021,'gold')
            for k in range(4):box(s*(5.11+k*1.19),y,-3.19,.085,1.21,.176,'brass')
        for j in range(2):
            x=(5.124+j*3.615)*s
            box(x,4.323,-3.26,.471,8.651,.844,'ivory',.123)
            box(x,.78,-3.26,.733,1.517,1.17,paint,.132)
            stalk(x,1.608,-3.269,.489,.226,'gold',8)
            stalk(x,8.692,-3.256,.468,.39,'gold',8)
            tube((x,8.773,-3.27),(x,10.983,-3.27),.197,roof,8,.045)
        box(s*6.938,7.628,1.81,5.328,.45,10.433,paint,.165)
        box(s*6.938,7.968,1.81,5.195,.258,10.172,'gold')
        box(s*6.938,8.459,1.81,4.496,.761,9.299,roof,.29)
        # Freight skids at the edge of the loading court.
        for j in range(3):
            x,z=s*(6.13+j*1.292),-5.335+j*.13
            box(x,.582,z,1.225,1.116,1.248,paint if j!=1 else 'brass',.044)
            for side in (-1,1):box(x+side*.379,.572,z,.082,1.182,1.32,'gold')
            box(x,.629,z-.651,.44,.247,.048,'ivory')
    box(0,4.3,2.278,10.31,9.313,7.83,'iron',.233)
    for j in range(-4,5):
        box(j*1.054,3.227,-1.849,1.025,6.357,.438,paint,.245)
        box(j*1.054,4.794,-2.088,.771,1.036,.137,lamp,.08)
    box(0,3.421,-2.044,.177,6.771,.339,'gold')
    for j in range(4):
        for s in (-1,1):
            x=(2.754-j*.23)*s
            box(x,6.896+j*.331,-2.296,3.655+j*.28,.189,.485,'gold' if j%2 else 'ivory',.075)
    # Half-round vaulted roof, in strips to make each glazed panel editable.
    def vault(z1,z2,r1,r2,k):
        for i in range(14):
            a,b=i*pi/14,(i+1)*pi/14
            panel([(r*cos(u),8.184+r*.812*sin(u)) for u,r in ((a,r1),(a,r2),(b,r2),(b,r1))],
                  (z1+z2)/2,z2-z1,k if isinstance(k,str) else k[i%2])
    vault(-2.866,6.46,4.51,4.795,[paint,roof])
    for j in range(5):vault(-3.03+j*2.31,-2.84+j*2.31,4.34,4.965,'gold')
    for i in range(14):
        a,b=i*pi/14,(i+1)*pi/14
        panel([(0,8.183),(4.521*cos(a),8.184+3.75*sin(a)),(4.521*cos(b),8.184+3.75*sin(b))],
              -2.56,.247,glass if i%2 else 'blue')
        panel([(0,8.183),(4.521*cos(a),8.184+3.75*sin(a)),(4.521*cos(b),8.184+3.75*sin(b))],
              6.17,.229,paint)
    # Postal seal and luminous enamel wings.
    medal(0,8.46,-3.17,2.192)
    if receive:
        # Passenger pier from the receiving hall to the far end of the strip.
        box(6.3,-.398,-9.823,5.761,.769,4.537,'blue',.106)
        box(6.3,-.073,-9.823,5.924,.139,4.528,'gold')
        box(6.3,-.014,-9.823,5.638,.021,4.478,'ceramic')
        for s in (-1,1):
            for j in range(3):
                x=6.3+2.702*s
                box(x,.392,-8.181-j*1.577,.191,.851,.188,'brass')
                box(x,.842,-8.181-j*1.577,.226,.189,.218,'sun')
            box(6.3+2.7*s,.688,-9.703,.133,.103,3.868,'gold')
            tube((6.3+2.6*s,-.45,-11.917),(4.29+2.839*s,-3.683,-5.399),.188,'copper',6)
        for s in (-1,1):
            egg((s*6.919,9.076,.661),(1.875,1.991,1.929),'gold',12,7)
            stalk(s*6.919,11.62,.661,.326,2.412,roof,8,.03)
        for j in range(9):
            a=j*pi/8
            tube((4.731*cos(a),8.08+3.824*sin(a),-2.55),
                 (6.627*cos(a),8.08+5.726*sin(a),-2.55),.19,'saffron',7,.04)
    finish()
terminal('dispatch',False)
terminal('posthouse',True)



def tower(key,arrival):
    begin(key)
    bright='sun' if arrival else 'mint'
    tone='claret' if arrival else 'lagoon'
    roof='vermilion' if arrival else 'jade'
    for y,h,r1,r2,k in [(-12,22,1.632,4.254,'smoke'),(-1.112,1.622,4.231,5.21,'blue'),
                         (-.235,.451,5.35,5.35,'gold'),(.082,.339,5.165,5.03,'ceramic'),
                         (1.226,1.955,3.297,2.894,tone),(2.37,.515,3.124,3.044,'gold'),
                         (5.747,6.738,2.813,1.772,'ivory'),(8.772,1.222,2.345,4.247,'blue'),
                         (9.456,.258,4.493,4.573,'gold'),(9.724,.384,4.187,3.593,tone),
                         (10.785,1.833,3.432,3.911,'glass'),(11.787,.332,4.296,4.312,'gold'),
                         (12.47,1.066,4.201,3.377,roof),(13.133,.421,3.354,2.984,'ivory')]:
        stalk(0,y,0,r1,h,k,12,r2)
    for j in range(12):
        a=tau*j/12
        x,z=sin(a),cos(a)
        tube((2.832*x,2.432,2.832*z),(1.922*x,8.236,1.922*z),.168,tone,6)
        tube((3.482*x,9.722,3.482*z),(3.934*x,11.87,3.934*z),.119,'brass',6)
        tube((4.1*x,12.072,4.1*z),(2.12*x,13.19,2.12*z),.142,'gold',7)
        stalk(4.228*x,1.338,4.228*z,.082,2.274,'brass',6)
        stalk(4.228*x,2.422,4.228*z,.235,.317,bright,7)
    for j in range(3):stalk(0,3.13+1.776*j,0,2.81-j*.268,.247,'gold' if j==1 else tone,12)
    if arrival:
        # The receiving tower carries a gilded observatory instead of the mast.
        egg((0,13.623,0),(2.572,2.686,2.572),roof,16,8)
        for i in range(2):stalk(0,16.274+i*.492,0,.913-i*.24,.48,'gold',12)
        stalk(0,18.164,0,.338,3.47,'copper',8,.03)
        egg((0,19.032,0),(.399,.676,.399),bright,8,5)
    else:
        for j in range(3):
            y=13.835+j*1.138
            stalk(0,y,0,1.306-j*.225,1.183,roof if j!=1 else 'ivory',12)
        stalk(0,17.723,0,.178,3.111,'brass',7)
        egg((0,19.156,0),(.332,.332,.332),bright,8,5)
        ring(0,15.512,0,3.326,3.014,.524,'gold',32)
        for j in range(8):
            a=j*tau/8
            tube((cos(a),15.512+sin(a),0),(3.072*cos(a),15.512+3.072*sin(a),0),.088,bright,7)
    finish()
tower('watch',False)
tower('arrival',True)

begin('windmast')
stalk(0,-13.34,0,.592,28.895,'blue',8,.311)
stalk(0,-1.337,0,.551,2.011,'gold',8,.511)
stalk(0,-1.13,0,1.325,.258,'jade',8)
stalk(0,-.836,0,1.231,.288,'ivory',8)
stalk(0,-2.081,0,.288,1.881,'brass',8,1.277)
stalk(0,3.456,0,.104,6.307,'gold',8,.053)
for i in range(5):
    z=-i*.421
    tube((0,5.779+.18*z,z),(0,5.705+.18*z,z-.426),.449-i*.056,
         'ivory' if i%2 else 'ember',12,.398-i*.056)
stalk(0,6.614,0,.22,.353,'sun',8)
finish()

begin('apron')
# Covered-side service bridges are kept below the eye line of the runway camera.
box(0,-.539,0,11.27,1.09,4.247,'blue',.21)
box(0,.045,0,11.393,.177,4.353,'gold',.047)
box(0,.129,0,11.392,.032,4.193,'ceramic')
for i in range(7):
    for s in (-1,1):
        x=(i-3)*1.709
        box(x,.323,2.01*s,.233,.454,.292,'jade',.043)
        box(x,.558,2.01*s,.155,.12,.247,'mint')
        tube((x,-.829,s*1.85),(x*.6,-3.501,s*.952),.148,'copper',7)
box(0,-2.871,0,6.726,2.48,2.176,'blue',.341)
finish()


units=(1,1,1)
zero=(0,0,0)
def vec(v):return ','.join('%.6f'%a for a in v)
entities=[]
def entity(name,pos,kind,fields,rot=zero,scale=units):
    xform=dict(type='Transform',fields=dict(position=vec(pos),rotation=vec(rot),scale=vec(scale)))
    entities.append(dict(components=[xform,dict(fields=fields,type=kind)],id=len(entities),name=name,parent=-1))
def draw(name,stem,pos,rot=zero,scale=units,light=0,hidden=False):
    assert stem in assets
    tint={'clouds':(.69,.74,.89),'arch':(.77,.88,.96),'span':(.78,.86,.92),'aerie':(.89,.91,1)}
    fields=dict(baseColorTint=vec(tint.get(stem,units)),castShadows='false',emissive='%.6f'%light,
                materialPath='Assets/Materials/skyrail.json' if stem=='sky' else '',
                meshPath=f'Assets/Models/Skyrail/{stem}.obj',
                receiveShadows='true',visible='false' if hidden else 'true')
    entity(name,pos,'MeshRenderer',fields,rot,scale)
entity('Main Camera',(4.8,2.85,-28.8),'Camera',
       dict(farPlane='1000.000000',fov='55.000000',isMainCamera='true',nearPlane='0.100000'),
       (6.312569,-141.340192,0))
entity('Directional Light',(0,10,0),'LightComponent',
       dict(castShadows='false',color='1.000000,0.957000,0.843000',intensity='1.150000',
            range='10.000000',shadowMapResolution='1024',spotAngle='45.000000',
            spotInnerAngle='30.000000',type='0'),(50,-30,0))
draw('Kestrel','kestrel',(0,2,-34.8),light=.175)
for side,s in (('Port',-1),('Starboard',1)):
    draw(side+' Rotor','rotor',(s*1.67,2,-33.74),light=.084)
    draw(side+' Exhaust','exhaust',(s*1.67,2,-35.9),hidden=True)
    draw(side+' Lamp',side.lower(),(s*2.76,2.13,-34.75),light=.12)
draw('Skygate West','west',(-6,7,62))
draw('Skygate East','east',(6,7,62))
draw('Beacon Fire','fire',(0,7,88),light=.42,hidden=True)
draw('Beacon Tower','tower',(0,0,88))
draw('Amber Arch','arch',(0,7,12))
draw('Meridian Arch','arch',(-2,7,28))
draw('North Arch','arch',(2,7,44))
draw('Skygate','lock',(0,7,62))
draw('Sunrise','sky',(0,0,50),light=.296)
for i in range(14):
    # Drop four sets of guide lights beneath the new paved runway.
    draw(f'Mail Viaduct {i+1:02}','span',(0,-.419 if i<4 else 0,i*20-80))
for i in range(8):
    s=1 if i%2 else -1
    draw(f'Nimbus {i+1:02}','clouds',(s*32,-18-i%3,-47+(i//2)*60+8*s),(0,180*(i%2),0),light=.071)
for i,(x,y,z,h,scale) in enumerate([(-73,-10,-8,29,.93),(-58,-10,57,52,.91),
               (56,-9,47,-65,.83),(-55,-9,103,-13,.77)]):
    draw(f'Windward Borough {i+1:02}','aerie',(x,y,z),(0,h,0),(scale,)*3)
draw('Morning Ferry','liner',(24,20.35,147),(0,-96,0))
draw('Evening Ferry','liner',(-57,14,-27),(0,-10,0))
draw('South Station','terminus',(0,0,-90),(0,180,0))
draw('North Station','terminus',(0,0,190))
draw('Port Wheel','mainwheel',(-1.18,1.25,-34.44))
draw('Starboard Wheel','mainwheel',(1.18,1.25,-34.44))
draw('Tail Wheel','tailwheel',(0,1.18,-36.78))
draw('Runway Shadow','shadow',(0,1.006,-34.8))
draw('Departure Runway','takeoff',(0,1,-46))
draw('Arrival Runway','landing',(-18,9,143.5))
draw('Departure Tower','watch',(17.69,1,-43.3),(0,-107,0))
draw('Arrival Tower','arrival',(-35.69,9,145.69),(0,70,0))
draw('South Dispatch Hall','dispatch',(-34.4,1,-51.7),(0,-118,0))
draw('Summit Post House','posthouse',(-24.3,9,174.05))
draw('Departure Walk','apron',(12.113,.85,-43.3))
draw('Arrival Walk','apron',(-30.113,8.85,145.69))
draw('South Windsock','windmast',(-17.1,1,-15.3),(0,-24,0))
draw('Summit Windsock','windmast',(-33.2,9,122.1),(0,116,0))
draw('Nimbus 09','clouds',(-49,-9,182),(0,153,0),light=.071)
draw('Nimbus 10','clouds',(16,-11,199),(0,-19,0),light=.071)
assert len(entities)==len({e['name'] for e in entities})==64
(root/'Scenes').mkdir(exist_ok=True)
scene=root/'Scenes/Default.sparkscene'
scene.write_bytes((json.dumps(dict(entities=entities,version=1),indent=2)+'\n').encode('utf8'))

source.hide_render=True
# Local proof uses the exported mesh/material bytes, loaded back through Blender.
def digest(f):return hashlib.sha256(f.read_bytes()).hexdigest()
def unlit(name,rgb,basic=False):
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
        light=vec('ADD',vec('ADD',diffuse,facing),(.312+emissive,.30+emissive,.276+emissive))
        color=vec('MULTIPLY',light,rgb)
    else:color=(*rgb,1)
    node('ShaderNodeOutputMaterial',node('ShaderNodeEmission',color))
    return m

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
    if key in ('sky','clouds'):
        # A handedness flip invalidates Blender's imported custom normals.
        # Reapply the actual OBJ corner normals for these two smooth meshes.
        lines=fn.read_text(encoding='ascii').splitlines()
        normals=[tuple(map(float,s.split()[1:])) for s in lines if s.startswith('vn ')]
        nv={}
        for line in lines:
            if not line.startswith('f '):continue
            for corner in line.split()[1:]:
                vi,_,ni=map(int,corner.split('/'))
                x,y,z=normals[ni-1]
                nv[vi-1]=(x,z,y)
        for f in obj.data.polygons:f.use_smooth=True
        obj.data.normals_split_custom_set_from_vertices([nv[i] for i in range(len(nv))])
    obj.data.update()
    assert len(obj.data.vertices)==record['count']
    assert len(obj.data.polygons)==record['triangles']
    assert len(obj.data.uv_layers)==1 and all(f.area>0 for f in obj.data.polygons)
    assert all(len(f.vertices)==3 for f in obj.data.polygons)
    assert set(m.name.split('.')[0] for m in obj.data.materials)==set(kd)
    fields=next(e['components'][1]['fields'] for e in entities
                if e['components'][1]['fields'].get('meshPath','').endswith('/'+key+'.obj'))
    tint=tuple(map(float,fields['baseColorTint'].split(',')))
    emissive=float(fields['emissive'])
    for i,m in enumerate(obj.data.materials):
        k=m.name.split('.')[0]
        obj.data.materials[i]=unlit(key+' | '+k,tuple(a*b for a,b in zip(kd[k],tint)),True)
    if key=='sky':
        material=obj.data.materials[0]
        tree=material.node_tree
        sampler=tree.nodes.new('ShaderNodeTexImage')
        sampler.image=bpy.data.images.load(str(root/'Assets/Textures/Skyrail/daybreak.png'))
        sampler.image.colorspace_settings.name='Non-Color'
        sampler.image.pack()
        sampler.image.filepath_raw='//daybreak.png'
        for packed in sampler.image.packed_files:packed.filepath='//daybreak.png'
        texture=next(n for n in tree.nodes if n.type=='VECT_MATH' and n.operation=='MULTIPLY')
        tree.links.new(sampler.outputs[0],texture.inputs[1])
    for col in list(obj.users_collection):col.objects.unlink(obj)
    installed.objects.link(obj)
    readback[key]=obj
    obj.hide_render=True
    v=[(p.co.x,p.co.z,p.co.y) for p in obj.data.vertices]
    for j in range(3):
        assert abs(min(a[j] for a in v)*record['scale'][j]-record['lo'][j])<.0001,(key,j,record['lo'],v[0])
        assert abs(max(a[j] for a in v)*record['scale'][j]-record['hi'][j])<.0001


print('OBJ readback complete',flush=True)
def rot(p,y,r):
    return (Matrix.Rotation(-math.radians(y),3,'Z') @ Matrix.Rotation(-math.radians(p),3,'X')
            @ Matrix.Rotation(-math.radians(r),3,'Y'))
def xyz(x,y,z):return Vector((x,z,y))
def parse(v):return tuple(map(float,v.split(',')))
def ease(x):
    t=min(1,max(x,0))
    return t*t*(3-2*t)
def prop(f):
    def integral(a,b):
        u=min(1,max(0,(f-a)/(b-a)))
        return (b-a)*u**3*(1-.5*u)+max(0,f-b)
    duty=integral(0,54)-.5*(integral(420,504)+integral(504,570))
    return (42*duty+6*(integral(267,292)-integral(315,328)))%360
def rolling(f,z,tail):
    radius=.18 if tail else .25
    travel=z+34.8
    if f>=504:
        travel=z-138
    elif f>90:
        coast=((16 if tail else 12)*tau*radius-13.2)/.2
        t=min(f-90,coast)
        travel=13.2+.4*t*(1-.5*t/coast)
    return math.degrees(travel/radius)%360
def assemble(sample):
    xf=sample['ship']
    R=rot(*xf[3:])
    T=xyz(*xf[:3])
    for e in entities:
        trans,mesh=e['components']
        if mesh['type']!='MeshRenderer':continue
        t=trans['fields']
        key=Path(mesh['fields']['meshPath']).stem
        ob=readback[key].copy()
        ob.name='Stage | '+e['name']
        stage.objects.link(ob)
        ob.hide_render=key=='fire' and not sample['lit']
        pos=xyz(*parse(t['position']))
        scale=xyz(*parse(t['scale']))
        matrix=rot(*parse(t['rotation']))
        if key in ('kestrel','rotor','port','starboard','exhaust','mainwheel','tailwheel'):
            pos=T+R@(pos-xyz(0,2,-34.8))
            matrix=R
            if key=='rotor':
                angle=sample.get('rotor',prop(sample['frame']))
                matrix=R@rot(0,0,angle if e['name'].startswith('Port') else -angle)
            if key=='exhaust':
                ob.hide_render=sample['trail']==0
                scale.y=max(.01,sample['trail'])
            if key in ('mainwheel','tailwheel'):
                angle=rolling(sample['frame'],xf[2],key=='tailwheel')
                matrix=R@rot(angle,0,0)
        if key=='shadow':
            # Match Skyrail::At at lift-off and across the two runway edges.
            if sample['frame']<144:
                contact=min(ease((-14-xf[2])/3),1-ease((xf[1]-2)/1.6))
            elif sample['frame']>=432:
                contact=min(ease((xf[2]-125)/3),1-ease((xf[1]-10)/1.6))
            else:
                contact=0
            scale.x=scale.y=max(.001,contact)
            ob.hide_render=sample['shadow']==0 or scale.x<=.00101
            pos=xyz(xf[0],sample['shadow'],xf[2])
        if key=='fire':
            f=sample['frame']-144
            spark=ease((f-217)/5)
            bloom=spark*(1-ease((f-222)/15))
            scale.x=scale.y=.23+.77*spark+.41*bloom+.061*spark*sin(f*.59)
        if key=='west':pos.x=sample['left']
        if key=='east':pos.x=sample['right']
        ob.location=pos
        ob.rotation_euler=matrix.to_euler()
        ob.scale=scale
    values=sample['cam']
    lens.location=xyz(*values[:3])
    lens.rotation_euler=(rot(*values[3:])@Matrix.Rotation(pi/2,3,'X')).to_euler()
if args.study or args.blend:
    angle=math.radians(55)
    data=bpy.data.cameras.new('55 degree vertical')
    data.sensor_fit='VERTICAL'
    data.sensor_height=24
    data.lens=12/math.tan(angle*.5)
    data.clip_start=.1
    data.clip_end=1000
    lens=bpy.data.objects.new('Director',data)
    S.collection.objects.link(lens)
    S.camera=lens
    stage=collection('03 Skyrail | Director blocking')
    S.render.resolution_percentage=100
    S.render.resolution_x=args.size
    S.render.resolution_y=round(args.size*9/16)
if args.blend:
    source.hide_viewport=True
    installed.hide_viewport=True
    camera=entities[0]['components'][0]['fields']
    assemble(dict(ship=[0,2,-34.8,0,0,0],cam=parse(camera['position'])+parse(camera['rotation']),
                  lit=False,frame=0,trail=0,shadow=1.006,left=-6,right=6))
    for ob in stage.objects:
        if ob.hide_render or ob.name=='Stage | Sunrise':ob.hide_set(True)
    # Preserve a fully portable, packed sky without a link to the export directory.
    assert all(not im.filepath or im.filepath.startswith('//') for im in bpy.data.images)
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type!='VIEW_3D':continue
            space=area.spaces.active
            space.shading.color_type='MATERIAL'
            space.region_3d.view_perspective='CAMERA'
            space.overlay.show_overlays=False
    # Only the opening layout lives in this source file. Animated rigs are
    # sampled by the SDK director from these same metre-scale bind transforms.
    S.render.filepath='//frame-'
    S.render.fps=24
    S.frame_start=0
    S.frame_end=575
    S.frame_set(0)
    args.blend.parent.mkdir(exist_ok=True,parents=True)
    bpy.context.preferences.filepaths.save_version=0
    bpy.ops.wm.save_as_mainfile(filepath=str(args.blend.resolve()),compress=True,relative_remap=False)
if args.study:
    assert args.previews
    args.previews.mkdir(exist_ok=True,parents=True)
    for row in json.loads(args.study.read_text(encoding='utf8')):
        if args.frames and row['frame'] not in args.frames:continue
        for part in list(stage.objects):bpy.data.objects.remove(part,do_unlink=True)
        assemble(row)
        S.render.filepath=str(args.previews/('frame-%03d.png'%row['frame']))
        bpy.ops.render.render(write_still=True)
