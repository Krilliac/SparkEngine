"""Genesis. Deterministic, original 48 kHz stereo spacecraft, coast and forest effects."""
import sys, wave, json
from pathlib import Path
import numpy as np
from scipy.signal import butter, sosfilt


R = 48000
rng = np.random.default_rng(1066)
RATE = .8
clock = np.arange(60*R)/R
route = clock*RATE
mix = np.zeros((len(clock), 2))
cues = []
def noise(n, lo, hi):
    raw = sosfilt(butter(3,[lo,hi],btype="bandpass",fs=R,output="sos"),rng.normal(size=n))
    return raw/max(.0001,raw.std())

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


def ramp(t, a, b):
    u=np.clip((t-a)/(b-a),0,1)
    return u*u*(3-2*u)

def local(seconds):
    return np.arange(round(R*seconds))/R

# Interior cabin and thrust through the hull, followed by turbulent flow.
power = np.interp(route,[0,3,6,10,15,23,32,37,39.8,40.7,48],
                  [.19,.23,.82,.48,.91,.57,.5,.42,.82,0,0])
rpm = 49+power*47+.86*np.sin(clock*2.62)
phase = np.cumsum(rpm)*(2*np.pi/R)
drive = (.064*np.sin(phase)+.031*np.sin(phase*2.034)+.014*np.sin(phase*11.9)+
         .103*noise(len(clock),26,157))*power
mix += drive[:,None]
air=ramp(route,7,14)*(1-ramp(route,32,40))
coast=ramp(route,26,33)
for i in range(2):
    drift = np.interp(clock,np.arange(0,61,.44),rng.uniform(.38,1.22,len(np.arange(0,61,.44))))
    mix[:,i] += noise(len(clock),138,1360)*(.006+.038*air+.015*coast)*drift
    mix[:,i] += noise(len(clock),48,240)*(.008+.033*air+.015*coast)*drift
    mix[:,i] += noise(len(clock),2000,7600)*(.005*air+.007*coast)*drift
    mix[:,i] += noise(len(clock),75,720)*ramp(route,37,42)*(.026+.017*np.sin(clock*1.38-.27*i))
for j,at in enumerate([1.22,4.14,7.3,11.9,15.8,22.35,36.8,38.42,39.32,40.0]):
    t=local(1.65)
    hit=at==40
    clang=noise(len(t),240,2300)*np.exp(-42*t)+.7*noise(len(t),40,153)*np.exp(-10*t)
    clang+=sum(np.sin((1.9+j*.047)*np.pi*f*t)*np.exp(-t*f*.021) for f in [125,188,413])*.34
    if hit:
        clang+=1.4*noise(len(t),33,100)*np.exp(-6*t)
    else:
        clang+=.31*np.sin(2*np.pi*(280+92*t)*t)*ramp(t,.015,.17)*np.exp(-3*t)
    place(at/RATE,clang*(.29 if hit else .085),(-1)**j*.47,"touchdown" if hit else "servo%d"%j)

# Moving pressure fronts and near-field pass-bys, varying delay, angle and pitch.
def flyby(at, x, v, height, volume, name, frequency):
    at /= RATE
    v *= RATE
    t=local(4)-2
    dist=np.sqrt(x*x+(v*t)**2+height*height)
    pan=x/dist
    dt=t-dist/343
    env=volume*dist.min()/dist*ramp(t,-2,-1.4)*(1-ramp(t,1.4,2))
    sig=env*(.68*noise(len(t),64,560)+.32*noise(len(t),490,3200)+.41*np.sin(2*np.pi*frequency*dt))
    cues.append(dict(name=name,time=at,pan=float(x/dist.min())))
    for c,side in enumerate([-1,1]):
        src=np.interp(t-np.maximum(-pan*side,0)*.0006,t,sig)
        mix[round((at-2)*R):round((at+2)*R),c]+=src*np.sqrt(.5+.42*side*pan)

flyby(12.6,62,228,18,.17,"entry",89)
flyby(16.9,-95,190,35,.14,"cloud",114)
flyby(20.4,77,194,58,.18,"ridge",67)
flyby(25.9,-48,149,58,.17,"port",152)
flyby(28.2,37,122,18,.13,"crossing",122)
flyby(34.8,-6,42,11,.14,"pine",64)
t=local(3.4)
horn=(np.sin(2*np.pi*121*t)+.56*np.sin(2*np.pi*181.8*t)+.21*np.sin(2*np.pi*242.4*t))
place(27.12/RATE,horn*.059*ramp(t,0,.28)*(1-ramp(t,1.7,3.3)),.56,"harbour",.42)

# Gravel, soft soil and brushed foliage. Alternating steps follow the camera bob.
for i in range(15):
    at=40.375+i*.5
    t=local(.48)
    foot=noise(len(t),56,187)*.154*np.exp(-22*t)+noise(len(t),320,2020)*.092*np.exp(-14*t)
    foot+=noise(len(t),800,5500)*.049*np.exp(-13*np.abs(t-.109))
    for j in range(12):
        foot+=noise(len(t),925,4100)*.031*np.exp(-418*np.abs(t-rng.uniform(.02,.2)))
    place(at/RATE,foot,(-1)**i*.28,"step%02d"%i,.05)

for j,at in enumerate([33.85,35.64,38.77,41.74,43.81,46.42]):
    pan=(-1)**j*.75
    for k in range(3):
        t=local(.24)
        pitch=2490+280*np.sin(j)+260*k+1040*np.sin(21*t+j*.8)
        chirp=np.sin(2*np.pi*np.cumsum(pitch)/R)*np.sin(np.pi*t/.24)**3
        place(at/RATE+.168*k,chirp*(.014+.006*j),pan,'bird%d'%j if k==0 else None,.29)

mix = np.tanh(1.92*mix)*.79
mix *= (np.clip(clock*20,0,1)*np.clip((60-clock)*2,0,1))[:,None]
dest=Path(sys.argv[1])
dest.mkdir(exist_ok=True,parents=True)
with wave.open(str(dest/"Genesis.wav"),"wb") as w:
    w.setparams((2,2,R,0,"NONE","not compressed"))
    w.writeframes(np.rint(32767*mix).astype("<i2").tobytes())
(dest/"cues.json").write_text(json.dumps(sorted(cues,key=lambda c:c["time"]),indent=2))
