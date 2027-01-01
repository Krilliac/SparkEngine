"""Procedural field recording for Verdant. Run with Python, numpy and scipy."""
import sys
import wave
from pathlib import Path
import numpy as np
from scipy.signal import butter, sosfilt

RATE = 48000
N = RATE * 48
rng = np.random.default_rng(35914)
t = np.arange(N) / RATE
mix = np.zeros((N, 2))


def ramp(a, b, x=t):
    u = np.clip((x-a)/(b-a), 0, 1)
    return u*u*(3-2*u)


def band(n, low, high):
    signal = sosfilt(butter(2, [low, high], fs=RATE, btype="band", output="sos"),
                     rng.standard_normal(n))
    return signal / np.std(signal)


def point(time, sound, pan):
    for ch, sign in enumerate((-1, 1)):
        start = round(time*RATE + max(0, -sign*pan*31))
        count = min(len(sound), N-start)
        if count > 0:
            mix[start:start+count, ch] += np.sqrt(.5 + sign*pan*.5)*sound[:count]


storm = ramp(15, 32)*(1-.42*ramp(42, 48))
falls = np.interp(t, [0, 10, 12, 21, 22, 31, 40, 48], [.14, .22, .32, .53, .45, .72, 1, .57])
breeze = .58+.15*np.sin(1.56*t)+.14*np.sin(2.31*t)+.12*np.sin(.415*t)
for ch in range(2):
    mix[:, ch] += (.008+.028*storm)*breeze*band(N, 58, 330)
    mix[:, ch] += .013*breeze*band(N, 740, 2600)
    mix[:, ch] += (.007+.026*falls)*band(N, 110, 960)
    mix[:, ch] += (.005+.018*falls)*band(N, 1250, 5800)
    mix[:, ch] += .019*storm*band(N, 3400, 13500)
    mix[:, ch] += .0038*(1-storm)*band(N, 5750, 6100)*(.65+.35*np.sin((31+ch)*t))

# Tropical canopy calls. Each has a changing pitch, breath and a distant reflection.
for start in [1.1, 3.6, 6.25, 8.4, 10.3, 13.6, 14.9, 18.1, 22.9, 46.3]:
    pan = rng.uniform(-.88, .88)
    base = rng.uniform(850, 3100)
    for i in range(rng.integers(2, 6)):
        u = np.arange(int(RATE*rng.uniform(.08, .19)))/RATE
        v = u/u[-1]
        f = base*(1+.25*np.sin(4*v+i*.83)+.015*np.sin(155*u))
        phase = np.cumsum(f)*(2*np.pi/RATE)
        call = .036*np.sin(np.pi*v)**1.6*(np.sin(phase)+.24*np.sin(phase*2.01)+.06*band(len(u), 1700, 4200))
        point(start, call, pan)
        point(start+.126, call*.18, -pan)
        start += u[-1]+rng.uniform(.028, .125)

# Bubble chirps in running water and sharp individual drops on broad leaves.
for time in rng.uniform(.05, 48, 3000):
    rain = storm[int(time*RATE)]
    if rng.random() > .17+.82*rain:
        continue
    u = np.arange(1680)/RATE
    f = rng.uniform(460, 4200)
    phase = 2*np.pi*f*u*(1+4*u)
    a = .018+rng.random()**3*.089
    point(time, a*(1-np.exp(-u*8500))*np.exp(-u*175) *
          (.65*np.sin(phase)+rng.normal(size=len(u))*(.23+.48*rain)), rng.uniform(-.95, .95))

# The two bolts precede their thunder by propagation delays at 343 m/s.
for start, pan in [(32.84, -.36), (40.96, .46)]:
    for k in range(8):
        u = np.arange(4*RATE)/RATE
        roll = band(len(u), 31, 120)+.34*band(len(u), 140, 630)*np.exp(-u*2)
        crack = .62*band(len(u), 850, 4500)*np.exp(-u*20)
        event = (.14/(1+.31*k))*(roll+crack)*(1-np.exp(-u*610))*np.exp(-u*1.45)
        point(start+.066*k**1.55, event, pan*np.cos(k*.72))

mix *= (ramp(0, .24)*(1-ramp(47.35, 48)))[:, None]
mix = .90*np.tanh(1.67*mix)
if not np.isfinite(mix).all() or np.max(abs(mix)) > .95 or np.min(np.std(mix.reshape(48, -1), axis=1)) < .005:
    raise RuntimeError("Invalid ambience")
with Path(sys.argv[1]).open("xb") as stream, wave.open(stream, "wb") as out:
    out.setparams((2, 2, RATE, N, "NONE", ""))
    out.writeframes(np.round(mix*32767).astype("<i2").tobytes())
print("48 kHz stereo ambience, peak", np.max(abs(mix)))
