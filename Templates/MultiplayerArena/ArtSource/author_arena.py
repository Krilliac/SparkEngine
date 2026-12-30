"""Ion Court. Original rooftop arena, duelists and court equipment.
Run with Blender in background, two CPU threads. Coordinates in the builders are
Spark world metres, +X right, +Y up, camera looking along +Z. No external media.
"""
import bpy, bmesh, math, sys, argparse, collections, hashlib, json
from math import sin, cos, pi, tau, sqrt
from mathutils import Vector, Matrix
from pathlib import Path

args=argparse.ArgumentParser()
args.add_argument('--out',type=Path,default=Path(__file__).resolve().parent)
args.add_argument('--shots',nargs='+',default=['match','hero','wide','detail','duel','tour'])
args.add_argument('--draft',action='store_true')
args.add_argument('--export-only',action='store_true')
args=args.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
root=args.out.resolve()
kit=root/'Models'/'IonCourt'
kit.mkdir(exist_ok=True,parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
S=bpy.context.scene
S.unit_settings.system='METRIC'
S.render.engine='CYCLES'
S.cycles.device='CPU'
S.render.threads_mode='FIXED';S.render.threads=2
S.render.image_settings.file_format='PNG';S.render.film_transparent=False
S.render.image_settings.color_mode='RGB';S.render.image_settings.color_depth='8'
S.world=bpy.data.worlds.new('Dawn');S.world.color=(.25,.23,.48)
S.view_settings.view_transform='Raw';S.view_settings.look='None'
S.cycles.samples=3 if args.draft else 10;S.cycles.use_denoising=False
S.cycles.max_bounces=0;S.render.use_persistent_data=False
# These are diffuse coefficients for the engine's Basic path, which writes UNORM.
pal={
'ink':'070d1b','coal':'101729','iron':'202943','shadow':'0b142a','rubber':'080e20',
'edge':'7287a9','steel':'425377','chrome':'b8cee0','snow':'ecfbff','silver':'8fa6bd',
'deep':'063b57','blue':'057fc6','ice':'6effff','cyan':'00dcff','mint':'2df9c6','navy':'16467c',
'plum':'511442','wine':'801551','pink':'ff1972','rose':'f84dbc','petal':'ffbdd9','lilac':'ad68dc',
'amber':'ff942b','gold':'ffc450','lemon':'ffef98','signal':'ff4d38','tan':'ca7134',
'floor':'18253c','panel':'1d2e46','zone':'243650','line':'455874','dock':'141e34',
'sky':'584976','peach':'ff9984','haze':'d96988','dawn':'945787','cloud':'fca28d',
'tower':'2a2749','sill':'3e3760','twilight':'59416b','far':'975572','slate':'152043',
'led':'fef6c1','teal':'118b9c','lavender':'8f7baf','aqua':'0cbfcf','orchid':'c23783'
}
def rgb(k):
    a=pal[k];return tuple(int(a[i:i+2],16)/255.0 for i in (0,2,4))
def collection(name):
    col=bpy.data.collections.new(name);S.collection.children.link(col);return col
source=collection('01 IonCourt | editable metre-scale pieces')
installed=collection('02 IonCourt | OBJ readback')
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
    lines=['# Ion Court | original SparkEngine MultiplayerArena art','mtllib '+tag+'.mtl','o '+tag]
    lines+=['v '+fmt([a/b for a,b in zip(p,scale)]) for p in points]
    lines+=['vt '+fmt(p) for p in uv]; lines+=['vn '+fmt(p) for p in ns]
    mtl=['# Ion Court | solid faceted diffuse palette']
    for k,tri in sorted(groups.items()):
        lines+=['usemtl IC_'+k]+tri
        mtl+=['','newmtl IC_'+k,'Kd '+fmt(rgb(k)),'Ks 0.15 0.15 0.15','Ns 28','d 1','illum 2']
    for ext,content in [('obj',lines),('mtl',mtl)]:
        (kit/(tag+'.'+ext)).write_bytes(('\n'.join(content)+'\n').encode('ascii'))
    assets[tag]=dict(scale=list(scale),count=len(points),triangles=len(mesh.polygons),materials=keys,
                     lo=lo,hi=hi,uv=len(uv),normals=len(ns))
    # Keep an editable copy in Blender's Z-up modelling frame.
    ob.data.transform(Matrix(((1,0,0,0),(0,0,1,0),(0,1,0,0),(0,0,0,1))))
    ob.data.flip_normals();ob.data.update()
    print('Export',tag,len(points),len(mesh.polygons),len(keys),flush=True)


def spin(first,x,z,angle):
    for p in verts[first:]:
        p.x,p.z=x+p.x*cos(angle)+p.z*sin(angle),z-p.x*sin(angle)+p.z*cos(angle)
def plan(path,y,d,k):
    """Extrude a floor graphic in the XZ plane."""
    n=len(path)
    pts=[(x,y+t,z) for t in (-d/2,d/2) for x,z in path]
    polys=[tuple(range(n)),tuple(reversed(range(n,n*2)))]
    polys.extend((j,(j+1)%n,(j+1)%n+n,j+n) for j in range(n))
    chunk(pts,polys,k)
def tile(x,y,z,w,d,h,k,c=0,angle=0):
    a=w/2;b=d/2;r=min(c,a*.9,b*.9)
    first=len(verts)
    if r>0:path=[(-a+r,-b),(a-r,-b),(a,-b+r),(a,b-r),(a-r,b),(-a+r,b),(-a,b-r),(-a,-b+r)]
    else:path=[(-a,-b),(a,-b),(a,b),(-a,b)]
    plan(path,y,h,k);spin(first,x,z,angle)
def arc(x,y,z,r,w,k,a=0,b=tau,n=64,h=.012):
    # Closed band made in short sections. Shared corners keep the joins flush.
    points=[(x+R*cos(a+(b-a)*i/n),y+t,z+R*sin(a+(b-a)*i/n))
            for i in range(n+1) for t in (-h/2,h/2) for R in (r-w/2,r+w/2)]
    polys=[(0,1,3,2),(4*n,4*n+2,4*n+3,4*n+1)]
    for i in range(n):
        j=i*4
        for p,q in ((0,1),(1,3),(3,2),(2,0)):polys.append((j+p,j+q,j+q+4,j+p+4))
    chunk(points,polys,k)
def flash(x,y,z,w,k):
    panel([(x+w*a,y+w*b) for a,b in ((-.04,.57),(.39,.57),(.08,.09),(.39,.09),(-.29,-.59),(-.08,-.08),(-.4,-.08))],z,w*.074,k)
def visor(x,y,z,w,h,d,k):
    """Chamfered, forward swept helmet shell."""
    path=[(-.50,-.20),(-.33,-.5),(.33,-.5),(.50,-.20),(.5,.17),(.35,.43),(.16,.5),(-.16,.5),(-.35,.43),(-.5,.17)]
    points=[(x+u*w*r,y+h*t,z+v*d*r) for t,r in ((-.5,.72),(-.31,.99),(.22,1),(.42,.84),(.5,.63)) for u,v in path]
    n=len(path);polys=[tuple(range(n)),tuple(range(4*n,5*n))]
    for i in range(4):
        for j in range(n):
            a=i*n+j;b=i*n+(j+1)%n;polys.append((a,b,b+n,a+n))
    chunk(points,polys,k)

def pilot(name,team):
    begin(name,(2.25,2.25,2.25))
    suit,trim,gem,shade=('cyan','blue','ice','deep') if team==1 else ('pink','orchid','petal','plum')
    # Palm-sized contact plinth with a segmented team ring. Center of sole is y=0.
    stalk(0,.012,0,.67,.012,'shadow',24)
    arc(0,.027,0,.645,.052,suit,.18,pi-.18,22)
    arc(0,.027,0,.645,.052,suit,pi+.18,tau-.18,22)
    for side in (-1,1):
        x=.228*side;z=side*.105
        tile(x,.065,z+.076,.36,.55,.12,'ink',.094)
        tile(x,.13,z+.082,.345,.54,.045,gem,.083)
        tile(x,.207,z+.09,.34,.505,.135,trim,.09)
        visor(x,.257,z+.185,.36,.217,.337,suit)
        tile(x,.302,z+.219,.235,.121,.046,'snow',.023)
        tube((x,.234,z),(x,.67,z+.04),.142,'coal',9,.16)
        tube((x,.39,z),(x,.548,z+.029),.184,'steel',9,.20)
        tube((x,.442,z),(x,.485,z+.022),.193,gem,9,.195)
        egg((x,.644,z+.075),(.172,.166,.163),'ink',10,5)
        visor(x,.65,z+.159,.297,.277,.232,suit)
        box(x,.656,z+.275,.14,.051,.035,'snow',.01)
        tube((x,.702,z+.06),(.17*side,.983,-.023),.154,shade,9,.171)
        tile(.195*side,.818,.01,.268,.23,.113,trim,.05)
    visor(0,.977,0,.64,.389,.451,'ink')
    tile(0,1.011,0,.662,.429,.123,'steel',.074)
    box(0,1.017,.22,.212,.116,.055,'gold',.032)
    visor(0,1.27,-.018,.814,.618,.53,shade)
    visor(0,1.385,.06,.892,.43,.541,suit)
    panel([(-.35,1.49),(0,1.37),(.35,1.49),(.31,1.31),(0,1.177),(-.31,1.31)],.33,.061,'snow')
    disk(0,1.354,.382,.139,.069,'ink',8);disk(0,1.354,.424,.09,.035,'gold',8)
    # Twin exhausts and a shoulder identification stripe.
    visor(0,1.38,-.299,.52,.54,.333,'ink')
    for side in (-1,1):
        stalk(.163*side,1.388,-.377,.107,.522,trim,8)
        stalk(.163*side,1.632,-.377,.124,.082,gem,8)
        stalk(.163*side,1.684,-.377,.083,.03,'ink',8)
        x=.502*side
        tube((x,1.41,-.014),(.609*side,1.095,.082),.148,'iron',10)
        visor(x,1.477,-.02,.419,.364,.554,trim)
        visor(x,1.552,-.004,.44,.29,.5,suit)
        for dx in ([0] if team==1 else [-.065,.065]):
            tile(x+dx,1.696,0,.094,.297,.036,'snow',.042)
        box(x,1.516,.242,.217,.064,.042,'snow',.025)
        disk(x,1.145,.071,.177,.21,'ink',10)
        dz=.105 if side<0 else 0
        tube((x*1.131,1.119,.071),(.541*side,1.202+dz,.359),.166,'chrome',9,.183)
        visor(x*1.1,1.17+dz,.297,.425,.401,.447,trim)
        visor(x*1.1,1.22+dz,.336,.436,.357,.404,suit)
        tile(x*1.1,1.38+dz,.329,.253,.237,.067,'ink',.044)
        tile(x*1.1,1.416+dz,.33,.172,.132,.021,gem,.041)
        visor(x*1.1,1.205+dz,.534,.365,.273,.211,'coal')
        for k in range(3):
            box(x*1.1+.104*(k-1),1.227+dz,.64,.083,.123,.088,gem if k!=1 else 'snow',.02)
    # Helmet, electrochromic visor, headset and flared crests.
    stalk(0,1.627,.017,.323,.14,'ink',12)
    visor(0,1.907,.035,.856,.686,.771,suit)
    visor(0,1.888,.125,.823,.482,.776,'ink')
    visor(0,1.926,.177,.786,.344,.699,'navy' if team==1 else 'plum')
    for s in (-1,1):
        tube((.371*s,1.905,.04),(.474*s,1.905,.04),.177,'ink',10)
        tube((.46*s,1.905,.04),(.496*s,1.905,.04),.127,gem,10)
        tube((.495*s,1.905,.04),(.511*s,1.905,.04),.067,trim,10)
        tube((.056*s,1.904,.526),(.242*s,1.958,.494),.057,gem,7)
        tube((.067*s,1.919,.572),(.224*s,1.964,.534),.025,'snow',5)
        tube((.214*s,1.949,.508),(.266*s,1.965,.469),.035,'snow',6)
    visor(0,2.089,-.011,.875,.355,.793,suit)
    tile(0,2.153,.322,.68,.29,.126,'snow',.093)
    tile(0,2.104,.384,.56,.226,.06,gem,.052)
    visor(0,1.71,.318,.39,.187,.263,trim)
    box(0,1.729,.446,.211,.043,.051,'ink',.014)
    if team==1:
        tile(0,2.273,-.027,.169,.575,.096,'snow',.047)
        tube((0,2.33,.139),(0,2.439,-.434),.091,'gold',6,.018)
        tile(0,2.314,-.03,.081,.417,.044,trim,.031)
    else:
        for s in (-1,1):
            tile(.143*s,2.262,-.013,.119,.581,.084,'snow',.042)
            tube((.147*s,2.289,.121),(.287*s,2.438,-.393),.081,'gold',6,.015)
    finish()
pilot('surge',1)
pilot('pulse',2)

# Movement and sight test the local +/-0.5 XZ footprint after scene scaling.
def barrier(name,span,height,depth,color,trim):
    begin(name,(span,height,depth))
    tile(0,height*.12,0,span,depth,height*.24,'ink',.099)
    tile(0,height*.266,0,span-.045,depth-.016,height*.067,color,.037)
    tile(0,height*.534,0,span-.11,depth*.771,height*.69,trim,.06)
    tile(0,height*.932,0,span-.02,depth*.965,height*.136,'steel',.073)
    tile(0,height*.978,0,span-.44,depth*.622,height*.082,color,.091)
    tile(0,height*1.016,0,span-.67,depth*.233,height*.021,'snow',.04)
    for x in (-1,1):
        tile(x*(span/2-.144),height*.55,0,.267,depth*.974,height*.927,'iron',.06)
        tile(x*(span/2-.144),height*.968,0,.244,depth*.906,height*.21,trim,.07)
        tile(x*(span/2-.144),height*1.075,0,.12,depth*.493,.027,'gold',.022)
    for side in (-1,1):
        z=depth*.389*side
        box(0,height*.55,z,span-.719,height*.53,.059,'coal',.111)
        for k in (-1,1):
            box(k*span*.269,height*.52,z*1.073,span*.209,height*.287,.045,color,.053)
            box(k*span*.261,height*.52,z*1.109,span*.158,height*.081,.049,'snow',.03)
            for j in range(2):
                tube((k*(j*.18+.28),height*.42,z*1.105),(k*(j*.18+.172),height*.67,z*1.105),.046,color,5)
        disk(0,height*.55,z*1.097,.172,.055,trim,8)
        flash(0,height*.55,z*1.207,.223,'lemon')
    finish()
barrier('rapids',4.5,1.25,.75,'cyan','blue')
barrier('flare',4.5,1.25,.75,'pink','orchid')
barrier('wicket',4,2,1,'gold','tan')

begin('relay',(.7,.7,.7))
stalk(0,.017,0,.425,.03,'ink',10)
stalk(0,.033,0,.36,.011,'steel',10)
stalk(0,.042,0,.315,.011,'gold',10)
stalk(0,.052,0,.224,.012,'ink',10)
stalk(0,.064,0,.158,.014,'lemon',6)
finish()

begin('crest',(1.5,1.5,1.5))
# Center-field shield is an in-play indicator only. Keep the footprint open.
for y,r,h,k in ((.012,.784,.023,'ink'),(.027,.674,.017,'amber'),(.041,.566,.016,'iron'),(.051,.483,.009,'shadow')):
    stalk(0,y,0,r,h,k,16)
for s in (1,.837,.68):
    k='amber' if s==1 else 'lemon' if s>.8 else 'iron'
    path=[(-.47,.332),(-.022,.539),(.47,.332),(.384,-.129),(0,-.509),(-.384,-.129)]
    panel([(x*s,.69+y*s) for x,y in path],.032,.115+(1-s)*.117,k)
flash(0,.707,-.077,.481,'gold')
flash(0,.707,.138,.481,'gold')
finish()

def rail():
    tile(0,.188,0,20,.488,.376,'ink',.09)
    tile(0,.541,0,19.793,.345,.501,'iron',.04)
    tile(0,.788,0,19.92,.393,.1,'steel',.044)
    tile(0,.848,0,19.89,.233,.053,'lemon',.053)
    for j in range(-5,6):
        x=j*1.94
        tile(x,.523,0,.353,.5,1.038,'coal',.063)
        tile(x,.951,0,.369,.464,.204,'edge',.066)
        tile(x,1.06,0,.204,.314,.024,'gold',.032)
    for i in range(10):
        x=(i-4.5)*1.94
        for s in (-1,1):
            box(x,.523,.181*s,1.49,.352,.046,'dock',.077)
            box(x,.633,.219*s,1.32,.057,.017,'gold')
            for j in range(3):box(x+(j-1)*.283,.478,.209*s,.232,.05,.052,'edge')
begin('rail',(20,2,.5))
rail()
finish()

# Independent deck receives the optional staged PBR material. Keep city geometry
# on the north grandstand so that applying an explicit floor override stays local.
begin('court',(50,.1,50))
tile(0,-.17,0,21.181,21.181,.283,'coal',.67)
for i in range(-5,5):
    for j in range(-5,5):
        x=(i+.5)*2;z=(j+.5)*2
        k='floor' if (i+j)%2 else 'panel'
        tile(x,-.067,z,1.978,1.978,.085,k,.098)
        tile(x,-.026,z,1.913,1.914,.008,k,.119)
        for s in (-1,1):
            tile(x+s*.807,-.021,z+s*.772,.122,.042,.012,'line',.01)
finish()

# Keep the markings as a separate material group on the grandstand. The
# showcase staging tool can replace the floor material without removing them.
begin('north_stand')
rail()
first_court=len(verts)
for s in (-1,1):
    bright,dark,mid=('cyan','navy','teal') if s<0 else ('pink','plum','orchid')
    # Inset track, home semicircle, meter stripes and spawn discs.
    tile(s*9.32,-.014,0,.087,18.656,.009,bright)
    tile(s*4.681,-.014,9.294,9.363,.087,.009,bright)
    tile(s*4.681,-.014,-9.294,9.363,.087,.009,bright)
    for z in [-8,-6,-4,-2,0,2,4,6,8]:
        tile(s*9.058,-.008,z,.512,.096,.01,bright)
    for z in (-8.75,8.75):
        for i in range(6):
            tile(s*(1.427+i*.412),-.013,z,.167,.53,.008,mid,0,s*pi/6)
    for r,w,k in ((4.98,.049,'line'),(4.797,.112,mid),(5.334,.033,'line')):
        a=pi if s>0 else 0
        arc(6.039*s,-.014,0,r,w,k,a-1.354,a+1.354,45,.008)
    for i in range(8):
        a=pi*i/4
        arc(6*s,-.013,0,1.994,.105,bright,a+.033,a+pi/4-.033,7,.013)
    for y,r,k in ((-.015,1.837,'ink'),(-.009,1.711,dark),(-.006,1.343,mid),(-.004,1.255,'coal')):
        stalk(s*6,y,0,r,.004,k,36)
    arc(s*6,-.001,0,1.017,.064,bright,h=.004)
    for j in range(3):
        x=s*(2.13+.49*j)
        plan([(x+s*a,b) for a,b in ((.458,-.516),(.213,-.516),(-.137,0),(.213,.516),(.458,.516),(.118,0))],
             -.006,.008,bright if j==0 else mid)
    for z in (-1,1):
        # Side identifiers framed with two asymmetric slashes on the right.
        x=s*6
        tile(x,-.005,z*2.475,.65,.651,.008,dark,.144)
        for i in ([0] if s<0 else [-1,1]):
            tile(x+i*.099,.001,z*2.475,.095,.396,.009,bright,0,-.29)
for s in (-1,1):
    tile(0,-.011,s*5.825,.049,7.106,.011,'edge')
    for i in range(3):
        tile(0,-.002,s*(7.091+i*.501),.266,.118,.012,'gold')
for j in range(36):
    a=tau*j/36
    arc(0,-.001,0,3,.09 if j%3==0 else .052,'gold' if j%3==0 else 'edge',a-.055,a+.055,3,.009)
for r,w,k in ((1.478,.038,'line'),(1.233,.084,'gold'),(.962,.121,'line')):
    arc(0,.002,0,r,w,k)
stalk(0,-.006,0,.879,.009,'ink',12)
for s in (-1,1):
    tile(0,.004,1.65*s,.247,.269,.014,'gold',.059)
# Lower service lanes and tiered spectators beyond the playing surface.
for side in range(4):
    start=len(verts)
    team='cyan' if side==3 else 'pink' if side==1 else 'amber'
    tile(0,-.64,12.269,25.156,4.171,.371,'iron',.224)
    tile(0,-.394,11.014,21.045,.088,.184,'edge')
    for i in range(-6,7):
        tile(i*1.863,-.241,11.871,1.482,.874,.429,'dock',.113)
        tile(i*1.863,-.013,11.871,1.277,.524,.06,'steel',.096)
    for row in range(4):
        z=13.26+.925*row;h=-.25+.538*row
        tile(0,h,z,26.609+row*1.766,.997,.989,'coal',.119)
        for i in range(-13-row,14+row):
            if i%7==0:
                tile(i*.921,h+.496,z,.825,.828,.07,'steel',.102)
                tile(i*.921,h+.534,z-.324,.666,.088,.019,'gold')
            else:
                k=('navy','slate','teal','iron','blue','navy') if side==3 or (side%2==0 and i*(1-side)<0) else ('wine','slate','orchid','iron','wine','plum')
                j=(i*37+row*7+side*3)%6
                tile(i*.921,h+.571,z,.822,.621,.219,k[j],.082)
                box(i*.921,h+.77,z+.301,.838,.487,.122,k[(j+1)%6],.08)
                if (row*7+i*3)%5==2:
                    box(i*.921,h+.94,z+.234,.539,.045,.051,'lemon')
    for x in (-12,-6,0,6,12):
        box(x,2.14,17.184,5.891,1.682,.358,'shadow',.162)
        box(x,2.724,16.986,5.05,.113,.07,team)
        for sign in (-1,1):
            for j in range(4):
                u=x+sign*(.996+.398*j)
                tube((u+.161*sign,1.649,16.87),(u-.213*sign,2.363,16.87),.086,team,5)
        flash(x,1.981,16.893,.855,'lemon')
    spin(start,0,0,side*pi/2)
# Floodlight towers, segmented strips, panel folds and a ring of city silhouettes.
stalk(0,-1.109,0,36,.671,'slate',48)
for i in range(8):
    start=len(verts)
    for j in range(-4,5):
        tile(j*1.777,-.718,20.781,1.721,7.781,.181,'iron' if j%2==0 else 'dock',.121)
        tile(j*1.777,-.622,19.133,1.177,.081,.077,'teal' if i%2==0 else 'orchid')
        for k in range(4):
            tile(j*1.777,-.604,20.329+k*.792,1.198,.323,.103,'dock' if j%2==0 else 'steel',.053)
    box(0,9,57,48,51,.86,'sky')
    for j in range(8):
        box(0,1.08+j*1.389,56.411-j*.043,47,1.433,.19,('peach','peach','cloud','haze','haze','dawn','dawn','sky')[j])
    for j in range(-5,6):
        h=4+((j+7)*41+i*11)%9
        box(j*3.21,h*.5-2,43,3.186,h+2,.947,'far')
        h=3+((j+13)*17+i*3)%7
        x=j*2.195
        box(x,h*.5-2,29,1.921,h+2,2.376,'sill' if j%2 else 'tower')
        box(x,h-1.098,28.873,1.438,.774,1.73,'tower')
        box(x,h-.614,28.873,.064,1.538,.075,'steel')
        box(x,h+.17,28.873,.109,.118,.109,'signal')
        for k in range(int(h*.67)):
            box(x-.362,k*.753,27.753,.789,.096,.149,'amber' if (j*k+i)%3==0 else 'twilight')
        if (j+i)%3==1:
            box(x+.51,.568*h,27.752,.131,.58*h,.157,'orchid' if j%2 else 'teal')
        if (j+2*i)%4==0:
            box(x,h-.58,28.279,1.638,.134,1.14,'teal' if i%2 else 'tan')
    for j in range(21):
        x=(j-10)*1.914;y=10.81+((j*29+17*i)%31)*.361
        disk(x,y,50,.072 if j%3 else .117,.119,'lavender' if j%2 else 'led',5)
    if i==0:
        disk(12.36,11.261,41.036,2.696,.327,'cloud',36)
        disk(12.36,11.261,40.795,2.319,.291,'lemon',36)
        for j in range(3):
            box(12.36,9.981+.342*j,40.569,4.319+.178*j,.168,.197,'cloud')
    spin(start,0,0,i*pi/4)
for s in (-1,1):
    for z in (-1,1):
        start=len(verts)
        tile(0,1.273,19.602,3.62,3.47,5.74,'iron',.661)
        box(0,2.539,17.823,2.18,2.621,.229,'ink',.29)
        for j in range(3):
            box(0,1.777+.555*j,17.663,1.445-.268*j,.221,.143,'cyan' if s<0 else 'pink',.051)
        tile(0,4.136,19.602,3.599,3.376,.113,'steel',.658)
        tile(0,4.231,19.602,3.499,3.269,.081,'gold',.657)
        for x in (-1.106,1.106):
            stalk(x,5.146,19.601,.241,8.835,'steel',7)
        for j in range(3):
            y=4.33+1.33*j
            tube((-1.06,y,19.601),(1.06,y+1.33,19.601),.095,'edge',6)
        box(0,8.782,19.54,6.172,2.594,.531,'ink',.458)
        for j in range(-3,4):
            for k in (-1,0,1):
                disk(j*.796,8.78+k*.704,19.253,.336,.159,'steel',8)
                disk(j*.796,8.78+k*.704,19.156,.252,.114,'led',8)
        spin(start,0,0,math.atan2(s,z))
# A floating winged court emblem above the north rail.
box(0,5.326,17.39,11.762,4.438,.88,'ink',.742)
box(0,5.326,16.874,11.373,4.047,.276,'steel',.716)
box(0,5.326,16.638,11.113,3.8,.28,'shadow',.677)
for s in (-1,1):
    k='cyan' if s<0 else 'pink'
    for i in range(4):
        y=4.253+.611*i
        panel([(s*2.14,y+.021),(s*(3.166+.44*i),y+.021),(s*(3.641+.438*i),y+.403),(s*2.21,y+.403)],16.451,.109,k)
    stalk(s*4.178,2.053,17.7,.152,4.721,'steel',7)
ring(0,5.326,16.259,1.706,1.531,.216,'gold',12)
flash(0,5.326,16.17,2.337,'lemon')
for p in verts[first_court:]:p.z-=10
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
 'surge':(.84,.99,1),'pulse':(1,.83,.91),'court':(.76,.793,.89),'north_stand':(.81,.82,.91),
 'crest':(1,.934,.819),'wicket':(.89,.899,.94),'rail':(.84,.89,.991),
 'rapids':(.775,.964,1),'flare':(1,.786,.916),'relay':(.948,.941,.819)}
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
presentation=collection('03 Ion Court | court placement')
def place(key,x,y,z,scale=None,yaw=0,roll=0):
    ob=readback[key].copy();presentation.objects.link(ob);ob.hide_render=False
    ob.location=(x,z,y)
    ss=scale or assets[key]['scale']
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

poses={
 0:["court",[0,0,0],[50,0.1,50],0],
 3:["surge",[-6,0,0],[2.25,2.25,2.25],90],
 4:["pulse",[6,0,0],[2.25,2.25,2.25],-90],
 5:["crest",[0,0,0],[1.5,1.5,1.5],0],
 6:["north_stand",[0,0,10],[1,1,1],0],
 7:["rail",[10,0,0],[20,2,0.5],90],
 8:["rail",[0,0,-10],[20,2,0.5],0],
 9:["rail",[-10,0,0],[20,2,0.5],90],
 12:["wicket",[-7.5,0,7.5],[4,2,1],-45],
 13:["wicket",[7.5,0,7.5],[4,2,1],45],
 14:["wicket",[-7.5,0,-7.5],[4,2,1],45],
 15:["wicket",[7.5,0,-7.5],[4,2,1],-45],
 16:["rapids",[-4,0,3.5],[4.5,1.25,0.75],25],
 17:["flare",[4,0,-3.5],[4.5,1.25,0.75],25],
 18:["rapids",[-5.65,0,-4.05],[3,1,0.65],-55],
 19:["flare",[5.65,0,4.05],[3,1,0.65],-55],
 20:["relay",[-6.62,0,6.65],[0.7,0.7,0.7],0],
 21:["relay",[6.62,0,6.65],[0.7,0.7,0.7],0],
 22:["relay",[-6.62,0,-6.65],[0.7,0.7,0.7],0],
 23:["relay",[6.62,0,-6.65],[0.7,0.7,0.7],0]}
(root/'placements.json').write_bytes((json.dumps(poses,indent=2)+'\n').encode())
for i,(key,pt,sc,yaw) in poses.items():
    if i not in (3,4,5):place(key,*pt,scale=sc,yaw=yaw)
static=set(presentation.objects)
def display(key,loc,sc,yaw,tint):
    # Stage props multiply Kd by the optional stage's key, independently of scene tints.
    ob=place(key,*loc,scale=sc,yaw=yaw)
    ob.data=ob.data.copy()
    kd={}
    for row in (kit/(key+'.mtl')).read_text().splitlines():
        if row.startswith('newmtl '):label=row.split()[1]
        if row.startswith('Kd '):kd[label]=tuple(map(float,row.split()[1:]))
    for i,m in enumerate(ob.data.materials):
        label=m.name.split(' | ')[1].split('.')[0]
        color=tuple(u*v*w for u,v,w in zip(kd[label],tint,(1,.957,.843)))
        ob.data.materials[i]=unlit(key+' tour | '+label,color,True)
def render(shot):
    for ob in list(presentation.objects):
        if ob not in static:bpy.data.objects.remove(ob,do_unlink=True)
    w=1280 if args.draft else 1920
    S.render.resolution_x=w;S.render.resolution_y=int(w*9/16);S.render.resolution_percentage=100
    action=shot=='duel'
    place('surge',-1.39 if action else -6,0,-.87 if action else 0,yaw=90)
    place('pulse',1.39 if action else 6,0,-.87 if action else 0,yaw=-90)
    if shot!='lobby':place('crest',0,0,0)
    if shot in ('tour','tour2','tour3'):
        idx={'tour':0,'tour2':1,'tour3':2}[shot]
        x,y,z,pitch,yaw=[(-4.7694,3.9302,-6.2708,34,-26),(4.7694,3.9302,6.2708,34,154),(-2.1806,4.2802,4.2292,34,26)][idx]
        p=math.radians(pitch);a=math.radians(yaw)
        cam((x,y,z),(x+cos(p)*sin(a),y-sin(p),z+cos(p)*cos(a)),58)
        if idx<2:
            s=-1 if idx==0 else 1
            display('rapids' if idx==0 else 'flare',(7.65*s,0,1.8*s),(2.2,1,.68),90,(.89,.99,1) if idx==0 else (1,.88,.95))
            display('crest',(6.6*s,.05,1.8*s),(.8,.8,.8),0,(1,.96,.9))
        else:
            display('wicket',(0,0,8.7),(4,.8,1),0,(.89,.92,1))
            display('crest',(0,.86,8.7),(.65,.65,.65),0,(1,.96,.9))
    elif shot=='duel':cam((-.44,2.313,-6.012),(0,1.179,-.963),33)
    elif shot=='portrait':cam((-2.417,2.42,-2.651),(-6,1.17,0),37)
    elif shot=='hero':cam((0,5.5,-11),(0,1,2),65)
    elif shot=='wide':cam((11,8.5,-15),(0,1,1),65)
    elif shot=='detail':cam((-4.5,2.8,-5),(-2.5,1,0),65)
    else:cam((0,23,-13),(0,0,-13+23/math.tan(pi/3)),58)
    print('CPU preview',shot,flush=True)
    S.render.filepath=str(root/(('draft-' if args.draft else '')+shot+'.png'))
    bpy.ops.render.render(write_still=True)
for shot in args.shots:render(shot)
if not args.draft:
    source.hide_viewport=True;installed.hide_viewport=True
    bpy.ops.wm.save_as_mainfile(filepath=str(root/'IonCourt.blend'),compress=True)
