"""Original procedural stereo location sound for Inferno. Run python Rain.py Inferno.wav."""
import sys
import wave

import numpy as np
from scipy.signal import butter, sosfilt

RATE = 48000
RNG = np.random.default_rng(80860)
FRAME = np.arange(RATE * 48) / RATE
OUT = np.zeros((len(FRAME), 2))
# First ground contact from the GPU burn timeline and the hinged tree motion.
IMPACTS = (15.7425, 23.6049, 27.3456)


def ease(x):
    u = np.clip(x, 0, 1)
    return u*u*(3-2*u)


def band(n, low, high):
    filt = butter(3, [low, high], fs=RATE, btype="bandpass", output="sos")
    samples = sosfilt(filt, RNG.standard_normal(n))
    return samples / samples.std()


def eye(t):
    if t < 9:
        return -18+.94*t, 2.3+.24*t, -24+.74*t
    if t < 17:
        u = t-9
        return -3+.76*u, 1.3+.24*u, -12-.48*u
    if t < 25:
        u = t-17
        return 19+1.6*u, 21+.93*u, -24+1.22*u
    if t < 34:
        u = t-25
        return 6+1.48*u, 2.6+.26*u, -15-.34*u
    u = t-34
    return 39-u*1.1, 8+u*1.51, -22-u*.84


def scatter(start, signal, pan):
    offset = round(start*RATE)
    for channel, side in enumerate((-1, 1)):
        i = max(0, offset-round(side*pan*14))
        n = min(len(signal), len(OUT)-i)
        if n > 0:
            OUT[i:i+n,channel] += signal[:n]*np.sqrt(1+side*pan)


def event(t, xyz, thunder=False, gain=1):
    delta = np.array(xyz)-eye(t)
    arrival = t+np.linalg.norm(delta)/343
    print(f"impact {t:.4f} arrives {arrival:.5f} s")
    pan = np.clip(delta[0]/np.linalg.norm(delta), -.75, .75)
    s = np.arange(RATE*(7 if thunder else 3))/RATE
    if thunder:
        rumble = band(len(s), 28, 103) + .42*band(len(s), 87, 310)
        wavefront = 2*band(len(s), 170, 7500)*np.exp(-s*15)
        wavefront += rumble*np.exp(-s*.64)*(1+.32*np.cos(8*s))
    else:
        # Loading fibres, then a sharp split, a bass thump and branch chatter.
        bend = band(len(s), 180, 510)*(.4+.6*np.sin(63*s+s*s*60)**6)
        scatter(arrival-1.18, .45*bend*ease(s*2)*ease((1.18-s)*16), pan)
        wavefront = 2.1*band(len(s), 39, 138)*np.exp(-6*s)
        wavefront += 1.24*band(len(s), 240, 4500)*np.exp(-s*14)
        for _ in range(34):
            scatter(arrival+RNG.uniform(.02, .98), band(3500, 530, 8500)*np.exp(-np.arange(3500)/490)*.47, pan)
    for lag, strength, side in [(0, 1, pan), (.14, .31, -.58), (.39, .22, .7), (.63, .13, -.62)]:
        scatter(arrival+lag, gain*strength*wavefront*ease(s*900), side)


def main(path):
    assert 5 < IMPACTS[0] < IMPACTS[1] < IMPACTS[2] < 39
    t = FRAME
    rain = ease((t-34)/3)*(1-.68*ease((t-41)/7))
    fire = ease((t-5)/6)*(1-ease((t-34)/5))
    for side in (0, 1):
        n = len(t)
        gust = .63+.18*np.cos(.78*t)+.15*np.sin(t*1.76+side)
        OUT[:,side] += (.055+.11*gust)*(band(n, 90, 390)+.21*band(n, 780, 2600))
        OUT[:,side] += fire*(.26*band(n, 48, 230)+.095*band(n, 520, 4500))*(.8+.24*np.sin(t*3+side))
        OUT[:,side] += rain*(.15*band(n, 880, 10400)+.13*band(n, 210, 740))
        OUT[:,side] += .23*band(n, 2300, 9100)*np.exp(-((t-36.5)/2.1)**2)
    for _ in range(2900):
        onset = RNG.uniform(5.1, 39)
        s = np.arange(1900)/RATE
        a = fire[int(onset*RATE)]*.86*RNG.random()**3
        scatter(onset, a*RNG.standard_normal(len(s))*np.exp(-s*RNG.uniform(95, 460)), RNG.uniform(-.9,.9))
    for _ in range(3300):
        onset = RNG.uniform(34, 48)
        s = np.arange(1200)/RATE
        f = RNG.uniform(750, 4600)
        a = rain[int(onset*RATE)]*.4*RNG.random()
        scatter(onset, a*np.sin(2*np.pi*f*s*(1+8*s))*np.exp(-s*252), RNG.uniform(-.9,.9))
    event(5, (-10,12,0), True)
    event(34.5, (50,20,64), True, .52)
    for impact,x in zip(IMPACTS, (-10,3,12)):
        event(impact, (x,1,0))
    mix = np.tanh(OUT*.38)*(ease(t/.38)*ease((t[-1]-t)/1.1))[:,None]
    pcm = np.rint(26000*mix/np.max(np.abs(mix))).astype("<i2")
    with wave.open(open(path, "xb"), "wb") as wav:
        wav.setparams((2,2,RATE,len(t),"NONE",""))
        wav.writeframes(pcm.tobytes())


if __name__ == "__main__":
    main(sys.argv[1])
