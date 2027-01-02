"""Windpost Reach. An original mountain railway and red panda courier.
Run with Blender in background, two CPU threads. Coordinates in the builders are
Spark world metres, +X right, +Y up, camera looking along +Z. No external media.
"""
import bpy, bmesh, math, sys, argparse, collections, hashlib, json
from math import sin, cos, pi, tau, sqrt
from mathutils import Vector, Matrix
from pathlib import Path

args=argparse.ArgumentParser()
args.add_argument('--out',type=Path,default=Path(__file__).resolve().parent)
args.add_argument('--shots',nargs='+',default=['course','summit','finish','portrait','tour'])
args.add_argument('--draft',action='store_true')
args.add_argument('--export-only',action='store_true')
args=args.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
root=args.out.resolve()
kit=root/'Models'/'Windpost'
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
S.cycles.samples=3 if args.draft else 10;S.cycles.use_denoising=False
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
def rgb(k):
    a=pal[k];return tuple(int(a[i:i+2],16)/255.0 for i in (0,2,4))
def collection(name):
    col=bpy.data.collections.new(name);S.collection.children.link(col);return col
source=collection('01 Windpost | editable metre-scale pieces')
installed=collection('02 Windpost | OBJ readback')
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
    lines=['# Windpost Reach | original SparkEngine PlatformerKit art','mtllib '+tag+'.mtl','o '+tag]
    lines+=['v '+fmt([a/b for a,b in zip(p,scale)]) for p in points]
    lines+=['vt '+fmt(p) for p in uv]; lines+=['vn '+fmt(p) for p in ns]
    mtl=['# Windpost Reach | solid faceted diffuse palette']
    for k,tri in sorted(groups.items()):
        lines+=['usemtl Wp_'+k]+tri
        mtl+=['','newmtl Wp_'+k,'Kd '+fmt(rgb(k)),'Ks 0.15 0.15 0.15','Ns 28','d 1','illum 2']
    for ext,content in [('obj',lines),('mtl',mtl)]:
        (kit/(tag+'.'+ext)).write_bytes(('\n'.join(content)+'\n').encode('ascii'))
    assets[tag]=dict(scale=list(scale),count=len(points),triangles=len(mesh.polygons),materials=keys,
                     lo=lo,hi=hi,uv=len(uv),normals=len(ns))
    # Keep an editable copy in Blender's Z-up modelling frame.
    ob.data.transform(Matrix(((1,0,0,0),(0,0,1,0),(0,1,0,0),(0,0,0,1))))
    ob.data.flip_normals();ob.data.update()
    print('Export',tag,len(points),len(mesh.polygons),len(keys),flush=True)

# Pip, a wind-mail courier with a saddle satchel, flying scarf, pilot goggles and a ringed tail.
# The hip is at y=-.345. The two boot pivots stay attached through the run cycle.
begin('pip',(.8,1.6,.8))
def pip_tail():
    path=[(-.13,-.28,.12),(-.37,-.34,.15),(-.57,-.29,.13),(-.74,-.19,.11),(-.86,-.055,.09),(-.94,.074,.065),(-.96,.19,.04)]
    for i,(a,b) in enumerate(zip(path,path[1:])):
        tube(a,b,.115 if i else .06,['brick','ginger','brick','ginger','brick','oat'][i],10,.115 if i<5 else .07)
        egg(b,(.114,.114,.116) if i<5 else (.07,.07,.071),['brick','ginger','brick','ginger','brick','oat'][i],8,4)
pip_tail()
def pip_jacket():
    egg((0,-.30,0),(.216,.134,.207),'ink')
    egg((.01,-.12,0),(.256,.28,.235),'blue')
    stalk(0,-.26,0,.237,.077,'bark')
    box(.08,-.26,-.227,.1,.087,.056,'honey',.016)
    box(-.227,-.116,-.042,.24,.38,.38,'bark',.045)
    box(-.22,-.075,-.055,.235,.263,.39,'brass',.03)
    box(-.213,-.036,-.07,.22,.151,.398,'honey',.024)
    box(-.23,-.067,-.276,.053,.14,.024,'bark',.01)
    disk(-.23,-.105,-.295,.022,.01,'pale')
pip_jacket()
for sign in (-1,1):
    elbow=(.14 if sign>0 else -.075,-.18,.29*sign)
    tube((0,-.018,.183*sign),elbow,.09,'glass',10,.079)
    tube(elbow,(elbow[0]+.075,-.225,.296*sign),.085,'oat',10)
    egg((elbow[0]+.105,-.24,.296*sign),(.108,.105,.092),'bark')
    egg((elbow[0]+.139,-.208,.326*sign),(.056,.057,.043),'brass',8,5)
# Trailing scarf and turquoise neck roll
def pip_scarf():
    panel([(-.1,.064),(-.42,.175),(-.62,.15),(-.78,.25),(-.73,.105),(-.84,.044),(-.55,-.003),(-.37,.045),(-.16,-.044)],-.07,.06,'glass')
    panel([(-.56,.106),(-.72,.183),(-.71,.133),(-.56,.069)],-.108,.018,'ice')
pip_scarf()
def pip_collar():
    egg((0,.043,0),(.31,.104,.3),'teal')
    egg((.023,.084,0),(.3,.078,.296),'glass')
    star(.12,.05,-.287,.065,'oat')
pip_collar()
# Three-quarter face. Both eyes read from the side camera.
def pip_face():
    egg((.02,.345,0),(.398,.337,.345),'ginger',18,10)
    for side in (-1,1):
        ex=.023+side*.262
        def ear(height,width,z,mat):
            panel([(ex-side*width,.525),(ex+side*.026,height),(ex+side*width,.55)],z,.084,mat)
        ear(.798,.146,-.024,'bark')
        ear(.747,.113,-.075,'oat')
        ear(.69,.075,-.094,'brick')
        egg((.074+side*.228,.218,-.158),(.171,.149,.142),'cream')
        egg((.099+side*.145,.323,-.283),(.128,.132,.065),'brick',12,7,-side*.24)
        egg((.127+side*.139,.319,-.338),(.048,.074,.043),'ink',12,8)
        egg((.143+side*.139,.348,-.372),(.015,.021,.011),'snow',8,4)
        egg((.09+side*.151,.425,-.299),(.086,.033,.032),'cream',10,5,-side*.28)
    egg((.112,.208,-.296),(.198,.119,.085),'cream')
    egg((.17,.247,-.372),(.066,.045,.04),'ink')
    tube((.16,.18,-.377),(.218,.192,-.367),.009,'brick',6)
    egg((.013,.515,0),(.387,.094,.336),'bark')
    for side in (-1,1):
        u=.078+.153*side
        disk(u,.548,-.258,.139,.074,'bark')
        ring(u,.548,-.31,.134,.1,.05,'honey')
        disk(u,.548,-.324,.104,.026,'blue')
        disk(u,.55,-.339,.085,.013,'teal')
        tube((u-.044,.535,-.353),(u+.024,.601,-.353),.014,'ice',6)
    box(.077,.546,-.29,.118,.05,.048,'brass',.015)
pip_face()
finish()
begin('boot')
tube((0,0,0),(0,-.26,0),.104,'navy',10,.087)
stalk(0,-.195,0,.11,.075,'cream')
stalk(0,-.271,0,.118,.117,'red')
box(.03,-.351,0,.306,.154,.219,'brick',.037)
box(.10,-.361,0,.203,.112,.225,'ginger',.04)
box(.041,-.422,0,.32,.066,.229,'ink',.023)
for z in (-.113,.113):disk(.01,-.3,z,.038,.024,'honey',10)
finish()
# Platform anchor, centered on the top and bottom planes used for collision.
begin('windway',(5,.5,3))
box(0,-.064,0,4.91,.37,2.86,'navy',.094)
box(0,-.041,-1.447,4.67,.255,.07,'blue',.082)
for z in (-1.486,1.446):
    box(0,-.139,z,4.35,.029,.024,'brass')
    box(0,.045,z,4.54,.022,.024,'glass')
    for x in (-2.17,-1.82,-1.47,1.47,1.82,2.17):
        disk(x,-.045,z,.058,.02,'ink',8)
        disk(x,-.045,z-.013,.025,.02,'oat',8)
    for x in (-.43,0,.43): zig(x,-.04,z-.023,.13,'sun' if x==0 else 'honey')
for x in (-2.35,2.35):
    box(x,-.032,0,.20,.332,2.987,'brass',.045)
    box(x,-.032,-1.498,.123,.181,.015,'cream',.02)
box(0,.132,0,5,.12,3,'moss',.052)
for i in range(12):
    x=-2.5+(i+.5)*(5/12)
    box(x,.207,0,.414,.086,2.985,'grass' if i%3 else 'jade',.018)
    box(x,.196,-1.494,.391,.057,.015,'lime')
# Keep the front fascia out of the lower pickup's line of sight. Gameplay
# tests XY extents only. The collision top and full ledge width are unchanged.
for v in verts:v.z=v.z*.5+.33
finish()
begin('sunseal',(.35,.35,.35))
disk(0,0,0,.253,.119,'brass',20)
for s in [-1,1]:
    disk(0,0,.064*s,.24,.026,'honey',20)
    ring(0,0,.081*s,.24,.206,.041,'sun',20)
    disk(0,0,.09*s,.194,.018,'ginger',20)
    star(0,0,.111*s,.173,'cream')
    star(0,0,.122*s,.084,'sun')
for i in range(10):
    a=i*tau/10
    stalk(.25*cos(a),.25*sin(a),0,.018,.037,'oat',6)
# Hang the medal 21 cm below its trigger pivot to clear the overhead ledge.
for v in verts:v.y-=.21
finish()
begin('thorns',(2,.5,3))
box(0,-.169,0,1.996,.145,2.98,'ink',.057)
for i in range(8):
    x=-.875+i*.25
    panel([(x-.14,-.22),(x+.003,-.22),(x+.133,-.112),(x-.01,-.112)],-1.497,.008,'honey')
for z in (-.95,0,.95):
    for i in range(5):
        x=-.8+i*.4
        stalk(x,-.098,z,.20,.065,'berry',8,.177)
        stalk(x,.031,z,.172,.224,'hazard',8,.065)
        stalk(x,.194,z,.069,.111,'oat',8,.006)
finish()
begin('beacon',(.4,2,.4))
for y,r,h,k in [(-.668,.265,.18,'navy'),(-.555,.212,.051,'brass'),(-.059,.077,.99,'bark'),(.04,.095,.105,'glass'),(.294,.1,.085,'honey')]:
    stalk(0,y,0,r,h,k)
stalk(0,.362,0,.122,.13,'brass',8,.213)
stalk(0,.564,0,.196,.28,'ice',8,.172)
stalk(0,.74,0,.277,.085,'moss',10,.222)
stalk(0,.823,0,.239,.127,'glass',10,.062)
egg((0,.92,0),(.071,.079,.071),'oat',10,5)
for i in range(6):
    x=.181*cos(tau*i/6);z=.181*sin(tau*i/6)
    stalk(x,.559,z,.024,.32,'navy',6)
finish()
begin('sun_arch',(.5,4,3))
# The opening faces the side camera, arching clear of the runner.
for s in (-1,1):
    x=s*1.00
    box(x,-1.78,.64,.55,.45,.65,'navy',.06)
    box(x,-.42,.64,.324,2.78,.45,'teal',.045)
    box(x,-.43,.39,.142,2.49,.065,'navy')
    for y in (-1.49,.88):
        box(x,y,.64,.447,.17,.567,'honey',.036)
    for y in (-1,-.59,-.18,.23,.64):star(x,y,.345,.105,'ice')
    panel([(x-.18,.95),(x+.18,.95),(x+.128,1.58),(x,1.805),(x-.13,1.56)],.65,.46,'blue')
    disk(x,1.232,.398,.123,.035,'cream')
    panel([(x-.146,1.185),(x+.146,1.185),(x+.14,.356),(x,.52),(x-.14,.356)],.326,.045,'red')
    star(x,.953,.29,.13,'oat')
for y,w,k,h in [(.98,2.87,'navy',.125),(1.1,2.78,'copper',.133),(1.25,2.72,'red',.176),(1.368,2.96,'honey',.087)]:
    box(0,y,.702,w,h,.453,k,.03)
for x in (-.59,.59):
    disk(x,1.225,.386,.127,.061,'navy')
    star(x,1.225,.342,.092,'ice')
disk(0,1.29,.48,.504,.239,'blue',24)
ring(0,1.29,.323,.48,.405,.093,'honey',24)
star(0,1.29,.268,.36,'sun')
for i in range(9):
    a=pi*i/8
    tube((.476*cos(a),1.29+.476*sin(a),.52),(.661*cos(a),1.29+.661*sin(a),.52),.064,'oat',6,.011)
finish()
# The ground top is y=.05 and extends from x=-25 through x=25.
begin('promenade',(50,.1,50))
box(0,-4.121,0,50,7.69,3.24,'navy',.075)
box(0,-.126,0,50,.231,3.444,'teal',.051)
box(0,-.075,-1.726,50,.037,.035,'lime')
box(0,-.283,-1.698,50,.066,.075,'brass')
for i in range(50):
    x=-24.5+i
    box(x,-.004,0,.996,.108,3.484,'grass' if i%4 else 'jade',.035)
    box(x,.003,-1.749,.969,.062,.019,'lime')
    # Alternating riveted stonework below the lip.
    for j in range(3):
        y=-.68-j*.72
        box(x,y,-1.618,.948,.676,.081,['blue','navy','blue','denim','blue'][((i*13+j*7)//2)%5],.096)
        if j==0 and i%3==0:
            box(x,y,-1.7,.46,.46,.094,'teal',.125)
            disk(x,y,-1.764,.141,.053,'navy',10)
            disk(x,y,-1.797,.095,.031,'glass',10)
    if i%3==1:
        box(x,-2.54,-1.69,.22,4.45,.232,'blue',.064)
        box(x,-.521,-1.803,.452,.361,.063,'navy',.088)
        disk(x,-.521,-1.854,.081,.065,'honey',8)
    if i%5==2:
        for j in range(3):
            h=.55+.273*((i+j*3)%5)
            panel([(x-.16+j*.18,-.124),(x+.076+j*.18,-.124),(x-.06+j*.18,-h)],-1.874,.09,'moss' if j!=1 else 'jade')
    if i%6==2:
        # Dark wooden rear fence and copper rails; unobtrusive visual contact cues.
        for a in range(3):
            post=x-1+a
            stalk(post,.339,1.41,.074,.58,'bark',7)
            stalk(post,.625,1.41,.098,.063,'brass',7)
        box(x,.434,1.48,2.28,.091,.08,'copper')
    if i%2:
        for j in range(3):
            h=.16+.038*((i+j)%4)
            panel([(x-.29+j*.13,.03),(x-.16+j*.13,.02),(x-.30+j*.22,h)],1.18,.1,'grass' if j%2 else 'lime')
finish()
def pine(x,y,z,h,k='fir',b='teal'):
    stalk(x,y+h*.25,z,.041*h,h*.52,'bark',6)
    for i in range(3):
        stalk(x,y+h*(.389+i*.191),z,(.262-i*.047)*h,.438*h,k if i==0 else b,7,.012*h)
def cloud(x,y,z,w):
    for i in range(5):
        egg((x+w*(i-2)*.172,y+w*(.068 if i==2 else 0),z),(.177*w,[.041,.079,.116,.07,.038][i]*w,.059*w),
            'pale' if i in (0,1) else 'cream',9,5)
def peak(x,y,z,r,k,c):
    panel([(x-r*1.48,-19),(x-r,y-r*.87),(x-.28*r,y-.194*r),(x,y),(x+.37*r,y-.26*r),(x+r,y-.852*r),(x+1.44*r,-19)],z,.48,k)
    panel([(x,y),(x+.33*r,y-.26*r),(x+.982*r,y-.85*r),(x+.28*r,y-.79*r)],z-.285,.049,c)
    panel([(x-r*.443,y-r*.351),(x-.28*r,y-.194*r),(x,y),(x+.363*r,y-.271*r),(x+.178*r,y-.222*r),(x+.166*r,y-.331*r),(x-.014*r,y-.18*r),(x-.169*r,y-.288*r),(x-.229*r,y-.243*r)],z-.337,.06,'glacier')
begin('dawn')
# Narrow color bands along the horizon, constant sky above and below.
for i in range(36):
    def lerp(a,b,t):return [round((1-t)*x+t*y) for x,y in zip(a,b)]
    low=(252,168,128);mid=(235,143,122);high=(70,162,216)
    color=lerp(low,mid,i/4) if i<=4 else lerp(mid,high,min((i-4)/31,1))
    pal['dawn%02d'%i]=''.join('%02x'%x for x in color)
    box(0,-1+.8125*i,49,186,.8125,.24,'dawn%02d'%i)
box(0,-18.90625,49,186,35,.24,'dawn00')
box(0,47.84375,49,186,40,.24,'dawn35')
disk(9,14.7,44,4.55,.31,'pale',48)
disk(9,14.7,43.8,3.997,.31,'sun',48)
ring(9,14.7,43.5,4.82,4.72,.14,'cream',48)
for i in range(8):cloud(-46+15*i,11+(i*7)%9,40-i*.1,7+2*(i%3))
for i in range(13):peak(-56+i*9,6+(i*7)%9,37-i*.51,9.5+(i%3),'back','mid')
for i in range(9):peak(-38+i*10,3+(i*5)%6,27-i*.55,8.53,'mid','dusk')
for i in range(8):cloud(-43+i*13,3.2+(i*7)%5,21-i*.23,9.8)
finish()
begin('viaduct')
# Receding masonry aqueduct and alpine forest behind the jumping plane.
box(0,-8.595,.9,110,14.74,2.94,'bluepine')
# A grass berm and scattered river stones hide the bottoms of the trees.
for i in range(47):
    x=-46+i*2
    egg((x,-1.61,-.54),(1.56,.45+(i*3%5)*.065,.57),'pine' if i%3 else 'near',8,5)
    egg((x-.35,-2.27,-.592),(.741,.21,.285),'near',8,4)
# A strip of reflective water ties the bridge piers together in the high jump.
box(0,-10.226,-.635,110,14.81,.07,'teal')
for i in range(125):
    box(-37+i*.58,-3.06-((i*13)%41)*.148,-.682,1.476 if i%4 else .72,.041,.018,'back' if i%3 else 'glacier')
for i in range(69):
    pine(-45+i*1.32,-1.88,.08+(i%3)*.021,1.66+((i*23)%13)*.26,'pine','bluepine' if i%3 else 'near')
for i in range(14):
    x=-42+i*6
    box(x,-2.27,-.82,1.135,10,.98,'dusk',.193)
    box(x,1.01,-.824,1.583,.55,1.046,'rust',.11)
    box(x,2.449,-.83,6,.52,1.07,'rust')
    box(x,2.754,-.835,6,.145,1.138,'clay')
    for j in range(4):box(x-2.25+j*1.5,3.043,-.85,.11,.59,.24,'dusk')
    box(x,3.309,-.852,6,.127,.268,'rust')
    points=[(x+3+2.55*cos(pi*j/10),-.336+2.623*sin(pi*j/10)) for j in range(11)]
    for j in range(10):
        x1,y1=points[j];x2,y2=points[j+1]
        panel([(x1,y1),(x2,y2),(x2,2.47),(x1,2.47)],-.812,.965,'dusk')
        tube((x1,y1,-1.335),(x2,y2,-1.335),.133,'stone',6)
finish()
begin('windmill')
def mill_tower():
    stalk(0,-9.75,0,2.15,10.32,'dusk',12,1.88)
    stalk(0,-4.831,0,1.935,.584,'stone',12)
    stalk(0,0,0,1.77,10,'rust',12,1.151)
    for i in range(4):
        y=-1+i*1.406
        stalk(0,y,0,1.61-i*.078,.182,'dusk',12)
        for x in (-.62,.62):
            box(x,y+.594,-1.39,.395,.543,.214,'back',.135)
    stalk(0,4.1,0,1.715,.41,'dusk')
    stalk(0,4.689,0,1.135,1,'pale',12)
    stalk(0,5.791,0,1.635,1.501,'rose',12,.14)
    stalk(0,6.75,0,.081,.7,'dusk')
    panel([(0,7.12),(1.245,6.984),(0,6.691)],0,.067,'oat')
    disk(0,4.114,-1.791,.642,.823,'rust')
    disk(0,4.114,-2.361,.388,.42,'oat')
mill_tower()
def mill_sails():
    for i in range(4):
        a=.44+i*pi/2
        def p(s,t,z=-2.03):return (s*cos(a)-t*sin(a),4.114+s*sin(a)+t*cos(a),z)
        tube(p(0,0),p(3.737,0),.085,'rust',6)
        sail=[p(.798,0),p(3.712,0),p(3.579,.939),p(1.626,.795)]
        panel([(q[0],q[1]) for q in sail],-2.01,.059,'pale')
        for l in [1.8,2.42,3.054,3.61]:tube(p(l,0,-2.06),p(l,.91,-2.06),.047,'oat',6)
mill_sails()
finish()
begin('islet')
stalk(0,-.842,0,.54,1.364,'dusk',10,1.816)
stalk(0,-.141,0,1.813,.35,'moss',10,1.95)
stalk(0,.036,0,1.95,.158,'grass',10,1.836)
for i in range(7):
    x=-1.51+.486*i
    pine(x,.08,(i%2)*.426-.284,1.144+(i*13)%7*.357,'fir','teal')
    h=.661+(i*11%4)*.29
    panel([(x-.125,-.09),(x+.065,-.09),(x,-h)],-sqrt(1.894**2-x*x),.093,'moss')
finish()
begin('balloon')
# Alternating gores and a suspended delivery basket.
profile=[(-1.017,.287),(-.775,.54),(-.361,.869),(.135,1),(.559,.937),(.994,.7),(1.209,.225)]
for i in range(12):
    a=tau*i/12
    for j in range(len(profile)-1):
        y,r=profile[j];y2,r2=profile[j+1]
        def b(p,w,a):return (w*cos(a),p,w*sin(a))
        p=[b(y,r,a),b(y,r,a+tau/12),b(y2,r2,a+tau/12),b(y2,r2,a)]
        inner=[(x*.947,y,z*.947) for x,y,z in p]
        chunk(p+inner,[(0,1,2,3),(7,6,5,4),(0,1,5,4),(2,3,7,6),(0,3,7,4),(1,2,6,5)],
              'honey' if j==1 else ('red' if i%2 else 'cream'))
stalk(0,1.222,0,.261,.092,'brass',12,.1)
stalk(0,-1.021,0,.297,.099,'bark',12)
for i in (-1,1):
    tube((i*.35,-.904,0),(i*.179,-1.653,0),.031,'bark',6)
stalk(0,-1.678,0,.197,.317,'brass',8,.254)
stalk(0,-1.51,0,.299,.072,'honey',8)
finish()

# Cloudrail. Both directions are baked with outward winding. The authored
# controller is planar, so turning must never rotate the face away from the lens.
def handed(name, draw, pivot=(0,0,0)):
    for direction, suffix in ((1,''),(-1,'_west')):
        begin(name+suffix)
        draw()
        for vertex in verts:
            vertex -= Vector(pivot)
            vertex.x *= direction
        finish()

def pilot():
    pip_face()
    # Airmail cap with a winged enamel postmark.
    egg((-.046,.655,.014),(.307,.153,.286),'blue',14,7,-.13)
    egg((.057,.668,-.143),(.346,.047,.141),'teal',12,5,.035)
    egg((.061,.675,-.165),(.354,.025,.145),'glass',14,4,.035)
    disk(-.093,.719,-.249,.084,.029,'honey',12)
    disk(-.093,.719,-.271,.064,.031,'blue',12)
    star(-.093,.719,-.291,.052,'sun')
    for j in range(3):
        x=-.142+j*.021
        y=.762-.034*j
        panel([(x,y),(x-.156,.802-.039*j),(x-.118,.759-.039*j),(x-.008,y-.023)],-.233,.035,'oat')

def mailcoat():
    pip_jacket()
    pip_collar()
    box(-.247,-.063,-.30,.274,.183,.066,'red',.032)
    box(-.247,-.059,-.343,.231,.142,.033,'snow',.008)
    for s in (-1,1):
        tube((-.247+.106*s,.004,-.364),(-.247,-.079,-.364),.012,'brass',5)
    disk(-.247,-.077,-.379,.028,.021,'rose',9)
    for i in range(3):
        box(.105,-.059-.063*i,-.232,.044,.022,.029,'oat',.006)

def scarf():
    pip_scarf()
    panel([(-.135,.063),(-.488,-.019),(-.88,.061),(-.69,-.126),(-.403,-.125),
           (-.184,-.049)],.037,.045,'red')
    for i in range(2):
        x=-.62-i*.043
        tube((x,-.119,.006),(x-.017,.012,.006),.012,'honey',6)

def paw():
    egg((0,0,0),(.113,.116,.107),'teal',10,6)
    tube((0,0,0),(0,-.187,0),.096,'glass',10,.084)
    stalk(0,-.142,0,.101,.05,'cream',10)
    stalk(0,-.193,0,.109,.049,'honey',10)
    egg((.013,-.263,0),(.104,.109,.099),'bark')
    egg((.076,-.239,-.04),(.061,.063,.061),'brass',8,5)
    disk(0,-.258,-.087,.044,.033,'copper',10)

handed('pip_mask',pilot,(0,.07,0))
handed('pip_coat',mailcoat)
handed('pip_brush',pip_tail,(-.13,-.28,.12))
handed('pip_ribbon',scarf,(-.105,.056,-.07))
handed('pip_paw',paw)

# Folding glider deployed on the second jump. Star flare tracks a collected seal.
begin('wings')
for sign in (-1,1):
    for i in range(3):
        x=sign*(.04+i*.006)
        y=.103-i*.157
        panel([(x+sign*u,y+v) for u,v in ((0,.035),(.473,.182),(.966-.067*i,.52-.061*i),
                                           (.784-.067*i,.103),(.472,-.034),(0,-.063))],
              .035*i,.071,('oat','ice','glass')[i])
        tube((x,y+.052,.035*i),(x+sign*.483,y+.188,.035*i),.023,'honey',6)
disk(0,.016,.027,.133,.11,'blue')
star(0,.016,-.039,.113,'sun')
finish()
begin('burst')
for i in range(8):
    a=i*tau/8+.11
    x,y=.652*cos(a),.47*sin(a)
    star(x,y,-.009*i,.131 if i%2==0 else .1,'sun' if i%2 else 'ice')
    tube((.55*x,.55*y,0),(.84*x,.84*y,0),.037,'oat',5,.008)
finish()
begin('stamp')
disk(0,0,0,.182,.104,'bark')
ring(0,0,-.063,.164,.122,.043,'honey')
disk(0,0,-.089,.124,.047,'red')
star(0,0,-.129,.117,'sun',5)
finish()
begin('rosette')
ring(0,0,0,.52,.486,.04,'ice',24)
for i in range(8):
    a=i*tau/8
    star(.515*cos(a),.515*sin(a),-.037,.103,'cream')
finish()

begin('millhouse')
mill_tower()
for s in [-1,1]:
    for j in range(3):
        x,y=.63*s,-.39+j*1.404
        box(x,y,-1.519,.389,.522,.069,'blue',.067)
        box(x,y,-1.561,.288,.403,.045,'oat',.039)
        box(x,y,-1.597,.051,.416,.041,'copper')
        box(x,y,-1.606,.304,.046,.031,'copper')
for q in [-1,1]:
    tube((q*1.55,3.96,-.6),(q*1.55,4.626,-.6),.061,'honey',7)
box(0,3.941,-1.365,3.423,.134,.427,'bark',.051)
box(0,4.361,-1.54,3.321,.068,.087,'cream')
for j in range(9):
    box(-1.58+.395*j,4.156,-1.54,.047,.424,.072,'cream')
finish()
begin('millwheel')
mill_sails()
for v in verts:
    v.y-=4.114
    v.z+=2.03
for j in range(4):
    a=.44+j*pi/2
    def at(u,v):
        return (u*cos(a)-v*sin(a),u*sin(a)+v*cos(a))
    panel([at(u,v) for u,v in [(3.13,.033),(3.58,.049),(3.529,.895),(3.094,.819)]],-.111,.032,'rose')
finish()

# Viaduct mail train. Bodies and wheel flanges rest on the top chord at y=2.8265.
begin('express')
for cab in range(3):
    x=-cab*3.26
    box(x,.406,0,3.19,.204,.833,'navy',.065)
    box(x,.535,0,3.044,.113,.92,'copper',.039)
    box(x,.581,-.49,3.02,.095,.033,'oat')
    for ox in (-1.136,-.734,.734,1.136):
        disk(x+ox,.237,-.389,.236,.199,'ink',12)
        disk(x+ox,.237,-.496,.172,.042,'copper',12)
        disk(x+ox,.237,-.526,.092,.033,'oat',8)
    if cab:
        box(x,1.113,0,3.03,1.036,.794,'brick',.101)
        box(x,1.111,-.403,2.95,.719,.054,'pale',.066)
        for i in range(5):
            xx=x-1.101+i*.55
            box(xx,1.146,-.451,.427,.496,.076,'blue',.061)
            box(xx,1.146,-.509,.343,.408,.049,'teal',.032)
            box(xx,1.127,-.541,.354,.043,.017,'ice')
        box(x,1.702,0,3.119,.259,1.052,'dusk',.1)
        box(x,1.557,-.541,3.119,.067,.049,'brass')
        for i in range(2):
            box(x-1.012+i*1.907,1.863,0,.644,.071,.514,'stone')
box(-.89,1.143,0,1.278,1.226,.88,'red',.067)
for j in range(2):
    box(-1.213+.548*j,1.287,-.451,.449,.643,.047,'pale',.053)
    box(-1.213+.548*j,1.287,-.484,.329,.515,.042,'blue',.062)
box(-.89,1.854,0,1.501,.264,1.109,'blue',.093)
box(-.89,1.769,-.57,1.432,.083,.051,'honey')
tube((-.365,.971,0),(1.249,.971,0),.431,'teal',12)
for x in [-.18,.276,.80,1.184]:
    tube((x-.042,.971,0),(x+.042,.971,0),.449,'honey',12)
stalk(.861,1.652,0,.176,.627,'blue',10,.272)
stalk(.861,1.931,0,.292,.158,'copper',12)
stalk(.04,1.414,0,.154,.252,'brass',10,.072)
disk(1.277,1.197,-.359,.217,.176,'brass',12)
disk(1.277,1.197,-.46,.149,.045,'sun',12)
panel([(1.34,.565),(1.799,.192),(1.16,.168)],0,.843,'brick')
star(-.946,.768,-.477,.147,'sun')
finish()
begin('steam')
for x,y,r in [(0,0,.236),(-.304,.123,.276),(.127,.148,.211),(-.115,.267,.214)]:
    egg((x,y,0),(r,r*.81,r*.88),'pale',9,4)
finish()

# The wrong side of the fence is backdrop, with a depot on the west islet and
# a short row of swaying bunting. Post flowers are below the playable edge.
begin('depot')
for i in range(2):
    x=-1.182+i*.611
    box(x,.449,0,.771,.891,.731,'clay',.064)
    box(x,.417,-.383,.628,.744,.078,'cream',.023)
    box(x,.367,-.449,.381,.649,.063,'bark',.072)
    box(x,.421,-.492,.304,.427,.032,'teal',.045)
    box(x,.421,-.517,.028,.439,.029,'brass')
    box(x,.421,-.518,.31,.033,.029,'brass')
    panel([(x-.413,.884),(x,.884+.413),(x+.413,.884)],0,.892,'berry')
    tube((x-.469,.851,-.49),(x,1.332,-.49),.075,'rose',5)
    tube((x+.469,.851,-.49),(x,1.332,-.49),.075,'red',5)
    star(x,1.009,-.469,.093,'oat')
box(-.877,.78,-.439,1.499,.146,.257,'red',.041)
for i in range(5):
    box(-1.413+i*.274,.754,-.578,.147,.148,.053,'cream',.04)
stalk(-1.647,.87,-.143,.048,1.734,'brass')
panel([(-1.65,1.726),(-2.49,1.649),(-2.17,1.483),(-2.449,1.321),(-1.65,1.24)],-.141,.056,'red')
star(-1.974,1.484,-.182,.143,'oat')
finish()

begin('border')
for x0 in [-5.24,-2.6,1.51,4.728,11.865,15.313,19.927,22.81]:
    box(x0,-.182,-1.894,1.597,.354,.328,'bark',.088)
    box(x0,-.142,-2.049,1.533,.242,.089,'copper',.063)
    box(x0,-.019,-2.017,1.693,.078,.227,'oat',.033)
    for i in range(7):
        x=x0-.667+i*.221
        h=.093+(i*17%5)*.033
        for sign in [-1,1]:
            panel([(x-.034,.003),(x+.174*sign,.146+.03*(i%2)),(x+.061,.023)],
                  -1.881,.093,'moss' if sign<0 else 'jade')
        stalk(x,h*.42,-1.961,.014,h*.9,'fir',5)
        disk(x,h,-1.96,.078,.059,['red','oat','rose','sun'][i%4],7)
        disk(x,h,-2.003,.033,.044,'cream',6)
        if i%2==0:
            panel([(x-.168,-.044),(x+.063,-.428),(x+.104,-.169)],-2.13,.053,'moss')
for x in [-2.973,15.83,21.179]:
    stalk(x,.933,1.893,.075,1.751,'bark',7)
    stalk(x,1.109,1.893,.104,.232,'brass')
    box(x,1.741,1.893,.624,.523,.134,'brick',.054)
    box(x,1.741,1.821,.539,.452,.057,'pale',.032)
    for s in [-1,1]:
        tube((x+.25*s,1.92,1.771),(x,1.667,1.771),.043,'red',6)
    box(x,2.041,1.893,.734,.122,.336,'teal',.035)
    star(x,2.207,1.883,.159,'honey')
# Hazard has no new collision. Low, forward chevrons echo the authored extents.
for s in [-1,1]:
    for j in range(3):
        zig(9+s*(.18+.281*j),-.15,-1.875,.159,'honey')
finish()

# Small winged ticket in the camera plane. Left plate holds the status sprite.
begin('ticket')
box(0,0,0,3.59,1.003,.061,'navy',.207)
box(0,0,-.044,3.515,.931,.047,'teal',.186)
box(0,0,-.088,3.394,.83,.041,'ink',.159)
for x in [-.437,.238,.913]:
    disk(x,.05,-.135,.277,.041,'blue')
    ring(x,.05,-.171,.273,.206,.032,'brass')
for x in [-.09,.454]:
    for j in range(2):
        box(x,-.297-j*.018,-.145,.433,.036,.031,'denim')
disk(-1.201,0,-.124,.51,.066,'brass',16)
disk(-1.201,0,-.173,.429,.052,'navy',16)
for j in range(3):
    panel([(1.232,-.119-j*.084),(1.985-j*.088,.452-j*.152),
           (1.684-j*.062,.04-j*.113),(1.269,-.226-j*.087)],-.176,.065,'oat' if j%2==0 else 'honey')
finish()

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
        light=vec('ADD',vec('ADD',diffuse,facing),(.312,.30,.276))
        color=vec('MULTIPLY',light,rgb)
    else:color=(*rgb,1)
    node('ShaderNodeOutputMaterial',node('ShaderNodeEmission',color))
    return m

# Restrained entity tints give plain-color loaders a fallback. Model Kd remains
# the detailed paint. Apply those same multipliers to the CPU placement proof.
tints={
    'pip':(1,.89,.82),'boot':(1,.89,.82),'promenade':(.8,1,.94),'sunseal':(1,.93,.68),
    'windway':(.8,1,.94),'thorns':(1,.63,.61),'sun_arch':(1,.94,.78),'beacon':(.81,.99,1),
    'dawn':(.92,.97,1),'viaduct':(.85,.89,.99),'windmill':(1,.89,.93),
    'balloon':(1,.93,.86),'islet':(.81,.97,.96)}
for key in assets:
    tints.setdefault(key, (1, 1, 1))
(root/'tints.json').write_bytes((json.dumps(tints,indent=2)+'\n').encode())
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
presentation=collection('03 Windpost | course placement')
def place(key,x,y,z,scale=None,yaw=0,roll=0):
    ob=readback[key].copy();presentation.objects.link(ob);ob.hide_render=False
    ob.location=(x,z,y)
    ss=scale or assets[key]['scale']
    ob.scale=(ss[0],ss[2],ss[1])
    ob.rotation_euler=(Matrix.Rotation(-math.radians(yaw),3,'Z')@Matrix.Rotation(-math.radians(roll),3,'Y')).to_euler()
    return ob
def show(x,y,stride=0):
    place('pip_coat',x,y,0)
    place('pip_mask',x,y+.07,0,roll=3 if stride else 0)
    place('pip_brush',x-.13,y-.28,.12,roll=26 if stride else -9)
    place('pip_ribbon',x-.105,y+.056,-.07,roll=15 if stride else -6)
    for side in [-1,1]:
        place('pip_paw',x,y-.02,.275*side,roll=side*(85 if stride else 16))
    if stride:place('wings',x-.18,y+.12,.23)
    for sign in (-1,1):place('boot',x+sign*.101,y-.345,sign*.118,roll=sign*stride)
def cam(loc,aim,fov):
    x,y,z=loc;u,v,w=aim
    C.location=Vector((x,z,y))
    C.rotation_euler=(Vector((u,w,v))-C.location).to_track_quat('-Z','Y').to_euler()
    C.data.sensor_fit='VERTICAL';C.data.lens=C.data.sensor_height/(2*math.tan(math.radians(fov)*.5))
bpy.ops.object.camera_add();C=bpy.context.object;S.camera=C
C.data.sensor_height=24;C.data.clip_end=240
poses={
 12:('dawn',(6,0,0),(1,1,1)), 13:('viaduct',(6,0,13),(1,1,1)),14:('windmill',(12.95,2.1,9.5),(.89,.89,.89)),
 15:('boot',(-.101,.655,-.118),(1,1,1)),16:('boot',(.101,.655,.118),(1,1,1)),
 17:('balloon',(-4.5,6.4,5.82),(1.2,1.2,1.2)),18:('islet',(1.352,4.093,6.302),(1,1,1)),
 19:('balloon',(23.4,6.953,8.251),(1.45,1.45,1.45)),20:('islet',(26.421,1.832,5.437),(1.569,1.569,1.569))}
(root/'placements.json').write_bytes((json.dumps(poses,indent=2)+'\n').encode())
for i,(key,pt,sc) in poses.items():
    if i not in (14,15,16): place(key,*pt,scale=sc)
place('promenade',0,0,0)
place('windway',5,1.5,0);place('windway',12,3.5,0,(4,.5,3))
place('beacon',12,4.5,0)
place('sun_arch',18,2,0)
place('thorns',9,.25,0)
place('millhouse',12.95,2.1,9.5,(.89,.89,.89))
place('millwheel',12.95,2.1+4.114*.89,9.5-2.03*.89,(.89,.89,.89),roll=14)
place('depot',1.64,4.146,5.37)
place('border',0,0,0)
place('express',10.751,2.8265,12.334)
for i in range(4):
    s=.557+i*.352
    place('steam',11.469-i*.69,5.17+i*.281,12.3,(s,s,s))
place('rosette',12,5.06,.381)

static=set(presentation.objects)
def render(shot):
    for ob in list(presentation.objects):
        if ob not in static:bpy.data.objects.remove(ob,do_unlink=True)
    w=1280 if args.draft else 1920
    S.render.resolution_x=w;S.render.resolution_y=int(w*9/16);S.render.resolution_percentage=100
    x,y=(0,.85)
    if shot=='summit':x,y=9.4,4.45
    if shot=='finish':x,y=17,.85
    if shot=='tour':
        place('windway',-6.8,.3,3.6,(3.1,.8,2))
        place('beacon',-6.8,1.27,3.6,(.65,1.5,.65))
    if shot=='tour2':
        place('windway',7.8,4.7,9.4,(3.6,.8,2.2))
        place('sunseal',7.8,6.30,9.4,(.8,.8,.8))
    if shot=='tour3':
        place('windway',21,.6,3.8,(3.6,.9,2.5))
        place('sun_arch',21,2.108,3.8,(.282,2.115,1.4))
    show(x,y,29 if shot=='summit' else 0)
    for i in range(3):
        place('stamp',18+(i-1)*.393,2.69,.193)
    if shot=='summit':place('burst',x,y-.69,-.22)
    for j,(a,b) in enumerate([(3,1),(6,2.5),(13,4.5)]):
        if a>x:place('sunseal',a,b,0,yaw=j*70)
    if shot=='portrait':cam((1.44,1.143,-3.994),(-.114,.93,0),29)
    elif shot=='tour':cam((-5.8819,2.2875,-2.1966),(-6.8,1.04,3.6),44)
    elif shot=='tour2':cam((6.8819,6.7225,3.6034),(7.8,5.475,9.4),44)
    elif shot=='tour3':cam((20.0819,2.6075,-1.9966),(21,1.36,3.8),44)
    elif shot=='hero':cam((6,4,-10),(6,1.8,0),55)
    else:
        focus=x+min(5.6,max(0,(18-x)*.65))
        cam((focus,y+3.08,-12.05),(focus,y+2.05,0),44)
    print('CPU preview',shot,flush=True)
    S.render.filepath=str(root/(('check-' if args.draft else '')+shot+'.png'))
    bpy.ops.render.render(write_still=True)
for shot in args.shots:render(shot)
if not args.draft:
    source.hide_viewport=True;installed.hide_viewport=True
    bpy.ops.wm.save_as_mainfile(filepath=str(root/'Windpost.blend'),compress=True)
