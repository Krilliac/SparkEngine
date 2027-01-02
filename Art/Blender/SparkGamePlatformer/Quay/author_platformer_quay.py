"""Kestrel Quay. Original cliffside relay, kingfisher courier and pickup tokens.
Run with Blender in background, two CPU threads. Coordinates in the builders are
Spark world metres, +X right, +Y up, camera looking along +Z. No external media.
"""
import bpy, bmesh, math, sys, argparse, collections, hashlib, json
from math import sin, cos, pi, tau, sqrt
from mathutils import Vector, Matrix
from pathlib import Path

args=argparse.ArgumentParser()
args.add_argument('--out',type=Path,required=True)
args.add_argument('--shots',nargs='+',default=['start','crossing','portrait','drop'])
args.add_argument('--kit',type=Path,default=Path(__file__).resolve().parents[2]/'Assets/Models/Platformer/Kit')
args.add_argument('--draft',action='store_true')
args.add_argument('--export-only',action='store_true')
args=args.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
root=args.out.resolve()
kit=root/'Models'/'Quay'
kit.mkdir(exist_ok=True,parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
S=bpy.context.scene
S.unit_settings.system='METRIC'
S.render.engine='CYCLES'
S.cycles.device='CPU'
S.render.threads_mode='FIXED';S.render.threads=2
S.render.image_settings.file_format='PNG';S.render.film_transparent=False
S.render.image_settings.color_mode='RGB';S.render.image_settings.color_depth='8'
S.world=bpy.data.worlds.new('Dawn');S.world.color=(.08,.23,.34)
S.view_settings.view_transform='Raw';S.view_settings.look='None'
S.cycles.samples=2 if args.draft else 8;S.cycles.use_denoising=False
S.cycles.max_bounces=0;S.render.use_persistent_data=False
# These are diffuse coefficients for the engine's Basic path, which writes UNORM.
pal={
'ink':'15192e','berry':'642441','brick':'a13834','red':'ec3e28','ginger':'fb692e','honey':'ffab39',
'oat':'ffdc88','cream':'fff3cd','snow':'fff8e6','brass':'cc7736','bark':'492e36','bark2':'754036',
'moss':'136d66','fir':'154154','blue':'144568','glass':'16bbc9','ice':'91f5eb',
'jade':'39c997','grass':'67c86a','lime':'aed955','sun':'fff661','sky':'4293ce',
'rose':'ef6578','copper':'b85b38','teal':'227e8c','navy':'213354','denim':'385177',
'violet':'534566','stone':'6e5b74','clay':'b86d59','hazard':'ff1733',
'haze':'ffb792','glacier':'97c7cd','back':'7095af','mid':'516d93','near':'3d576e',
'pale':'ffe8b3','dusk':'695676','bluepine':'325676','pine':'24526a','rust':'975467'
}
pal.update({
'chalk':'ffebc8','apricot':'f4a855','flame':'ec5023','tomato':'db3221','coffee':'693437',
'wing':'235175','azure':'079ecc','turq':'19d7c9','golden':'fead16','sunset':'ef7526',
'marina':'0f6776','kohl':'151d33','iceblue':'b8efff','peach':'ffceb2','plank':'bb6736',
'rope':'eba464','berryblue':'1e3561','bronze':'935027','foam':'cef8df','dune':'d5864b',
'sail':'f6c58a','sand':'fcdba4','wine':'923037','whitecap':'eaeed9','cloud':'d4e6cd',
'cloudshadow':'e4b7a5','skyhigh':'428dc5','skylow':'f3c38f','skymid':'73cad2',
'hillfog':'acb4a8','hill':'688894','hillshadow':'536379','hillsun':'a69a86',
'reef':'326785','sea':'226981','sea2':'208b93','sea3':'3babb2','hazefoam':'8fe3ca',
'reefsun':'3e8c99','nearrock':'224566','nearshade':'1d354d','cliffs':'2c5b75',
'cloudrose':'e6ada5','backpine':'367574','greysail':'b5b7ac','puff':'fce1b6',
'fig':'a2394c','chalkblue':'82e7e9','yellow':'ffd454','gemblue':'47e3ff'
})
def rgb(k):
    a=pal[k];return tuple(int(a[i:i+2],16)/255.0 for i in (0,2,4))
def collection(name):
    col=bpy.data.collections.new(name);S.collection.children.link(col);return col
source=collection('01 Quay | editable metre-scale pieces')
installed=collection('02 Quay | OBJ readback')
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
    lines=['# Kestrel Quay | original SparkEngine SparkGamePlatformer art','mtllib '+tag+'.mtl','o '+tag]
    lines+=['v '+fmt([a/b for a,b in zip(p,scale)]) for p in points]
    lines+=['vt '+fmt(p) for p in uv]; lines+=['vn '+fmt(p) for p in ns]
    mtl=['# Kestrel Quay | solid faceted diffuse palette']
    for k,tri in sorted(groups.items()):
        lines+=['usemtl Kq_'+k]+tri
        mtl+=['','newmtl Kq_'+k,'Kd '+fmt(rgb(k)),'Ks 0.15 0.15 0.15','Ns 28','d 1','illum 2']
    for ext,content in [('obj',lines),('mtl',mtl)]:
        (kit/(tag+'.'+ext)).write_bytes(('\n'.join(content)+'\n').encode('ascii'))
    assets[tag]=dict(scale=list(scale),count=len(points),triangles=len(mesh.polygons),materials=keys,
                     lo=lo,hi=hi,uv=len(uv),normals=len(ns))
    # Keep an editable copy in Blender's Z-up modelling frame.
    ob.data.transform(Matrix(((1,0,0,0),(0,0,1,0),(0,1,0,0),(0,0,0,1))))
    ob.data.flip_normals();ob.data.update()
    print('Export',tag,len(points),len(mesh.polygons),len(keys),flush=True)


# Rill. The kingfisher's eye, flight goggles, bent crest and white cheek stripe
# repeat on each side, so yawing by half a turn needs no mirrored geometry.
begin('rill')
egg((0,.70,0),(.296,.39,.27),'berryblue',14,9,-.12)
egg((.1,.78,0),(.245,.34,.253),'apricot',14,7,-.2)
stalk(.024,.535,0,.267,.095,'coffee',14)
box(.25,.535,0,.092,.082,.105,'yellow',.018)
for s in (-1,1):
    # Spread tail tips and leather flight satchel.
    egg((-.34,.61,s*.09),(.285,.08,.069),'wing',8,5,.41)
    box(-.18,.625,s*.225,.286,.228,.123,'coffee',.036)
    box(-.18,.646,s*.24,.239,.171,.129,'plank',.021)
    box(-.18,.70,s*.254,.25,.073,.115,'apricot',.023)
    box(-.18,.641,s*.308,.044,.087,.028,'yellow',.008)
    # Wing coat and layered feather tips.
    egg((-.007,.846,.231*s),(.22,.157,.089),'wing',12,7,.52)
    for i in range(3):
        egg((-.13+i*.07,.817-i*.032,.288*s),(.139,.04,.031),
            ['azure','turq','azure'][i],8,4,.51)
    disk(.069,.921,.314*s,.053,.035,'yellow',10)
# Three-piece red silk pennant scarf.
panel([(-.17,1.036),(-.39,1.128),(-.59,1.17),(-.812,1.122),(-.69,1.062),(-.85,.976),(-.565,1.024),(-.32,.966)],.056,.087,'tomato')
panel([(-.2,1.023),(-.49,1.044),(-.701,.862),(-.567,.881),(-.548,.811),(-.373,.922),(-.2,.9)],-.055,.072,'flame')
egg((-.06,1.033,0),(.316,.124,.313),'tomato')
egg((-.285,1.04,0),(.126,.116,.139),'sunset',10,5)
# Head, white throat, wraparound mask and brass goggles.
egg((.042,1.348,0),(.365,.348,.352),'azure',16,10)
egg((.137,1.252,0),(.29,.201,.32),'chalk',14,8)
egg((-.178,1.555,0),(.284,.11,.175),'wing',11,5,-.44)
egg((-.147,1.633,0),(.229,.069,.098),'turq',11,5,-.56)
for s in (-1,1):
    egg((-.16,1.288,.259*s),(.205,.094,.041),'chalk',10,5,.16)
    egg((-.018,1.41,.282*s),(.306,.091,.069),'kohl',12,6,.071)
    egg((-.232,1.451,.214*s),(.135,.055,.079),'iceblue',9,5,-.25)
    disk(.147,1.385,s*.318,.187,.095,'coffee',16)
    disk(.147,1.385,s*.367,.172,.031,'yellow',16)
    disk(.147,1.385,s*.386,.138,.019,'berryblue',16)
    disk(.144,1.385,s*.397,.101,.016,'kohl',16)
    disk(.194,1.44,s*.409,.054,.02,'snow',10)
    disk(.104,1.341,s*.411,.018,.024,'gemblue',8)
    disk(-.124,1.416,s*.351,.046,.022,'sunset',9)
    box(-.111,1.421,s*.363,.044,.012,.013,'yellow',.002)
# Light-catching split beak.
tube((.289,1.295,0),(.654,1.242,0),.126,'golden',10,.009)
tube((.302,1.233,0),(.598,1.224,0),.071,'flame',8,.008)
finish()

# Pivot at the hip; soles sit at exactly -0.44 m.
begin('boot')
tube((0,-.025,0),(0,-.277,0),.077,'ink',9,.084)
stalk(0,-.26,0,.108,.101,'ginger',10)
stalk(0,-.209,0,.119,.054,'yellow',10)
box(.047,-.355,0,.32,.142,.191,'coffee',.052)
box(.05,-.415,0,.345,.05,.208,'ink',.018)
box(.14,-.351,0,.128,.119,.20,'apricot',.036)
for s in (-1,1):
    disk(-.01,-.326,s*.10,.059,.02,'sunset',10)
finish()

# Vertical projection of the foot axis. Small solid brass ticks make the landing
# point visible even against a dark conveyor. The plane never spans two ledges.
begin('plumb')
stalk(0,.001,0,.49,.003,'nearshade',18)
stalk(0,.003,0,.402,.003,'marina',18)
stalk(0,.005,0,.327,.003,'nearshade',18)
for s in (-1,1):
    box(s*.409,.008,0,.128,.006,.112,'yellow')
finish()

# Horizontal wood runners and scalloped nautical fascia fit each collider.
# Unit width and depth, vertical origin exactly one metre beneath its walkable plane.
begin('quay_deck')
box(0,1.002,0,1,.01,1,'marina')
for i in range(6):
    box(0,1.009,-.4167+i/6,.989,.007,.156,'teal' if i%2 else 'moss')
for x in (-.447,.447):
    box(x,1.014,0,.022,.006,.991,'oat')
for x in (-.489,.489):
    box(x,1.012,0,.023,.01,.992,'honey')
for s in (-1,1):
    box(0,.901,s*.519,.991,.18,.056,'bark',.039)
    box(0,.953,s*.549,.992,.091,.021,'honey',.022)
    box(0,.865,s*.551,.959,.055,.023,'brass',.018)
    box(0,.624,s*.517,.895,.37,.075,'ink',.077)
    box(0,.645,s*.556,.851,.272,.028,'wing',.069)
    for j in range(3):
        box(j*.186-.186,.645,s*.575,.151,.041,.013,'turq',.012)
    for side in (-1,1):
        x=side*.406
        box(x,.766,s*.58,.032,.496,.022,'bronze',.016)
        box(x,.794,s*.596,.026,.445,.016,'apricot',.014)
        for y in (.634,.925):
            box(x,y,s*.607,.012,.043,.012,'ink',.005)
    box(0,.447,s*.548,.698,.082,.055,'brass',.018)
    box(0,.455,s*.581,.68,.035,.027,'rope',.01)
finish()

def medallion(k,edge):
    disk(0,0,0,.40,.12,'kohl',16)
    for s in (-1,1):
        disk(0,0,s*.066,.359,.029,k,16)
        ring(0,0,s*.086,.354,.301,.027,edge,16)
begin('star')
medallion('wine','apricot')
for s in (-1,1):star(0,0,s*.113,.285,'yellow',5)
finish()
begin('flight')
medallion('marina','gemblue')
for s in (-1,1):
    for y in (-.115,.05):
        panel([(-.21,y-.05),(0,y+.112),(.21,y-.05),(.21,y+.041),(0,y+.207),(-.21,y+.041)],s*.114,.029,'snow')
finish()
begin('brass_key')
ring(-.166,0,0,.202,.105,.105,'honey',16)
box(.167,.048,0,.496,.117,.105,'golden',.046)
box(.347,-.06,0,.114,.194,.115,'yellow',.018)
box(.177,-.056,0,.069,.135,.106,'honey',.022)
for s in (-1,1):
    ring(-.166,0,.063*s,.175,.116,.018,'cream',12)
    box(.187,.066,.06*s,.403,.032,.018,'cream')
finish()
begin('heart')
panel([(-.43,.1),(-.346,.274),(-.136,.323),(0,.183),(.145,.315),(.32,.28),(.427,.105),(.364,-.034),(0,-.367),(-.354,-.038)],0,.148,'tomato')
for s in (-1,1):
    box(-.222,.182,s*.081,.144,.069,.032,'peach',.024)
    box(0,0,s*.086,.254,.076,.018,'snow')
    box(0,0,s*.085,.076,.265,.021,'snow')
finish()
begin('opal')
tube((0,-.428,0),(0,.109,0),.01,'glass',6,.328)
tube((0,.109,0),(0,.298,0),.328,'gemblue',6,.151)
stalk(0,.103,0,.343,.05,'snow',6)
for s in (-1,1):star(.092,.189,.276*s,.149,'chalk',4)
finish()

# Gameplay hazards. Box hazards use centred unit bounds, patrol discs use
# radius one and are scaled from simulation data. No alpha or glow required.
begin('blade')
disk(0,0,0,.812,.116,'kohl',36)
for j in range(12):
    t=j*tau/12
    panel([(r*cos(t+a),r*sin(t+a)) for r,a in ((.693,-.21),(1,.08),(.74,.22))],0,.084,'flame')
ring(0,0,-.053,.794,.689,.05,'hazard',36)
ring(0,0,-.081,.612,.54,.036,'apricot',24)
disk(0,0,-.116,.335,.132,'wine',8)
disk(0,0,-.19,.224,.035,'flame',8)
disk(0,0,-.22,.11,.04,'cream',6)
for i in range(6):
    t=i*tau/6
    disk(.432*cos(t),.432*sin(t),-.081,.076,.036,'bronze',7)
finish()
begin('press')
box(0,.109,0,.979,.776,.958,'kohl',.042)
box(0,.148,-.473,.883,.552,.021,'berry',.054)
box(0,.156,-.485,.699,.421,.016,'brick',.051)
for s in (-1,1):
    box(s*.432,.14,-.48,.106,.688,.04,'bronze',.014)
    for j in (-.119,.415):disk(s*.432,j,-.489,.024,.019,'sand',8)
for z in (-.364,-.001,.378):
    for i in range(8):
        x=i*.125-.4375
        panel([(x-.058,-.21),(x+.058,-.21),(x,-.5)],z,.211,'flame' if i%2 else 'ginger')
box(0,-.214,0,1,.148,1,'kohl')
for j in range(8):
    a=j*.12-.499
    panel([(a,-.28),(a+.056,-.28),(a+.11,-.15),(a+.054,-.15)],-.501,.003,'yellow')
for dy in (.07,.234):
    panel([(-.183,dy+.11),(0,dy-.029),(.183,dy+.11),(.183,dy-.014),(0,dy-.16),(-.183,dy-.014)],-.494,.008,'honey')
finish()
begin('shot')
egg((0,0,0),(1,1,1),'hazard',12,6)
disk(0,0,-.806,.661,.31,'wine',12)
disk(0,0,-.931,.491,.12,'yellow',12)
star(0,0,-.995,.353,'cream')
finish()
begin('launcher')
box(0,0,0,1,1,1,'kohl',.126)
for u in (-.372,.372):
    box(u,0,0,.124,.984,1.02,'brick',.053)
    for v in (-.325,.325):disk(u,v,-.508,.034,.016,'honey',7)
zig(-.134,0,-.506,.25,'ginger');zig(.129,0,-.509,.25,'sun')
tube((.369,0,0),(.51,0,0),.38,'hazard',12)
finish()
begin('beam')
box(0,0,0,1,1,.862,'hazard')
box(0,0,-.432,.318,.995,.131,'pale')
for s in (-1,1):box(0,s*.471,0,.97,.058,1,'brick')
finish()
begin('lava')
box(0,-.05,0,1,.90,.997,'brick')
box(0,.261,0,.999,.39,1,'flame')
for j in range(20):
    x=(j-9.5)/20
    for k in range(3):
        h=.024+.014*cos(j*5.36+k*.79)
        box(x,.454+h/2,k*.333-.333,.049,h,.332,('tomato','ginger','honey')[(j+k*5)%3])
    box(x,.332+.027*sin(j*2.42),-.50,.049,.073,.007,'honey')
finish()
begin('updraft')
for q in range(4):
    y=q*.222-.336
    for s in (-.338,.338):
        # Sparse blue feathers sit at the rear of the wind field.
        panel([(s+u,y+v) for u,v in ((-.127,-.019),(0,.026),(.127,-.019),(.127,-.043),(0,.001),(-.127,-.043))],.428,.017,'ice')
        box(s,y-.049,.428,.016,.044,.012,'glass')
finish()

def puff(x,y,z,w,k='puff'):
    # Layered, horizontal clouds with long, broken wind streaks.
    box(x,y,z,w,w*.043,.52,k,w*.018)
    for u,v,r in ((-.29,.031,.118),(-.125,.077,.156),(.061,.121,.198),(.245,.038,.111)):
        egg((x+u*w,y+v*w,z+.19),(r*w,r*w*.79,w*.042),k,10,6)
    box(x-w*.386,y-w*.045,z+.11,w*.413,w*.022,.32,k)

begin('trade_sky')
# Five strips around the sun and twelve sky tones keep the horizon free of
# hard value steps under the engine's single directional light.
def grad(k,a,b,t):
    pal[k]=''.join('%02x'%round((x*(1-t)+y*t)*255) for x,y in zip(rgb(a),rgb(b)))
    return k
for i in range(15):
    y=-8+i*3.0
    k=grad('light'+str(i),'skylow','skymid',i/7) if i<8 else grad('light'+str(i),'skymid','skyhigh',(i-7)/7)
    box(0,y+1.5,6,384,3.001,.36,k)
box(0,95,7,384,116,.41,'skyhigh')
disk(29,10,4,12,.38,'sand',42)
disk(29,10,3,10.41,.36,'cream',42)
for i in range(18):
    x=-120+15*i
    y=5+(19*i%23)
    puff(x,y,1,15+(19*i)%14,('whitecap','puff','hazefoam')[i%3])
for x,y,w in ((23,7,19),(-26,12,15),(1,4,10),(44,8,13)):
    puff(x,y,-1,w)
for i in range(22):
    x=-141+i*13
    y=-3+(i*23)%9
    w=8+3*(i%3)
    k='hillfog' if i%2 else 'hill'
    panel([(x-w,-13),(x-w*.7,y-2),(x-w*.2,y+2),(x+w*.46,y),(x+w,-13)],-1-(i%4),.41,k)
    panel([(x-w*.73,y-4),(x-w*.2,y+2),(x+w*.46,y),(x+.13*w,y-3),(x-.34*w,y-2)],-1.5-(i%4),.3,'hillsun')
for i,k in enumerate(('hazefoam','sea3','sea2','sea','reef','nearrock','nearshade')):
    bottom=-8.2-sum([1.4,5,8,12,14,23,108][:i])
    h=[1.4,5,8,12,14,23,108][i]
    box(0,bottom-h/2,-7,370,h+.015,.82,k)
for i in range(117):
    x=-116+((547*i)%230)
    y=-9-((73*i)%387)/10
    box(x,y,-8,1+(41*i)%91/10,.085+(i%3)*.07,.26,'sea3' if i%3 else 'hazefoam')
for i in range(11):
    box(29+sin(i*2.88)*(2+i*.24),-9-i*.52,-8.42,7+cos(i*2.31)*3,.18,.24,'sand')
finish()

def basalt(x,y,z,w,k='cliffs'):
    # A layered wave-cut basalt island.
    stalk(x,y-5*w,z,.68*w,w*10,k,7,w)
    stalk(x,y-.12*w,z,w*1.024,w*.35,'reefsun',7,.95*w)
    stalk(x,y+.021*w,z,w*.97,w*.11,'backpine',7,.89*w)
    for i in range(5):
        angle=(i+.5)*pi/5
        cx=x+w*.78*cos(angle);cz=z-.77*w*sin(angle)
        stalk(cx,y-w*(1.4+i*.021),cz,w*.28,w*(2.24+.14*sin(i*4)),
              ('nearrock','reef','nearshade','cliffs','nearrock')[i],6,w*.25)
def lookout(x,y,z,h):
    r=h*.102
    stalk(x,y+h*.35,z,r,h*.7,'sail',12,r*.66)
    for i in (1,3,5):
        stalk(x,y+(i+.5)*h*.10,z,r*(1.04-i*.049),h*.102,'wine',12,r*(.99-i*.049))
    stalk(x,y+h*.735,z,r*1.22,h*.058,'nearshade',14)
    stalk(x,y+h*.82,z,r*.77,h*.128,'yellow',12)
    for s in range(6):
        a=s*tau/6
        stalk(x+cos(a)*r*.8,y+.82*h,z+sin(a)*r*.8,r*.072,h*.128,'nearrock',6)
    stalk(x,y+h*.94,z,r*1.097,h*.136,'wine',12,r*.11)
    stalk(x,y+h*1.045,z,r*.057,h*.133,'nearrock',6)
    panel([(x,y+1.1*h),(x+h*.27,y+1.063*h),(x,y+1.018*h)],z,.147,'flame')
    for i in range(2):box(x,y+h*(.21+i*.26),z-r*(.89-i*.13),r*.31,h*.069,.24,'nearshade')
def house(x,y,z,h):
    box(x,y+h*.35,z,h*.87,h*.7,h*.774,'dune',.09)
    panel([(x-h*.547,y+h*.646),(x,y+h*1.181),(x+h*.547,y+h*.646)],z,h*.895,'wine')
    box(x-.18*h,y+h*.239,z-h*.416,h*.183,h*.469,.28,'nearshade',.077)
    box(x+h*.194,y+h*.431,z-h*.407,h*.183,h*.186,.196,'sand',.071)
    box(x+.29*h,y+1.007*h,z,h*.149,h*.257,h*.15,'bronze')
def flutter(x,y,z,k='nearrock'):
    for side in (-1,1):
        panel([(x,y),(x+.46*side,y+.41),(x+.915*side,y+.464),(x+.48*side,y+.221)],z,.05,k)

begin('quayside')
for j,(x,y,r) in enumerate(((-52,6,6),(-34,-4,8),(-18,-4,6),(15,-7,5),(34,-3,7),(54,-5,8),(77,-4,8),(93,1,5))):
    basalt(x,y,j%3,r)
    if j in (2,4,6):lookout(x-1,y+.24,j%3,11+(j%3)*1.55)
    for i in range(2):
        house(x+1.34+i*2.15,y+.18,j%3-.71,2.19+i*.24)
    for s in range(3):
        a=x-2.64-s
        stalk(a,y+1.137,j%3+.65,.146,2.5,'nearshade',6)
        stalk(a,y+1.56,j%3+.65,.75,2.18,'marina',7,.14)
        stalk(a,y+2.46,j%3+.65,.65,1.94,'backpine',7,.025)
for j,(x,y) in enumerate(((-7,9),(-4,8),(-1,10),(9,5),(15,7),(35,8),(40,10),(65,6))):
    flutter(x,y,-1+j%3)
for j in range(22):
    x=-66+j*7.7
    y=-11-(j*17%13)
    box(x,y,-3 if j%2 else -2,7+j%3,1.67,.84,'reefsun',.38)
    for q in (-1,1):
        egg((x+q*2.8,y-.58,-3.52),(3.6,1.29,2.55),'reef',10,4)
finish()

begin('postship')
# Brass and vermilion postal dirigible with winged envelope badge.
egg((0,2.31,0),(3.26,1.39,1.27),'apricot',16,10)
for s in (-1,1):
    panel([(-2.43,2.293),(-3.844,3.944),(-4.23,3.911),(-3.88,2.276),(-4.21,1.223),(-3.76,1.224)],s*.16,.213,'wine')
    for i in range(3):
        x=-2.18+i*2.18
        # Longitudinal ribs of the envelope.
        radius=sqrt(1-(x/3.26)**2)
        for j in range(8):
            pts=[(x,2.31+radius*1.418*cos(t),s*radius*1.286*sin(t)) for t in (j*pi/8,(j+1)*pi/8)]
            tube(*pts,.067,'wine',6)
    for side in (-1,1):
        tube((1.94*side,1.29,.452*s),(.911*side,.385,.332*s),.044,'bark',5)
    disk(0,2.239,s*1.266,.709,.21,'wine')
    box(.0,2.247,s*1.394,.904,.59,.061,'chalk',.085)
    for side in (-1,1):
        tube((.42*side,2.482,s*1.436),(0,2.17,s*1.436),.039,'bronze',6)
    for i in range(2):
        for side in (-1,1):
            box((.985+i*.043)*side,2.364-i*.204,s*1.184,.819-i*.193,.102,.067,'chalk',.049)
box(0,.359,0,2.4,.658,.821,'coffee',.186)
box(0,.61,0,2.62,.117,.966,'honey',.051)
for i in range(4):disk(-.711+i*.475,.361,-.463,.115,.112,'chalkblue',9)
tube((-1.43,.331,0),(-1.01,.331,0),.104,'bronze',8)
egg((-1.445,.326,0),(.095,.55,.079),'teal',8,4)
finish()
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
        light=vec('ADD',vec('ADD',diffuse,facing),(.312,.30,.276))
        color=vec('MULTIPLY',light,rgb)
    else:color=(*rgb,1)
    node('ShaderNodeOutputMaterial',node('ShaderNodeEmission',color))
    return m


tints={k:(1,1,1) for k in assets}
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
        obj.data.materials[i]=unlit(key+' | '+k,tuple(c*t for c,t in zip(kd[k],tints[key])),True)
    for col in list(obj.users_collection):col.objects.unlink(obj)
    installed.objects.link(obj)
    readback[key]=obj
    obj.hide_render=True
    v=[(p.co.x,p.co.z,p.co.y) for p in obj.data.vertices]
    for j in range(3):
        assert abs(min(a[j] for a in v)*record['scale'][j]-record['lo'][j])<.0001,(key,j,record['lo'],v[0])
        assert abs(max(a[j] for a in v)*record['scale'][j]-record['hi'][j])<.0001
(root/'inventory.json').write_bytes((json.dumps(assets,indent=2)+'\n').encode())
print('Independent OBJ readback complete',flush=True)
if args.export_only:sys.exit(0)
# Context meshes come from the repository's original Platformer kit. They are
# read for the offline stage proof and are never changed or re-exported.
catalogue = {
    'floating_platform':(.48,.49,.69),'spring_pad':(1,.62,.34),'coin':(1,.91,.57),
    'spike_hazard':(.9,.42,.37),'checkpoint_beacon':(1,1,1),'goal_arch':(1,1,1),'goal_flag':(1,1,1),
    'platformer_windmill_lift':(.51,.69,.74),'platformer_clockwork_gear_bridge':(.62,.45,.51),
    'platformer_crystal_bell_tower':(.72,.66,.76),'platformer_spring_launcher_pad':(.77,.52,.53),
    'gem':(.24,.42,.68)
}
legacy=args.kit
for key,colour in catalogue.items():
    fn=legacy/(key+'.obj')
    kd={}
    for row in fn.with_suffix('.mtl').read_text().splitlines():
        if row.startswith('newmtl '):paint_name=row.split()[1]
        if row.startswith('Kd '):kd[paint_name]=tuple(map(float,row.split()[1:]))
    assert 'FINISHED' in bpy.ops.wm.obj_import(filepath=str(fn),forward_axis='Z',up_axis='Y')
    objects=list(bpy.context.selected_objects)
    if len(objects)>1:
        bpy.context.view_layer.objects.active=objects[0];bpy.ops.object.join()
    o=objects[0];o.data.transform(Matrix.Diagonal((-1,1,1,1))@o.matrix_world.copy());o.data.flip_normals()
    o.matrix_world=Matrix.Identity(4);o.data.update()
    for i,m in enumerate(o.data.materials):
        name=m.name.split('.')[0]
        o.data.materials[i]=unlit(key+' | '+name,tuple(c*t for c,t in zip(kd[name],colour)),True)
    for col in list(o.users_collection):col.objects.unlink(o)
    installed.objects.link(o);o.hide_render=True;readback[key]=o
for col in (source,installed):col.hide_render=True
presentation=collection('03 Quay | stage placement')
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
C.data.sensor_height=24;C.data.clip_end=240
def hero(x,y,angle,right=True):
    yaw=0 if right else 180
    direction=1 if right else -1
    place('rill',x,y,0,yaw=yaw)
    for s in (-1,1):
        rot=angle*s
        place('boot',x+.105*s*direction,y+.44,s*.136,yaw=yaw,roll=rot)
def render(shot):
    for ob in list(presentation.objects):bpy.data.objects.remove(ob,do_unlink=True)
    w=1024 if args.draft else 1600
    S.render.resolution_x=w;S.render.resolution_y=int(w*9/16);S.render.resolution_percentage=100
    x,y=(0,0)
    if shot=='crossing':x,y=(8,2.16)
    if shot=='drop':x,y=(57.5,12)
    if shot=='spring':x,y=(40,6)
    if shot=='finish':x,y=(95,7)
    if shot=='press':x,y=(72,12)
    if shot=='portrait':
        hero(.08,0,8)
        cam((2.15,1.52,-4.5),(-.05,.909,0),26)
        place('trade_sky',0,0,66)
    elif shot=='tokens':
        for i,k in enumerate(('star','flight','opal','heart','brass_key')):place(k,1.13*(i-2),0,0)
        cam((.24,.7,-5),(0,0,0),37)
    else:
        camX=x+3.9;camY=y+4.65
        cam((camX,camY,-14.8),(camX,camY-14.8*math.tan(math.radians(11.8)),0),60)
        for cx,cy,width,depth in ((0,0,10,4),(12,2,3,3),(22,4,7,3),(32,5.33,4,3),(55,12,6,4),(65,12,3,3),(72,12,3,3),(84,9,6,4),(92,6,4,4),(100,5,6,6)):
            place('floating_platform',cx,cy-1,0,(width/3,1,depth/3))
            place('quay_deck',cx,cy-1,0,(width,1,depth))
        place('spring_pad',48,2-.58*3,0,(3,3,3))
        place('goal_arch',100,5,1.47,yaw=180);place('goal_flag',98.77,5,2.4,yaw=180)
        for cx,cy in ((25,5),(55,13),(90,6)):place('checkpoint_beacon',cx,cy,1)
        place('blade',55,13,0,(1.5,)*3,roll=23)
        place('press',80,8.5,0,(4,3,4))
        place('launcher',45,5,0,(2,1,2))
        place('shot',51,5,0,(.3,.3,.3))
        place('updraft',38,0,0,(4,20,4))
        place('beam',60,8,0,(.3,6,.3))
        place('lava',30,-2,0,(30,2,6))
        for col in range(20):
            for row in range(4):
                place('spike_hazard',4.5+col,-1.5,-1.5+row,(1,1/.64,1))
        for c in range(8):place('coin',5+2*c,.75,0,yaw=202)
        for u,v in ((30,8),(60,16),(90,20)):place('star',u,v,0)
        for u,v in ((55,14),(72,14)):place('opal',u,v,0)
        for u,v,rot in ((20,1,0),(40,1,-90),(70,1,180)):place('flight',u,v,0,roll=rot)
        place('heart',85,25,5);place('brass_key',48,5,0)
        place('trade_sky',x*.86,y*.84,66)
        place('quayside',x*.61,y*.58,25)
        place('postship',x*.82+7,y*.7+7.6,9,(1.1,1.1,1.1))
        place('platformer_crystal_bell_tower',-8,-4.75,14,(1.24,)*3,yaw=154)
        place('platformer_clockwork_gear_bridge',-15,-4.75,14,yaw=180)
        place('platformer_windmill_lift',31,-7,18,(1.66,)*3,yaw=168)
        for i in range(5):
            u,v,w=40+i*10,6+i*1.2,44+(i%2)*4.5
            place('floating_platform',u,v,w,(1.05,1.8,1.05),yaw=i*12)
            place('gem',u,v+(4.1 if i==2 else 2.3),w,(1.8,)*3,yaw=i*30)
            if i==2:place('platformer_spring_launcher_pad',u,v+1.8,w,yaw=196)
            if i in (1,3):place('spring_pad',u+.7,v+1.8,w,(1.2,)*3)
        hero(x,y+.018,33 if shot in ('crossing','spring') else 0)
        if shot in ('start','drop'):place('plumb',min(x,57.56),y+.021,0,(1.3,1,1.04))
    print('CPU preview',shot,flush=True)
    S.render.filepath=str(root/(('check-' if args.draft else '')+shot+'.png'))
    bpy.ops.render.render(write_still=True)
for shot in args.shots:render(shot)
if not args.draft:
    source.hide_viewport=True;installed.hide_viewport=True
    S.render.filepath='//Kestrel-Quay.png'
    bpy.ops.wm.save_as_mainfile(filepath=str(root/'Quay.blend'),compress=True)
