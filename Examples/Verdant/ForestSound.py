"""Procedural field recording for Verdant. Run with Python, NumPy and SciPy.

    python ForestSound.py --stems Verdant.stems.wav   # live and offline Audio.h mixer
    python ForestSound.py Verdant.wav                 # original fixed first cut
"""
import argparse
import wave
from pathlib import Path
import numpy as np
from scipy.signal import butter, sosfilt

RATE = 48000
N = RATE * 48
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
parser.add_argument("--stems", action="store_true", help="Bake the unpositioned sources for Audio.h")
args = parser.parse_args()
rng = np.random.default_rng(35914)
t = np.arange(N) / RATE
# Seven independent source pairs in Audio.h order. The last pair is one
# mono track per bolt, at the flash time. The mixer applies the travel time.
WIND, RAIN, INSECTS, FALLS, STREAM, BIRDS, THUNDER = range(0, 14, 2)
mix = np.zeros((N, 14), dtype=np.float32, order="F") if args.stems else np.zeros((N, 2))


def ramp(a, b, x=t):
    u = np.clip((x-a)/(b-a), 0, 1)
    return u*u*(3-2*u)


def band(n, low, high):
    signal = sosfilt(butter(2, [low, high], fs=RATE, btype="band", output="sos"),
                     rng.standard_normal(n))
    return signal / np.std(signal)


def point(time, sound, pan, pair):
    if args.stems:
        start = round(time * RATE)
        count = min(len(sound), N - start)
        if count > 0:
            mix[start:start + count, pair + int(pan > 0)] += sound[:count]
        return
    for ch, sign in enumerate((-1, 1)):
        start = round(time*RATE + max(0, -sign*pan*31))
        count = min(len(sound), N-start)
        if count > 0:
            mix[start:start+count, ch] += np.sqrt(.5 + sign*pan*.5)*sound[:count]


storm = ramp(15, 32)*(1-.42*ramp(42, 48))
falls = np.interp(t, [0, 10, 12, 21, 22, 31, 40, 48], [.14, .22, .32, .53, .45, .72, 1, .57])
breeze = .58+.15*np.sin(1.56*t)+.14*np.sin(2.31*t)+.12*np.sin(.415*t)
for ch in range(2):
    if args.stems:
        # Bake modulation, not shot-specific envelopes. Dry/wet, wind,
        # altitude and proximity are applied to these same sounds at runtime.
        mix[:, WIND + ch] = breeze * (.012 * band(N, 58, 330) + .011 * band(N, 740, 2600))
        mix[:, RAIN + ch] = .019 * band(N, 3400, 13500)
        mix[:, INSECTS + ch] = .0038 * band(N, 5750, 6100) * (.65 + .35 * np.sin((31 + ch) * t))
        mix[:, FALLS + ch] = .032 * band(N, 110, 960) + .021 * band(N, 1250, 5800)
        mix[:, STREAM + ch] = .008 * band(N, 210, 960) + .007 * band(N, 1350, 6500)
        continue
    mix[:, ch] += (.008+.028*storm)*breeze*band(N, 58, 330)
    mix[:, ch] += .013*breeze*band(N, 740, 2600)
    mix[:, ch] += (.007+.026*falls)*band(N, 110, 960)
    mix[:, ch] += (.005+.018*falls)*band(N, 1250, 5800)
    mix[:, ch] += .019*storm*band(N, 3400, 13500)
    mix[:, ch] += .0038*(1-storm)*band(N, 5750, 6100)*(.65+.35*np.sin((31+ch)*t))

# Tropical canopy calls. Each has a changing pitch, breath and a distant reflection.
calls = [1.1, 3.6, 6.25, 8.4, 10.3, 13.6, 14.9, 18.1, 22.9, 46.3]
if args.stems:
    calls.extend([25.8, 29.4, 33.7, 36.8, 39.1, 42.7, 44.6])
for start in calls:
    pan = rng.uniform(-.88, .88)
    base = rng.uniform(850, 3100)
    for i in range(rng.integers(2, 6)):
        u = np.arange(int(RATE*rng.uniform(.08, .19)))/RATE
        v = u/u[-1]
        f = base*(1+.25*np.sin(4*v+i*.83)+.015*np.sin(155*u))
        phase = np.cumsum(f)*(2*np.pi/RATE)
        call = .036*np.sin(np.pi*v)**1.6*(np.sin(phase)+.24*np.sin(phase*2.01)+.06*band(len(u), 1700, 4200))
        point(start, call, pan, BIRDS)
        point(start+.126, call*.18, -pan, BIRDS)
        start += u[-1]+rng.uniform(.028, .125)

# Bubble chirps in running water and sharp individual drops on broad leaves.
for time in rng.uniform(.05, 48, 3000):
    rain = float(rng.random() > .17) if args.stems else storm[int(time*RATE)]
    if not args.stems and rng.random() > .17+.82*rain:
        continue
    u = np.arange(1680)/RATE
    f = rng.uniform(460, 4200)
    phase = 2*np.pi*f*u*(1+4*u)
    a = .018+rng.random()**3*.089
    point(time, a*(1-np.exp(-u*8500))*np.exp(-u*175) *
          (.65*np.sin(phase)+rng.normal(size=len(u))*(.23+.48*rain)), rng.uniform(-.95, .95),
          RAIN if rain else STREAM)

# The two bolts precede their thunder by propagation delays at 343 m/s.
for start, pan in ([(32., -1.), (40.5, 1.)] if args.stems else [(32.84, -.36), (40.96, .46)]):
    for k in range(8):
        u = np.arange(4*RATE)/RATE
        roll = band(len(u), 31, 120)+.34*band(len(u), 140, 630)*np.exp(-u*2)
        crack = .62*band(len(u), 850, 4500)*np.exp(-u*20)
        event = (.14/(1+.31*k))*(roll+crack)*(1-np.exp(-u*610))*np.exp(-u*1.45)
        point(start+.066*k**1.55, event, pan if args.stems else pan*np.cos(k*.72), THUNDER)

if args.stems:
    # Headroom for summing the thunder reflections. Invert this in Audio.h.
    mix[:, THUNDER:] *= .5
    if not np.isfinite(mix).all() or np.max(abs(mix)) >= 1 or np.min(np.std(mix, axis=0)) < .0001:
        raise RuntimeError("Invalid or missing source")
else:
    mix *= (ramp(0, .24)*(1-ramp(47.35, 48)))[:, None]
    mix = .90*np.tanh(1.67*mix)
    if not np.isfinite(mix).all() or np.max(abs(mix)) > .95 or np.min(np.std(mix.reshape(48, -1), axis=1)) < .005:
        raise RuntimeError("Invalid ambience")
with args.output.open("xb") as stream, wave.open(stream, "wb") as out:
    out.setparams((mix.shape[1], 2, RATE, N, "NONE", ""))
    for start in range(0, N, RATE):
        out.writeframesraw(np.round(mix[start:start + RATE] * 32767).astype("<i2").tobytes())
print("48 kHz", mix.shape[1], "channels, peak", np.max(abs(mix)))
