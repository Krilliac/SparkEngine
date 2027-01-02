"""Original painted atmosphere, controller emblems and model credits for Skyrail Express.

Use Python 3.12, numpy 2.5.2 and Pillow 12.3.0. No external asset inputs.
"""
from argparse import ArgumentParser
import hashlib
import json
from math import pi, sin, cos, tau
from pathlib import Path
import random

from PIL import Image, ImageDraw
import numpy as np

ap=ArgumentParser()
ap.add_argument('--out',type=Path,required=True)
ap.add_argument('--credits',action='store_true',help='After Blender export, enumerate the packaged files')
args=ap.parse_args()
root=args.out.resolve()
assets=root/'Assets'

def write(path,data):
    path.parent.mkdir(exist_ok=True,parents=True)
    path.write_bytes((json.dumps(data,indent=2)+'\n').encode('utf8'))

def daybreak():
    # Equirectangular horizon. Parchment sun, high cirrus, floating range,
    # lower-temperature shadows, distant bands tapering toward zenith.
    W,H=2048,1024
    stops=[(0,(16,40,95)),(.23,(19,94,163)),(.346,(42,145,191)),
           (.427,(144,214,220)),(.484,(255,200,152)),(.519,(255,166,130)),
           (.591,(254,200,174)),(.754,(132,163,197)),(1,(72,82,137))]
    u=np.linspace(0,1,W,endpoint=False)[None,:]
    v=np.linspace(0,1,H)[:,None]
    base=np.stack([np.interp(v,[s[0] for s in stops],[s[1][i] for s in stops]) for i in range(3)],axis=2)
    # Sun seen over Kestrel's right wing from the front quarter.
    dist=np.hypot((u-.173)*2,v-.447)
    bloom=np.exp(-dist*9.2)[:,:,None]
    sky=base*(1-bloom)+np.array([255,237,152])*bloom
    sky[dist<.043]=(255,255,216)
    for r in (.046,.059,.061):
        sky[np.abs(dist-r)<.00076]=(255,232,170)
    # The Basic shader adds a warm directional key on the opposite half of
    # this panorama. Grade by the ideal sphere normal to hold horizon detail.
    yaw=tau*(u-.5)
    pitch=pi*(.5-v)
    key=np.maximum(0,(.35*np.sin(yaw)+.45*np.cos(yaw))*np.cos(pitch)-.80*np.sin(pitch))
    im=Image.fromarray(np.clip(sky,0,255).astype(np.uint8))
    brush=ImageDraw.Draw(im)
    rand=random.Random(7892)
    # Fine lines of wind and distant silhouettes of the updraft islands.
    for i in range(89):
        x=rand.randrange(W)
        y=rand.randrange(291,493)
        w=rand.randrange(18,197)
        h=rand.randrange(1,7)
        k=tuple(int(c*.57+t*.43) for c,t in zip(im.getpixel((x,y)),(255,231,208)))
        for dx in (x-W,x,x+W):
            brush.polygon([(dx-w//2,y),(dx-w//3,y-h),(dx+w//2,y),(dx+w//7,y+1)],fill=k)
    for level,k in enumerate(('#efac93','#e29c91','#b88891')):
        data=[]
        start=493+level*24
        for i in range(64):
            x=i*32
            y=start+rand.randrange(-38,20)
            data+=[(x,y),(x+21,y+rand.randrange(13,43))]
        data.append((W,data[0][1]))
        brush.polygon(data+[(W,649),(0,649)],k)
        for i in range(9):
            x=rand.randrange(24,W-24)
            if abs(x-W*.173)<96:continue
            y=start+rand.randrange(-33,-13)
            w=rand.randrange(4,11)
            brush.polygon([(x-w,y),(x+w,y),(x+6,y+5),(x,y+18)],k)
            brush.polygon([(x-3,y),(x,y-11),(x+3,y)],k)
            brush.line([(x,y),(x,y-17)],k)
    for layer,k in enumerate(('#ffc9a3','#f1ae9b','#d5949e','#a183a6','#978bb1','#8588af','#7e87af')):
        y=546+layer*37
        for j in range(43):
            x=j*48
            t=y+rand.randrange(-22,23)
            w=rand.randrange(26,92)
            h=rand.randrange(16,36)
            for a in (x-W,x,x+W):
                brush.ellipse((a-w,t-h,a+w,t+h),k)
                brush.rectangle((a-w,t,a+w,t+54),k)
    brush.rectangle((0,784,W,H),'#7e87af')
    graded=np.array(im,dtype=np.float32)/(1+.89*key[:,:,None])
    im=Image.fromarray(graded.clip(0,255).astype(np.uint8))
    target=assets/'Textures/Skyrail/daybreak.png'
    target.parent.mkdir(exist_ok=True,parents=True)
    im.save(target,compress_level=9)
    write(assets/'Materials/skyrail.json',dict(name='Daybreak',shader='PBR',
          albedo='Assets/Textures/Skyrail/daybreak.png',tiling=[1,1],roughness=1.0))


def emblems():
    # Enamel badges for use in the title card, timeline or editable shot markers.
    frames={}
    sheet=Image.new('RGBA',(1254,1254),(0,0,0,0))
    gold='#ffc352'
    rim='#cf6748'
    paper='#fff4cf'
    sea='#04c8cb'
    mint='#83ffee'
    ink='#141f39'
    garnet='#d0353b'
    blue='#175376'
    for i,stem in enumerate(('kestrel','propeller','viaduct','lock','beacon','cloud_city',
                             'play','pause','replay')):
        # Render three times native resolution so small painted edges downsample cleanly.
        canvas=Image.new('RGBA',(1254,1254),(0,0,0,0))
        brush=ImageDraw.Draw(canvas)
        def q(a):return round(3*(209+a))
        def pts(path):return [(q(x),q(y)) for x,y in path]
        def poly(path,fill):brush.polygon(pts(path),fill)
        def line(path,k,w=5):brush.line(pts(path),k,w*3,joint='curve')
        def circle(x,y,r,k):brush.ellipse((q(x-r),q(y-r),q(x+r),q(y+r)),k)
        def ray(x,y,r,k,sides=4):
            poly([(x+cos(t*pi/sides)*(r if t%2==0 else .32*r),
                   y+sin(t*pi/sides)*(r if t%2==0 else .32*r)) for t in range(2*sides)],k)
        for r,k in ((165,ink),(155,rim),(151,gold),(142,blue),(134,ink)):
            poly([(r*cos(tau*(j+.5)/12),r*sin(tau*(j+.5)/12)) for j in range(12)],k)
        for j in range(12):
            a=tau*j/12
            circle(137*cos(a),137*sin(a),3,paper)
        for s in (-1,1):
            line([(-44,109*s),(-22,109*s)],sea,3)
            line([(44,109*s),(22,109*s)],sea,3)
            ray(0,109*s,9,gold)
        if i==0:
            for s in (-1,1):
                poly([(5*s,-32),(110*s,5),(114*s,31),(8*s,12)],gold)
                poly([(6*s,-23),(108*s,13),(112*s,28),(6*s,13)],garnet)
                line([(69*s,-5),(69*s,17)],paper,8)
                line([(43*s,-31),(43*s,31)],sea,15)
                line([(18*s,-33),(68*s,-33)],paper)
                poly([(3*s,53),(44*s,73),(47*s,86),(8*s,79)],rim)
            poly([(0,-93),(20,-52),(11,59),(0,81),(-11,59),(-20,-52)],garnet)
            poly([(0,-63),(14,-36),(11,-7),(-11,-7),(-14,-36)],mint)
        if i==1:
            for j in range(3):
                c,s=cos(j*tau/3),sin(j*tau/3)
                poly([(u*c-v*s,u*s+v*c) for u,v in ((-8,0),(-23,-78),(7,-91),(29,-76),(12,0))],sea)
                line([(c*x+66*s,s*x-66*c) for x in (-20,24)],gold,10)
            for r,k in ((36,ink),(29,gold),(23,garnet),(13,paper)):circle(0,0,r,k)
        if i==2:
            for s in (-1,1):
                line([(76*s,59),(76*s,-41),(48*s,-65),(0,-65)],gold,18)
                line([(70*s,61),(70*s,-34),(43*s,-58),(0,-58)],mint,4)
                line([(11*s,2),(44*s,85)],paper,7)
                line([(16*s,2),(52*s,85)],rim,4)
            for y in (13,28,48,75):
                w=y*.45+16
                line([(-w,y),(w,y)],sea,5)
            circle(0,-64,24,blue)
            ray(0,-64,19,paper)
        if i==3:
            for s in (-1,1):
                poly([(9*s,-77),(66*s,-77),(89*s,-56),(89*s,58),(69*s,79),(9*s,79)],blue)
                line([(10*s,-78),(10*s,78)],garnet,12)
                for j in range(2):
                    u=48+j*24
                    line([(u*s,-26),((u-20)*s,0),(u*s,26)],gold if j else paper,12)
        if i==4:
            for s in (-1,1):
                line([(47*s,74),(23*s,15),(0,15)],gold,18)
                line([(81*s,-40),(60*s,-40)],mint,7)
                line([(58*s,-81),(46*s,-69)],mint,6)
            line([(-76,75),(76,75)],paper,11)
            ray(0,-36,51,sea,6)
            ray(0,-36,32,paper,4)
        if i==5:
            poly([(-92,22),(92,22),(61,48),(26,55),(0,87),(-39,47)],rim)
            for j in (-1,0,1):
                x=j*52
                h=-48+abs(j)*33
                line([(x,h),(x,21)],paper,33)
                poly([(x-25,h),(x,h-41),(x+25,h)],sea)
                line([(x,h+10),(x,11)],blue,9)
            line([(-89,20),(89,20)],gold,11)
        if i==6:
            poly([(-47,-79),(88,0),(-47,79)],gold)
            poly([(-33,-53),(58,0),(-33,53)],paper)
        if i==7:
            for x in (-37,37):
                line([(x,-69),(x,69)],sea,37)
                line([(x-6,-69),(x-6,69)],mint,8)
        if i==8:
            brush.arc((q(-68),q(-68),q(68),q(68)),201,476,gold,17*3)
            poly([(-101,-50),(-39,-50),(-69,-1)],paper)
            ray(0,0,31,mint)
        x=i%3*418
        y=i//3*418
        frames[stem]=dict(x=x,y=y,width=418,height=418)
        sheet.paste(canvas.resize((418,418),Image.Resampling.LANCZOS),(x,y))
    name='cinematic_runtime_sheet.png'
    sheet.save(assets/name,compress_level=9)
    write(assets/'runtime_sheet.json',dict(version=1,image=name,width=1254,height=1254,
          grid=dict(columns=3,rows=3,cellWidth=418,cellHeight=418,safePadding=38),
          origin='top-left',alpha='straight',frames=frames))


def credits():
    def digest(path):
        data=path.read_bytes()
        if path.suffix=='.py':data=data.replace(b'\r\n',b'\n')
        return hashlib.sha256(data).hexdigest()

    def entry(path):
        return dict(path=path.relative_to(root).as_posix(),sha256=digest(path))

    files=sorted((assets/'Models/Skyrail').glob('*.obj'))
    scene=root/'Scenes/Default.sparkscene'
    actors=json.loads(scene.read_text(encoding='utf8'))['entities']
    models={component['fields']['meshPath'] for actor in actors for component in actor['components']
            if component['type']=='MeshRenderer'}
    if not files or models!={p.relative_to(root).as_posix() for p in files}:
        raise ValueError('The Skyrail scene and exported model list differ')
    generated=[]
    for p in files:
        for f,kind in [(p,'triangulated Wavefront OBJ'),(p.with_suffix('.mtl'),'Wavefront diffuse palette')]:
            generated.append((f,kind,'skyrail.py'))
    for name,kind in [('Textures/Skyrail/daybreak.png','daybreak sky panorama, 2048x1024'),
                      ('Materials/skyrail.json','single-texture sky material'),
                      ('cinematic_runtime_sheet.png','original 3x3 enamel badge sheet with a 38-pixel gutter'),
                      ('runtime_sheet.json','named pixel rectangles for the Cinematic runtime sheet')]:
        generated.append((assets/name,kind,'daybreak.py'))
    generated.append((assets/'Audio/skyrail_flight.wav','48 kHz stereo PCM16 WAV','flight_foley.py'))
    rows=[]
    for path,kind,author in generated:
        subject='Skyrail Express'
        if author=='flight_foley.py':
            subject+=' aircraft, wind, ground and gate effects'
        rows.append(dict(path=path.relative_to(assets).as_posix(),kind=kind,
                         origin=f'SparkEngine original {subject}, ArtSource/{author}',sha256=digest(path)))
    manifest=assets/'manifest.json'
    write(manifest,dict(manifestVersion=1,package='Cinematic',
          license='Spark Open License 1.0; repository-original generated artwork',
          assets=rows,enginePrimitives=[],
          notes='Skyrail Express uses local Wavefront models with painted material groups. The inward sky uses the Daybreak panorama.'))
    scripts=[Path(__file__).with_name('skyrail.py'),Path(__file__),Path(__file__).with_name('flight_foley.py')]
    author=[dict(path='ArtSource/'+f.name,sha256=digest(f),line_endings='LF') for f in scripts]
    write(root/'ArtSource/provenance.json',dict(schema_version=1,template='Cinematic',title='Skyrail Express',
          license='Spark Open License 1.0',path_base='Cinematic project root',
          tools=dict(Python='3.12.10',Pillow='12.3.0',numpy='2.5.2',scipy='1.18.1',zlib='1.3.1',Blender='5.2.1 LTS'),
          author_scripts=author,inputs=[],
          outputs=[entry(f) for f,_,_ in generated]+[entry(scene),entry(manifest)]))

if args.credits:
    credits()
else:
    daybreak()
    emblems()
