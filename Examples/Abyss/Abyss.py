"""Abyss. Deterministic, original 48 kHz stereo hydrophone and cabin effects."""
import sys, wave, json
from pathlib import Path
import numpy as np
from scipy.signal import butter, sosfilt
from scipy.interpolate import CubicHermiteSpline

R = 48000
rng = np.random.default_rng(9165)
clock = np.arange(48*R)/R
mix = np.zeros((len(clock), 2))
cues = []
track = np.array([[0,3,0],[6,6,13],[10,8,22],[14,17,34],[20,46,48],
                  [25,67,60],[29,77,69],[32,79,75],[35,80,80],[40,81,86],[48,82,90]])
a, b = np.maximum(np.arange(len(track))-1,0), np.minimum(np.arange(len(track))+1,len(track)-1)
vel = (track[b,1:]-track[a,1:])/(track[b,0]-track[a,0])[:,None]
path = CubicHermiteSpline(track[:,0],track[:,1:],vel)

def noise(n, lo, hi):
    raw = sosfilt(butter(3,[lo,hi],btype="bandpass",fs=R,output="sos"),rng.normal(size=n))
    return raw/max(.0001,raw.std())

def pan_at(t, pos):
    y,z = path(t)
    x = pos[0]-.83*np.sin(.27*t)
    distance = np.linalg.norm([x,y+pos[1]-.14*np.sin(1.1*t),pos[2]-z])
    return x/max(.01,distance), distance

def place(start, sig, pan, name=None, echo=.18):
    if name:
        cues.append(dict(name=name,time=float(start),pan=float(pan)))
    for ch,side in enumerate([-1,1]):
        gain = np.sqrt(.5+.44*side*pan)
        for dt,amp in [(max(0,-side*pan)*.00059,gain),(.042+.011*side,echo*(1-gain*.45)),(.136-.014*side,echo*.49)]:
            i = round((start+dt)*R)
            n = min(len(sig),len(mix)-i)
            if n>0:
                mix[i:i+n,ch] += amp*sig[:n]

# Machinery, resonant suspended water and a diffuse layer of moving brine.
for c in range(2):
    mix[:,c] += noise(len(clock),35,124)*.023+noise(len(clock),270,1700)*(.012*np.exp(-clock*.092)+.003)
rpm = 57+3*np.sin(clock*.35)+1.4*np.sin(clock*.83)
mix += ((.024*np.sin(2*np.pi*np.cumsum(rpm)/R)+.012*np.sin(2*np.pi*np.cumsum(rpm*2.013)/R))*
        (1-.86*np.clip((clock-42)/4,0,1)))[:,None]

def bubble(at,pan,f,amp):
    t=np.arange(int(R*.07))/R
    place(at,amp*np.exp(-t*86)*np.sin(6.283*f*(t+2.7*t*t)),pan,echo=.05)

for i in range(650):
    at=rng.uniform(0,47.8)
    bubble(at,rng.uniform(-1,1),rng.uniform(410,2750),rng.uniform(.011,.065)*(.26+.74*np.exp(-.09*at)))

for i,at in enumerate([1.3,7.6,14.5,21.8,30.1,37.9,41.6]):
    t=np.arange(2*R)/R
    pulse=np.sin(6.283*(1250*t-14*t*t))*np.exp(-12*t)*np.minimum(1,t*550)
    sig=.145*pulse
    for d in [.086,.19,.234,.37,.62]:
        idx=int(d*R)
        sig[idx:]+=pulse[:-idx]*.033*np.exp(-3*d)
    place(at,sig,.18*np.cos(i),"sonar%d"%i,.33)

for i,at in enumerate([3.4,9.2,11.7,18.6,24.8,33.7,39.9,42.9,44.8]):
    t=np.arange(2*R)/R
    rub=noise(len(t),90,440)
    sig=.27*rub+np.sin(6.283*(148*t-30*t*t+1.5*np.sin(18*t)))*(.5+.27*np.sin(55*t))
    place(at,(.083+.003*i)*sig*np.exp(-2.8*t)*np.minimum(t*20,1),rng.uniform(-.9,.9),"strain%d"%i)

# Moving listener samples continuous vent hiss at the actual coordinates.
for j,pos in enumerate([(-6.1,-71.4,67),(5.4,-77.2,74.5),(-5.7,-80.2,82.5)]):
    at=[24.7,27.9,30.6][j]
    sig=noise(16*R,66,315)*.076+noise(16*R,520,3500)*.04
    for i in range(160):
        t=at-6+i*.1
        pan,dist=pan_at(t,pos)
        place(t,sig[i*4800:i*4800+4800]*min(1,8/dist),pan,"vent%d"%j if i==60 else None,.04)
    for k in range(140):
        t=at+rng.uniform(-1.5,3)
        pan,dist=pan_at(t,pos)
        bubble(t,pan,rng.uniform(200,960),.15*min(1,7/dist))

for j,(at,x,level) in enumerate([(19,-.62,.043),(31,-.82,.117),(35,.44,.145),(40,.46,.18),(43.3,.04,.27)]):
    t=np.arange(4*R)/R
    phase=6.283*np.cumsum(63+8*j-12*t+12*np.sin(t*2)+noise(len(t),3,24)*2)/R
    call=np.sin(phase)+.43*np.sin(phase*2.008)+.21*np.sin(phase*3.1)+.17*noise(len(t),74,315)
    place(at,call*level*np.sin(t*np.pi/4)**2*(.77+.21*np.cos(31*t)),x,"leviathan%d"%j,.39)

for j,(at,x) in enumerate([(42.3,-.65),(44.1,.68),(45.6,0)]):
    t=np.arange(2*R)/R
    hit=noise(len(t),620,10500)*np.exp(-67*t)+.5*noise(len(t),88,1370)*np.exp(-11*t)
    hit+=.21*np.sin(6.283*2870*t)*np.exp(-9*t)
    if j==2:
        hit+=1.94*np.sin(6.283*(35*t+3.6*(1-np.exp(-23*t))))*np.exp(-3.5*t)
    place(at,hit*(.34+j*.13),x,"fracture%d"%j)
    for k in range(38):
        z=t[:4800]
        place(at+rng.exponential(.18),noise(len(z),1800,9300)*np.exp(-95*z)*.141,x+rng.uniform(-.3,.3))
t=np.arange(2*R)/R
for x in [-.8,.8]:
    place(46.2,(noise(len(t),40,350)*.25+noise(len(t),500,3900)*.11)*np.exp(-1.4*t),x,"flood" if x<0 else None)
    for k in range(210):
        bubble(46.2+rng.exponential(.5),x,rng.uniform(290,2400),.14)
mix = np.tanh(1.92*mix)*.79
mix *= (np.clip(clock*20,0,1)*np.clip((48-clock)*2,0,1))[:,None]
dest=Path(sys.argv[1])
dest.mkdir(exist_ok=True,parents=True)
with wave.open(str(dest/"Abyss.wav"),"wb") as w:
    w.setparams((2,2,R,0,"NONE","not compressed"))
    w.writeframes(np.rint(32767*mix).astype("<i2").tobytes())
(dest/"cues.json").write_text(json.dumps(sorted(cues,key=lambda c:c["time"]),indent=2))
