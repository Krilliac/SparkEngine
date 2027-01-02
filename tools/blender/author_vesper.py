"""Vesper 13, original SparkEngine prototype. Generated and lit in Blender.
Use the background CPU command documented in README.md. All dimensions in metres.
Blender +Y is the front of this car. In engine space +Z is forward and +Y is up.
Everything needed for the exported geometry is in this file. No downloaded assets.
"""
import bpy, bmesh, math, sys, os, json, hashlib, argparse, collections
from mathutils import Vector, Matrix
from pathlib import Path
from math import cos, sin, pi, sqrt

SOURCE=Path(__file__).resolve()
ARGS=sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else []
ap=argparse.ArgumentParser()
ap.add_argument('--output',type=Path,default=SOURCE.parent)
ap.add_argument('--shots',nargs='+',default=['front','rear','grid','chase','basic','basic-rear','basic-chase'])
ap.add_argument('--export-only',action='store_true')
ap.add_argument('--license-file',type=Path,help='Generate candidate Spark integration records with this source license')
ap.add_argument('--draft',action='store_true')
ap.add_argument('--render-only',action='store_true')
args=ap.parse_args(ARGS)
ROOT=args.output.resolve()
ROOT.mkdir(exist_ok=True,parents=True)
if args.export_only and args.render_only:ap.error('Choose either export-only or render-only')
if not __debug__:raise RuntimeError('Mesh validation requires Python assertions')
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.preferences.filepaths.save_version=0
S=bpy.context.scene
S.unit_settings.system='METRIC'
S.unit_settings.scale_length=1
S.render.engine='CYCLES'
S.cycles.device='CPU'
S.render.threads_mode='FIXED'
S.render.threads=2
S.cycles.samples=7 if args.draft else 28
S.cycles.use_denoising=True
S.cycles.denoising_use_gpu=False
S.cycles.max_bounces=5
S.cycles.diffuse_bounces=2
S.cycles.glossy_bounces=3
S.cycles.use_adaptive_sampling=True
S.cycles.adaptive_threshold=.065 if args.draft else .035
S.cycles.seed=131
S.render.image_settings.file_format='PNG'
S.render.image_settings.color_mode='RGB'
S.render.resolution_percentage=100
S.render.film_transparent=False

def collection(name):
    c=bpy.data.collections.new(name)
    S.collection.children.link(c)
    return c

parts={'body':collection('01  Body | body pivot at 0.42 m'),
       'cabin':collection('02  Cabin | pivot 0.25 m aft and 0.84 m up')}
# In Blender coordinates. Non-uniform scales match the two live ECS entities.
poses={'body':((0,0,.42),(1.85,4.20,.52)), 'cabin':((0,-.25,.84),(1.38,1.95,.40))}
teams={'Sapphire':(.16,.54,.96),'Crimson':(.90,.22,.20),'Gold':(.95,.72,.16),
       'Emerald':(.18,.78,.42),'Violet':(.68,.32,.92),'Cyan':(.14,.80,.86)}
def tint(team,part):
    t=teams[team]
    return t if part=='body' else tuple(.35*k+b for k,b in zip(t,(.12,.14,.18)))
# Kd first. No topology depends on a shader, external texture, or material path.
# Metallic and roughness are preview-only where Basic uses diffuse ranges.
paints={
    'Pearl':((.91,.91,.94),.42,.24),
    'Flank':((.53,.54,.57),.25,.29),
    'Accent':((.29,.32,.40),.37,.29),
    'Carbon':((.046,.055,.074),.45,.35),
    'Slick':((.042,.046,.056),.01,.72),
    'Silver':((.78,.81,.84),.68,.24),
    'Smoked':((.094,.134,.19),.45,.125),
    'Lens':((.98,1.,1.),.13,.12),
    'Tail':((1.,.021,.008),.13,.26),
    'Rotor':((.28,.30,.34),.78,.33),
    'Inlet':((.011,.014,.019),.03,.7)}
def shader(name,rgb,metal,rough,glow=0):
    m=bpy.data.materials.new(name)
    m.diffuse_color=(*rgb,1)
    if bpy.app.version<(5,0,0):m.use_nodes=True
    p=m.node_tree.nodes.get('Principled BSDF')
    p.inputs['Base Color'].default_value=(*rgb,1)
    p.inputs['Roughness'].default_value=rough
    p.inputs['Metallic'].default_value=metal
    if glow:
        p.inputs['Emission Color'].default_value=(*rgb,1)
        p.inputs['Emission Strength'].default_value=glow
    if 'Coat Weight' in p.inputs and rough<.32:
        p.inputs['Coat Weight'].default_value=.45
        p.inputs['Coat Roughness'].default_value=.17
    return m
M={k:shader(k,*v) for k,v in paints.items()}

def geom(name,v,f,material='Pearl',bevel=0.,part='body',smooth=False,segments=2):
    """Closed modeling shapes. Keep modifiers editable in the source."""
    mesh=bpy.data.meshes.new(name)
    mesh.from_pydata(v,[],f)
    mesh.update()
    if mesh.validate(verbose=False): raise ValueError('malformed '+name)
    bm=bmesh.new(); bm.from_mesh(mesh)
    bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces))
    if not all(e.is_manifold for e in bm.edges): raise ValueError('open '+name)
    bm.to_mesh(mesh);bm.free()
    mesh.materials.append(M[material])
    for p in mesh.polygons: p.use_smooth=smooth
    obj=bpy.data.objects.new(name,mesh)
    parts[part].objects.link(obj)
    if bevel>0:
        b=obj.modifiers.new('Radiused edge','BEVEL')
        b.width=bevel; b.segments=segments
        b.limit_method='ANGLE';b.angle_limit=.35
        b.harden_normals=True;b.use_clamp_overlap=True
        n=obj.modifiers.new('Panel normals','WEIGHTED_NORMAL')
        n.keep_sharp=True
    return obj

def section(name,rings,material='Pearl',bevel=0,part='body',smooth=False,segments=2):
    n=len(rings[0]); m=len(rings)
    assert all(len(r)==n for r in rings)
    v=sum(rings,[])
    f=[tuple(reversed(range(n))),tuple(range((m-1)*n,m*n))]
    f.extend((j*n+i,j*n+(i+1)%n,(j+1)*n+(i+1)%n,(j+1)*n+i)
             for j in range(m-1) for i in range(n))
    return geom(name,v,f,material,bevel,part,smooth,segments)

def box(name,loc,dims,mat='Pearl',bevel=0,part='body',rotation=(0,0,0),segments=2):
    from mathutils import Euler
    rot=Euler(rotation).to_matrix(); pos=Vector(loc)
    rx,ry,rz=[x/2 for x in dims]
    return section(name,[[pos+rot@Vector((x,y,z)) for x,y in ((-rx,-ry),(rx,-ry),(rx,ry),(-rx,ry))]
                         for z in (-rz,rz)],mat,bevel,part,segments=segments)
def side(name,x1,x2,p,mat='Pearl',bevel=0,part='body',segments=2):
    return section(name,[[(x,y,z) for y,z in p] for x in (x1,x2)],mat,bevel,part,segments=segments)
def plate(name,z1,z2,p,mat='Pearl',bevel=0,part='body',segments=2):
    return section(name,[[(x,y,z) for x,y in p] for z in (z1,z2)],mat,bevel,part,segments=segments)
def shell(name,stations,mat='Pearl',bevel=0,part='body',smooth=False):
    # Each station is (longitudinal, half-width, sill z, top z). Chamfered shoulders.
    rings=[]
    for y,w,b,t in stations:
        h=t-b
        rings.append([(x*w,y,b+z*h) for x,z in
                      [(-.85,0),(-1,.22),(-1,.70),(-.85,.93),(-.62,1),(.62,1),(.85,.93),
                       (1,.70),(1,.22),(.85,0)]])
    return section(name,rings,mat,bevel,part,smooth)
def beam(name,start,end,width,depth,mat='Carbon',part='body',bevel=0):
    a,b=Vector(start),Vector(end); d=b-a
    return box(name,(a+b)/2,(width,depth,d.length),mat,bevel,part,
               d.to_track_quat('Z','Y').to_euler(),segments=1)
def axle(name,cx,cy,cz,path,mat,steps=24,smooth=False):
    # Closed surface of revolution about X, with a hard center cap if radius == 0.
    v=[]; loops=[]; f=[]
    for x,r in path:
        loop=[]
        for i in range(steps if r else 1):
            loop.append(len(v)); v.append((cx+x,cy+sin(2*pi*i/steps)*r,cz+cos(2*pi*i/steps)*r))
        loops.append(loop)
    links=list(zip(loops,loops[1:]))
    if path[0][1] and path[-1][1]:links.append((loops[-1],loops[0]))
    for a,b in links:
        for i in range(steps):
            j=(i+1)%steps
            if len(a)==1:f.append((a[0],b[i],b[j]))
            elif len(b)==1:f.append((a[i],b[0],a[j]))
            else:f.append((a[i],b[i],b[j],a[j]))
    return geom(name,v,f,mat,0,'body',smooth)


def build_car():
    # Wedge profile and tapering brass-knuckle wheel housings.
    shell('01 | Venturi tub',[(-1.97,.705,.27,.59),(-1.68,.735,.19,.65),(-1.05,.739,.13,.69),
          (.78,.73,.125,.526),(1.52,.715,.158,.372),(2.025,.591,.177,.247)],'Carbon',.028)
    shell('02 | Spine and nose',[(-1.87,.685,.44,.608),(-1.37,.67,.42,.68),(-.89,.655,.40,.70),
          (-.44,.676,.38,.705),(.16,.67,.36,.651),(.52,.65,.353,.605),
          (1.12,.62,.298,.506),(1.55,.57,.245,.434),(1.98,.414,.226,.337),
          (2.048,.34,.213,.30)],'Pearl',.019)
    # Body panels stay split so the asset can be art-directed after generation.
    plate('03 | Carbon floor',.105,.158,[(-.9,-1.93),(.9,-1.93),(.9,-1.74),(.685,-1.64),
          (.68,-1.02),(.899,-.965),(.9,.95),(.689,1.07),(.684,1.66),(.875,1.80),(.847,2.015),
          (.55,2.1),(-.55,2.1),(-.847,2.015),(-.875,1.80),(-.684,1.66),(-.689,1.07),
          (-.9,.95),(-.899,-.965),(-.68,-1.02),(-.685,-1.64),(-.9,-1.74)],'Carbon',.012)
    plate('04 | Extended splitter',.095,.133,[(-.96,1.78),(.96,1.78),(.945,1.996),(.62,2.093),
          (-.62,2.093),(-.945,1.996)],'Inlet',.011)
    # Panoramic canopy cross sections. Glass narrows to the rear deck.
    glass=[(-1.325,.255,.599,.711),(-1.06,.46,.607,.808),(-.72,.525,.624,1.033),
           (-.47,.538,.636,1.101),(-.17,.551,.642,1.125),(.036,.537,.635,1.095),
           (.304,.51,.597,.987),(.638,.486,.545,.742),(.815,.42,.515,.595)]
    shape=[(-.78,0),(-.987,.06),(-1,.22),(-.895,.571),(-.74,.837),(-.579,.935),(-.36,.988),
           (0,1),(.36,.988),(.579,.935),(.74,.837),(.895,.571),(1,.22),(.987,.06),(.78,0)]
    section('05 | Smoked wraparound windshield',
         [[(w*x,y,b+(t-b)*z) for x,z in shape] for y,w,b,t in glass],'Smoked',0,'cabin',True)
    shell('06 | Roof panel',[(-.765,.242,.95,1.042),(-.56,.325,1.012,1.108),
          (-.22,.349,1.065,1.145),(.021,.314,1.033,1.121),(.133,.31,1.012,1.076)],'Pearl',.016)
    shell('07 | Air scoop',[(-1.12,.183,.672,.843),(-.72,.178,.969,1.078),
          (-.39,.141,1.069,1.194),(-.255,.128,1.117,1.189)],'Carbon',.012)
    box('08 | Intake grille',(0,-.25,1.161),(.185,.018,.042),'Inlet',.008)
    # Twin center graphic. No decals or texture dependencies.
    for sign in (-1,1):
        s=sign
        def P(x,y,z):return (s*x,y,z)
        def B(label,x,y,z,dx,dy,dz,mat,bev=.008,rot=(0,0,0),part='body',seg=1):
            return box(label,P(x,y,z),(dx,dy,dz),mat,bev,part,rot,seg)
        def X(label,x0,x1,p,mat,bev=.005,part='body',seg=1):
            return side(label,s*x0,s*x1,p,mat,bev,part,seg)
        # Longitudinal channels flank the hood. The six-fold facet pattern follows the spine.
        section('Blade | racing chevron', [[P(x,y,z) for x,z in
             ((a,b-.014),(a+d,b-.014),(a+d,b),(a,b))] for y,a,b,d in
             [(.70,.176,.584,.068),(1.115,.123,.511,.069),(1.55,.087,.439,.067),
              (1.98,.048,.342,.062),(2.036,.046,.313,.054)]],'Carbon')
        section('Hood | sunken extractor', [[P(x,y,z) for x,z in
             ((a,b-.02),(a+d,b-.02),(a+d,b),(a,b))] for y,a,b,d in
             [(.843,.269,.560,.105),(1.11,.216,.512,.156),(1.431,.195,.461,.069)]],'Inlet')
        for j in range(4):
            B('Hood | gill',.310-.015*j,.902+j*.091,.557-j*.015,.099,.028,.012,'Flank',.003,(-.18,0,s*.12))
        # Two side pods + swept scallop + separate sill geometry.
        X('Door | deck',.563,.84,[(-1.075,.315),(-.946,.678),(-.655,.70),(.785,.608),
           (.997,.43),(.978,.22),(.63,.162),(-.43,.18)],'Flank',.023,seg=2)
        X('Door | matte intake',.826,.866,[(-.938,.25),(-.893,.607),(-.721,.63),(.458,.543),
           (.81,.25),(.68,.229),(-.763,.215)],'Inlet',.013)
        X('Door | flank sweep',.849,.913,[(-.89,.614),(-.891,.665),(-.40,.68),(.757,.603),
           (.93,.508),(.869,.237),(.528,.239),(.07,.39),(-.44,.559)],'Pearl',.016,seg=2)
        X('Door | sill',.807,.94,[(-1.0,.11),(-.98,.26),(-.75,.19),(.75,.186),(.91,.28),
          (.984,.236),(.977,.119)],'Carbon',.008)
        X('Door | sill edge',.939,.949,[(-.978,.128),(-.968,.161),(.919,.152),(.96,.132)],'Pearl',.004)
        for i in range(4):
            X('Side | intake strut',.865,.877,[(-.827+.104*i,.253),(-.774+.104*i,.472),
              (-.759+.104*i,.472),(-.811+.104*i,.253)],'Rotor',.002)
        for i in range(3):
            X('Door | chevron dash',.911,.919,[(.21+.126*i,.575),(.277+.126*i,.571),
              (.403+.126*i,.368),(.336+.126*i,.389)],'Carbon',.002)
        # Raised pontoons arch over the actual 0.34 m Jolt tires.
        for y,front in ((1.35,True),(-1.35,False)):
            rings=[]
            for j in range(21):
                a=-pi/2+j*pi/20
                q=y+.393*sin(a)
                underside=.34+.381*cos(a)
                crown=(.801 if front else .807)-.123*sin(a)**2-(.123*sin(a) if front else -.028*sin(a))
                crown=max(crown,underside+.071)
                ex=.968-.024*(sin(a)**2)
                rings.append([P(.542,q,.371),P(.711,q,underside-.011),
                   P(ex,q,underside),P(ex,q,crown-.047),P(ex-.05,q,crown-.021),
                   P(.817,q,crown),P(.704,q,crown-.027),P(.618,q,crown-.089),P(.552,q,crown-.166)])
            section('Fairing | front wheel' if front else 'Fairing | rear wheel',rings,'Pearl',.006,smooth=True)
            # The black arch lip follows the wheel rather than a flat rectangular cap.
            rings=[]
            for j in range(19):
                a=-pi/2+j*pi/18
                rings.append([P(x,y+sin(a)*r,.34+cos(a)*r)
                              for x,r in [(.929,.36),(.97,.36),(.97,.377),(.929,.377)]])
            section('Wheel | arch lip',rings,'Carbon')
            # Tread rounded at shoulders; neutral spokes and machined rim.
            def wheel(what,profile,material,steps=24,smooth=False):
                axle(what,s*.85,y,.34,[(s*d,r) for d,r in profile],material,steps,smooth)
            wheel('Wheel | slick',[(-.11,.216),(-.11,.286),(-.101,.317),(-.08,.34),(.08,.34),
                  (.101,.317),(.11,.286),(.11,.214)],'Slick',32,True)
            wheel('Wheel | forged barrel',[(-.1,.16),(-.105,.215),(.107,.223),(.112,.209),
                  (.103,.194),(.057,.19)],'Carbon',24)
            wheel('Wheel | brushed rim',[(.105,.2),(.113,.203),(.114,.217),(.108,.225)],'Silver',24,True)
            wheel('Wheel | brake disc',[(.054,0),(.054,.183),(.062,.184),(.062,0)],'Rotor',20)
            wheel('Wheel | hub',[(.069,0),(.069,.068),(.109,.061),(.112,0)],'Carbon',12)
            wheel('Wheel | nut',[(.108,0),(.108,.032),(.117,.029),(.117,0)],'Silver',6)
            for i in range(7):
                angle=i*2*pi/7
                def spoke(dy,dz):
                    return (y+dy*cos(angle)+dz*sin(angle),.34+dz*cos(angle)-dy*sin(angle))
                X('Wheel | swept blade',.929,.951,[spoke(-.01,.044),spoke(.025,.041),
                  spoke(.082,.194),spoke(.060,.204)],'Silver',.002)
            # Broken painted arcs on the sidewalls.
            for base in (.39,3.53):
                section('Wheel | rim index',[[P(x,y+sin(t)*r,.34+cos(t)*r)
                    for x,r in ((.958,.262),(.9615,.262),(.9615,.270),(.958,.270))]
                    for t in (base,base+.18,base+.36,base+.54,base+.72)],'Flank')
            B('Wheel | caliper',.924,y-.129,.366,.021,.051,.161,'Pearl',.008,(.133,0,0))
        # Horizontal cross sections follow each fender.
        for end in (1,-1):
            for j in range(4):
                q=end*(1.30-j*.074)
                h=(q-end*1.35)/.393
                crown=(.801 if end==1 else .807)-.123*h*h-(.123*h if end==1 else -.028*h)
                crown=max(crown,.411+.381*sqrt(1-h*h))
                slope=(-(2*.123*h+(.123 if end==1 else -.028))/.393)
                B('Wing | shoulder louvre',.809,q,crown+.003,.145,.028,.015,'Carbon',
                     .003,(math.atan(slope),s*.024,s*.037))
        # Front and rear couplers on either side of the four air gaps.
        X('Front | fender blade',.514,.933,[(1.731,.177),(1.723,.571),(1.846,.465),
          (2.011,.31),(2.024,.184)],'Pearl',.017,seg=2)
        X('Front | headlight housing',.557,.918,[(1.754,.544),(1.769,.562),(1.955,.38),
          (1.95,.355)],'Carbon',.009)
        for k in range(2):
            B('Front | stacked running lights',.749,1.798+.054*k,.547-.053*k,.288,.032,.014,
              'Lens',.005,(-.77,0,0),part='cabin')
        B('Front | bumper intake',.727,2.021,.235,.345,.019,.091,'Inlet',.009)
        B('Front | brake duct',.727,2.031,.232,.297,.015,.016,'Flank',.003)
        B('Front | lamp guide',.896,1.859,.491,.014,.151,.013,'Lens',.002,
            (-.77,0,0),part='cabin')
        B('Front | accent stripe',.739,2.021,.160,.36,.014,.019,'Pearl',.003)
        X('Front | throat',.493,.579,[(1.29,.339),(1.665,.415),(1.888,.319),(1.873,.221)],'Flank',.007)
        X('Front | canard',.898,.968,[(1.795,.253),(1.805,.300),(1.985,.191),
          (1.952,.18)],'Carbon',.003)
        B('Front | splitter blade',.920,1.91,.177,.048,.272,.032,'Flank',.006,(-.10,0,s*.024))
        X('Rear | duct',.564,.931,[(-1.987,.215),(-1.987,.573),(-1.752,.706),
          (-1.726,.244)],'Pearl',.015,seg=2)
        # Mirrors, buttresses and contour strips break up the canopy.
        # A continuous swept pillar follows the canopy down to the body sill.
        for (a,b) in [((.31,-.005,1.072),(.397,.304,.901)),
                      ((.395,.296,.909),(.47,.606,.661)),
                      ((.468,.594,.672),(.493,.689,.552))]:
            beam('Glass | A pillar',P(*a),P(*b),.041,.036,'Pearl',bevel=.005)
        beam('Glass | C pillar',P(.469,-.987,.68),P(.299,-.54,1.062),.058,.065,'Flank',bevel=.008)
        beam('Mirror | stalk',P(.55,.29,.651),P(.757,.19,.801),.026,.032,bevel=.004)
        B('Mirror | shell',.782,.201,.817,.137,.195,.072,'Pearl',.023,(0,0,s*.21),seg=2)
        B('Mirror | lens',.804,.107,.817,.095,.017,.045,'Smoked',.005,(0,0,s*.21))
        X('Rear | flying buttress',.4,.51,[(-1.652,.652),(-.546,1.035),(-.657,.812),
          (-.825,.652)],'Pearl',.012)
        # Flow guide drops rearward onto the engine cover.
        beam('Rear | intake rim',P(.438,-.717,.963),P(.434,-1.559,.677),.036,.045,'Carbon',bevel=.004)
        for j in range(3):
            B('Wing | slash',.617+.069*j,-1.913,1.026,.042,.209,.006,'Pearl',
              .001,(-.12,0,.397*s))
        B('Wing | guide',.306,-1.914,1.027,.432,.018,.006,'Flank',.001,(-.12,0,0))
        X('Wing | stanchion',.534,.578,[(-1.869,.594),(-1.958,.979),(-1.825,.966),
          (-1.576,.633)],'Carbon',.007)
        X('Wing | directional end plate',.913,.944,[(-2.087,.887),(-2.087,1.126),(-1.748,1.046),
          (-1.68,.992),(-1.928,.885)],'Pearl',.008)
        B('Wing | end plate slit',.945,-1.965,1.016,.006,.177,.032,'Carbon',.002,(-.26,0,0))
        # A stylized V on the rear wing.
        B('Wing | crest',.061,-1.918,1.026,.035,.196,.007,'Pearl',.001,(-.12,0,.68*s))
    box('Rear | fascia',(0,-1.986,.458),(1.787,.061,.193),'Inlet',.024)
    box('Rear | spoiler',(0,-1.918,.995),(1.858,.318,.057),'Carbon',.015,rotation=(-.12,0,0))
    box('Rear | racing edge',(0,-2.055,1.036),(1.807,.040,.023),'Pearl',.003)
    box('Rear | carbon deck',(0,-1.876,.612),(1.624,.189,.069),'Flank',.011)
    box('Rear | transom',(0,-1.975,.272),(1.812,.104,.094),'Carbon',.014)
    box('Rear | accent line',(0,-2.029,.283),(1.701,.009,.018),'Pearl',.002)
    for s in (-1,1):
        box('Rear | tail bar',(s*.467,-2.02,.491),(.72,.016,.04),'Tail',.005,part='cabin')
        for j in range(3):
            box('Rear | brake lamp',(s*(.67+j*.067),-2.021,.431),(.043,.017,.079),
                'Tail',.004,part='cabin',rotation=(0,s*.27,0),segments=1)
        box('Rear | grille edge',(s*.287,-2.028,.398),(.36,.015,.025),'Rotor',.002,segments=1)
        # Twin polished exhaust tips nested inside the dark rear grille.
        for r0,r1,back,mat in ((.031,.044,-2.056,'Silver'),(.0,.032,-2.045,'Inlet')):
            rings=[]
            for yy in (-2.009,back):
                rings.append([(s*.548+cos(i*pi/8)*r1,yy,.398+sin(i*pi/8)*r1) for i in range(16)])
            if r0:
                rings.extend([[ (s*.548+cos(i*pi/8)*r0,yy,.398+sin(i*pi/8)*r0) for i in range(16)]
                             for yy in (back,-2.004)])
                v=sum(rings,[])
                f=[(j*16+i,j*16+(i+1)%16,((j+1)%4)*16+(i+1)%16,((j+1)%4)*16+i)
                   for j in range(4) for i in range(16)]
                geom('Rear | titanium exhaust',v,f,mat)
            else:section('Rear | exhaust interior',rings,mat)
    for sign in (-1,1):
        box('Rear | crest',(sign*.041,-2.024,.442),(.038,.020,.112),'Pearl',.004,
            rotation=(0,.62*sign,0))
    for j in range(-4,5):
        x=.182*j
        side('Rear | diffuser strake',x-.011,x+.011,[(-2.07,.085),(-2.07,.283),(-1.837,.204),
             (-1.664,.106)],'Carbon',.004,segments=1)
    # Rear mesh geometry is visible in the default chase camera.
    for j in range(5):
        box('Rear | intakes',(0,-1.135-j*.104,.787-j*.034),(.633,.044,.056),'Carbon',
            .006,rotation=(.2,0,0),segments=1)
    box('Nose | intake',(0,2.045,.201),(.703,.029,.071),'Inlet',.008)
    box('Nose | lamps',(0,2.054,.264),(.49,.016,.017),'Lens',.003,part='cabin')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def ordered_index(dct,values):
    coord=tuple(round(k,8) for k in values)
    return dct.setdefault(coord,len(dct)+1)

def export(part):
    off,scale=poses[part]
    prefix='vesper_'+part
    objpath=ROOT/(prefix+'.obj')
    mtlpath=ROOT/(prefix+'.mtl')
    verts=[]; normals={};uvs={};ranges=collections.defaultdict(list)
    dg=bpy.context.evaluated_depsgraph_get()
    for ob in parts[part].objects:
        obj=ob.evaluated_get(dg)
        me=obj.to_mesh()
        me.calc_loop_triangles()
        mat=me.materials[0].name
        nmat=obj.matrix_world.to_3x3().inverted().transposed()
        p=[obj.matrix_world@v.co for v in me.vertices]
        start=len(verts)+1
        for pos in p:
            x,y,z=[(c-o)/s for c,o,s in zip(pos,off,scale)]
            verts.append((-x,z,y))
        for tri in me.loop_triangles:
            i,j,k=tri.vertices
            cross=(p[j]-p[i]).cross(p[k]-p[i])
            if cross.length < 1.e-11: raise ValueError('sliver '+ob.name)
            flat=cross.normalized()
            axis=max(range(3),key=lambda i:abs(flat[i]))
            row=[]
            for i,l in zip(tri.vertices,tri.loops):
                # Deform positions into ECS local space. Apply the inverse-transpose
                # of that deformation to normals before changing the coordinate basis.
                norm=(nmat@me.corner_normals[l].vector).normalized()
                if norm.dot(flat)<.12:norm=flat
                x,y,z=Vector([v*s for v,s in zip(norm,scale)]).normalized()
                ni=ordered_index(normals,(-x,z,y))
                ui=ordered_index(uvs,[.5+p[i][j]/4.5 for j in range(3) if j!=axis])
                row.append(f'{start+i}/{ui}/{ni}')
            ranges[mat].append('f '+' '.join(row))
        obj.to_mesh_clear()
    def fmt(key,points):
        return [key+' '+' '.join(f'{x:.8f}' for x in pt) for pt in points]
    lines=['# Vesper 13 | original SparkEngine racing prototype | normalized ECS coordinates',
           'mtllib '+mtlpath.name,'o '+prefix]
    lines+=fmt('v',verts)+fmt('vt',uvs)+fmt('vn',normals)
    mtl=['# Vesper 13 | tint-ready linear diffuse constants']
    for key in sorted(ranges):
        ident='Vesper_'+key
        lines+=['usemtl '+ident]+ranges[key]
        rgb,metal,rough=paints[key]
        mtl+=['','newmtl '+ident, f'Ns {max(1,2/(rough*rough)-2):.5f}',
              'Ka 1.0 1.0 1.0']+fmt('Kd',[rgb])+['Ks 0.35 0.35 0.35','d 1.0','illum 2']
    objpath.write_bytes(('\n'.join(lines)+'\n').encode('ascii'))
    mtlpath.write_bytes(('\n'.join(mtl)+'\n').encode('ascii'))

def parse_mtl(file):
    kd={}
    for line in file.read_text('ascii').splitlines():
        if line.startswith('newmtl '):key=line.split()[1]
        if line.startswith('Kd '):
            kd[key]=tuple(map(float,line.split()[1:]))
            assert len(kd[key])==3 and all(0<=ch<=1 for ch in kd[key])
    return kd

def import_asset(part):
    # Use Blender's independent OBJ importer. Restore the ECS scale and pivot for
    # the proof images. No source primitives are visible in any render.
    off,scale=poses[part]; name='vesper_'+part
    objpath=ROOT/(name+'.obj')
    mtlpath=ROOT/(name+'.mtl')
    kd=parse_mtl(mtlpath)
    count=collections.Counter()
    idx=[0,0,0]
    for line in objpath.read_text('ascii').splitlines():
        if line.startswith('usemtl '):mat=line.split()[1]; assert mat in kd
        if line.startswith(('v ','vn ','vt ')):
            kind,*val=line.split()
            idx[['v','vt','vn'].index(kind)]+=1
            val=tuple(map(float,val))
            assert all(math.isfinite(q) for q in val)
            if kind=='vt': assert len(val)==2 and all(0<=a<=1 for a in val)
            elif kind=='vn': assert abs(Vector(val).length-1)<1.e-5
            else: assert len(val)==3
        if line.startswith('f '):
            count[mat]+=1
            terms=line.split()[1:]
            assert len(terms)==3
            for t in terms:
                indices=tuple(map(int,t.split('/')))
                assert len(indices)==3 and all(1<=i<=lim for i,lim in zip(indices,idx))
    result=bpy.ops.wm.obj_import(filepath=str(objpath),forward_axis='Z',up_axis='Y')
    assert 'FINISHED' in result
    objects=list(bpy.context.selected_objects)
    assert len(objects)==1
    ob=objects[0]
    # Importers may encode their basis change as a transform. Bake that basis first.
    ob.data.transform(ob.matrix_world)
    ob.matrix_world=Matrix.Identity(4)
    ob.location=off; ob.scale=scale
    bpy.context.view_layer.update()
    vertices=[ob.matrix_world@v.co for v in ob.data.vertices]
    slots=[m.name.split('.')[0] for m in ob.data.materials]
    assert set(slots)==set(kd)
    assert collections.Counter(slots[p.material_index] for p in ob.data.polygons)==count
    assert len(vertices)==idx[0] and len(ob.data.uv_layers)==1
    lo=[round(min(v[j] for v in vertices),6) for j in range(3)]
    hi=[round(max(v[j] for v in vertices),6) for j in range(3)]
    assert lo[0]>-1.0 and hi[0]<1.0 and lo[1]>=-2.101 and hi[1]<=2.101
    assert lo[2]>=-.00001 and hi[2]<1.3
    contacts=[]
    for p in ob.data.polygons:
        a,b,c=[vertices[i] for i in p.vertices]
        if (b-a).cross(c-a).length < 1.e-11:raise ValueError('degenerate imported '+part)
    if part=='body':
        assert abs(lo[2])<.00001 and hi[1]>2.08 and lo[1]<-2.08
        for x in (-.85,.85):
            for y in (-1.35,1.35):
                ground=[v for v in vertices if abs(v.z)<.00001 and abs(v.x-x)<.111 and abs(v.y-y)<.001]
                assert len(ground)==2 and abs(sum(v.x for v in ground)-2*x)<.00001
                contacts.append([x,0,y])
    stats={'file':objpath.name,'sha256':sha(objpath),'mtl':mtlpath.name,'mtl_sha256':sha(mtlpath),
            'verified_imported_vertices':len(vertices),'triangles':sum(count.values()),'material_groups':dict(count),
            'metres_min_xyz':[lo[0],lo[2],lo[1]],'metres_max_xyz':[hi[0],hi[2],hi[1]],
            'contact_centres_xyz':contacts,'uv_count':idx[1],'normal_count':idx[2]}
    print('OBJ round-trip',part,stats,flush=True)
    ob.hide_render=True
    return ob,slots,kd,stats

if not args.render_only:
    build_car()
    bpy.context.view_layer.update()
    for part in parts:export(part)
    bpy.ops.wm.save_as_mainfile(filepath=str(ROOT/'Vesper13.blend'),compress=True)
    for c in parts.values():c.hide_render=True;c.hide_viewport=True
assets={part:import_asset(part) for part in parts}
manifest={'tool':bpy.app.version_string,'generated_by':'author.py','source_sha256':sha(SOURCE),
          'authoring_file_sha256':sha(ROOT/'Vesper13.blend'),
          'evidence':'Blender CPU validation of serialized OBJ+MTL re-import using gameplay transforms',
          'units':'metres after entity transform, X lateral / Y up / Z forward',
          'parts':{p:assets[p][-1] for p in parts}}
if not args.render_only:
    (ROOT/'validation.json').write_text(json.dumps(manifest,indent=2)+'\n','utf-8')
else:
    previous=json.loads((ROOT/'validation.json').read_text('utf-8'))
    for key in ('authoring_file_sha256','parts'):
        if previous[key]!=manifest[key]:raise ValueError('Unverified source inventory '+key)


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
        sun=dot(n,Vector((.35,-.45,.80)).normalized())
        fill=dot(n,geo.outputs['Incoming'])
        diffuse=vec('SCALE',(1,.97,.90),None,None,sun)
        facing=vec('SCALE',(.35,.3325,.308),None,None,fill)
        light=vec('ADD',vec('ADD',diffuse,facing),(.312,.30,.276))
        color=vec('MULTIPLY',light,rgb)
    else:color=(*rgb,1)
    node('ShaderNodeOutputMaterial',node('ShaderNodeEmission',color))
    return m

studio=collection('03  Studio setup')
fleet=collection('04  Imported cars')
def place(team,x=0,y=0,a=0,basic=False):
    rotate=Matrix.Rotation(a,4,'Z')
    for part,(base,slots,kd,stats) in assets.items():
        ob=base.copy()
        ob.data=base.data.copy()
        ob.hide_render=False
        ob.name=team+' | '+part
        fleet.objects.link(ob)
        ob.matrix_world=Matrix.Translation((x,y,0))@rotate@base.matrix_world
        for j,key in enumerate(slots):
            mat=key.removeprefix('Vesper_')
            name=team+' '+part+' '+mat
            c=tuple(a*b for a,b in zip(kd[key],tint(team,part)))
            if basic:m=unlit(name,c,True)
            else:
                _,metal,rough=paints[mat]
                # Beauty-only clear coat and lamp emission. Palette derives from the
                # gameplay Kd * tint product, remapped for the AgX studio render.
                glow={'Lens':7.2,'Tail':7.2}.get(mat,0)
                m=shader(name,tuple(v**1.95 for v in c),metal,rough,glow)
            ob.data.materials[j]=m

def floor_panel(name,x,y,z,w,h,mat,angle=0):
    me=bpy.data.meshes.new(name)
    verts=[(-w/2,-h/2,0),(w/2,-h/2,0),(w/2,h/2,0),(-w/2,h/2,0)]
    me.from_pydata(verts,[],[(0,1,2,3)])
    me.update()
    me.materials.append(mat)
    ob=bpy.data.objects.new(name,me)
    ob.location=(x,y,z);ob.rotation_euler.z=angle
    studio.objects.link(ob)

def softbox(name,xyz,target,width,height,power,color):
    data=bpy.data.lights.new(name,'AREA')
    data.energy=power; data.color=color; data.shape='RECTANGLE'
    data.size=width; data.size_y=height
    ob=bpy.data.objects.new(name,data);studio.objects.link(ob)
    ob.location=xyz
    ob.rotation_euler=(Vector(target)-ob.location).to_track_quat('-Z','Y').to_euler()

def camera(loc,focus,lens,ortho=0):
    data=bpy.data.cameras.new('Camera')
    ob=bpy.data.objects.new('Camera',data)
    studio.objects.link(ob)
    ob.location=loc
    ob.rotation_euler=(Vector(focus)-ob.location).to_track_quat('-Z','Y').to_euler()
    data.lens=lens
    if ortho:data.type='ORTHO';data.ortho_scale=ortho
    S.camera=ob
def beauty_studio(grid):
    k=2.18 if grid else 1
    ground=shader('Studio | graphite',(.067,.086,.113),.18,.36)
    floor_panel('Graphite seamless',0,0,-.0005,600,600,ground)
    def light(n,loc,x,y,p,c):
        softbox(n,[q*k for q in loc],(0,0,.53),x*k,y*k,p*k*k,c)
    light('Key',(2.3,2.45,5.65),4.8,1.5,560,(1,.966,.94))
    light('Roof',(-.45,-.4,5.7),1.2,5.7,370,(.9,.95,1))
    light('Blue edge',(-3.5,-3,2.9),5.9,.65,820,(.44,.68,1.))
    light('Tail edge',(1.5,-4.4,2.1),3.85,.64,360,(1.,.75,.57))
    light('Nose',(-2.1,4.2,1.8),3.68,.51,239,(.87,.92,1.))
    light('Side ribbon',(4.25,-1.7,1.6),.4,4.4,190,(.82,.85,1.))

def render(shot):
    for c in (studio,fleet):
        for ob in list(c.objects):bpy.data.objects.remove(ob,do_unlink=True)
    grid=(shot=='grid');basic=shot.startswith('basic')
    S.view_settings.view_transform='Raw' if basic else 'AgX'
    S.view_settings.look='None' if basic else 'AgX - Medium High Contrast'
    S.view_settings.exposure=0 if basic else -.28
    S.world=bpy.data.worlds.new('Studio')
    S.world.color=(.12,.16,.22) if basic else (.11,.13,.17)
    if basic:
        floor_panel('Basic neutral floor',0,0,-.0005,600,600,unlit('Basic floor',(.148,.164,.19)))
    else:beauty_studio(grid)
    if grid:
        for i,team in enumerate(teams):
            place(team,(i%3-1)*3.71,3.29-(i//3)*6.58,-.257)
        camera((0,11.5,8.45),(0,0,.34),50,14.12)
    elif shot in ('rear','basic-rear'):
        place('Crimson' if not basic else 'Sapphire',basic=basic)
        camera((-4.93,-6.08,2.48),(0,-.13,.57),54)
    elif shot in ('front','basic'):
        place('Sapphire',basic=basic)
        camera((4.93,5.85,2.34),(0,.14,.51),55)
    elif shot=='basic-chase':
        # RacingCameraSystem chase default, snapped pose, zero speed and heading.
        # Interpret the specified 62 degrees as vertical FoV for this 16:9 proxy.
        place('Sapphire',basic=True)
        place('Gold',-3.25,5.1,basic=True)
        place('Emerald',3.25,5.1,basic=True)
        place('Cyan',0,10.2,basic=True)
        line=unlit('Basic stripe',(.83,.84,.83))
        for sign in (-1,1):
            floor_panel('Track margin',sign*6,46,.0001,.12,126,line)
            for j in range(13):
                floor_panel('Start dash',sign*1.64,j*4.2-7,.0001,.105,1.73,line)
        camera((0,-13,5.5),(0,7,1),36/(2*(16/9)*math.tan(math.radians(31))))
    elif shot=='chase':
        place('Sapphire')
        camera((0,-7.65,3.32),(0,-.12,.49),53)
    else:raise ValueError(shot)
    S.render.resolution_x=800 if args.draft else 1440
    S.render.resolution_y=((450 if args.draft else 810) if shot=='basic-chase' else (500 if args.draft else 900))
    S.cycles.samples=(4 if args.draft else 20) if basic else (6 if args.draft else 32)
    S.cycles.use_denoising=not basic
    S.render.filepath=str(ROOT/(('draft-' if args.draft else '')+shot+'.png'))
    print('Rendering',shot,'on',S.cycles.device,'using',S.render.threads,'threads',flush=True)
    bpy.ops.render.render(write_still=True)

def candidate_records():
    # These paths describe future placement only. Never edit the repository here.
    art='Art/Blender/SparkGameRacing/Vesper/'
    prefix='Models/Racing/Vesper/'
    license_info={'name':'Spark Open License 1.0','path':'LICENSE','sha256':sha(args.license_file)}
    if license_info['sha256']!='4d6e814541f2b8fbaef70c44d16a627b24d437e6983b58d90f1c2e00e6d89a45':
        raise ValueError('Review the changed project license before preparing records')
    author='tools/blender/author_vesper.py'
    blend=art+'Vesper13.blend'
    record=art+'provenance.json'
    entries=[]; refs=[]
    for part,stats in manifest['parts'].items():
        obj='Assets/'+prefix+stats['file']
        mtl='Assets/'+prefix+stats['mtl']
        off,scale=poses[part]
        entries.append({'name':'vesper_'+part,'obj_path':obj,'mtl_path':mtl,
                 'obj_sha256':stats['sha256'],'mtl_sha256':stats['mtl_sha256'],
                 'triangle_count':stats['triangles'],
                 'entity_scale_xyz':[scale[0],scale[2],scale[1]],
                 'entity_pivot_xyz':[-off[0],off[2],off[1]],
                 'assembled_bounds_m':{'min':stats['metres_min_xyz'],'max':stats['metres_max_xyz']}})
        refs.append({'path':obj,'sha256':stats['sha256'],
                    'kind':'playable racing '+part+' mesh (OBJ + MTL)','provenanceRule':'racing-vesper'})
    record_data={'schema_version':1,'blender_version':bpy.app.version_string,
                 'module':'SparkGameRacing','author_script':{'path':author,'sha256':manifest['source_sha256']},
                 'blend':{'path':blend,'sha256':manifest['authoring_file_sha256']},
                 'license':license_info,
                 'export_convention':'ECS local coordinates, Y up, +Z forward. Metres after entity transform.',
                 'assets':entries}
    policy={'id':'racing-vesper','license':'LicenseRef-SparkOpenLicense-1.0',
            'provenance':'Original Vesper 13 playable racing car and canopy generated in Blender 5.2.1 LTS, recorded in '+record,
            'evidence':[record,blend,author,'LICENSE'],
            'records':[{'path':record,'format':'blender-provenance'}],
            'prefixes':[prefix]}
    for key,data in [('provenance',record_data),('policy-rule',policy),('module-references',refs)]:
        (ROOT/(key+'.json')).write_bytes((json.dumps(data,indent=2)+'\n').encode('utf8'))

if args.license_file and not args.render_only:candidate_records()
if not args.export_only:
    for shot in args.shots:render(shot)
