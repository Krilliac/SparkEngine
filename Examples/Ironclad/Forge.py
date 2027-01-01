"""Generate Ironclad's 48-second location effects with NumPy and SciPy.

    python Forge.py OUT.wav

All sources are synthesized here, without recordings or music. The destination
must be new. Output is stereo 48 kHz PCM16.
"""

import argparse
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import butter, sosfilt

RATE = 48_000
SECONDS = 48
FRAMES = SECONDS * RATE
TAU = 2 * np.pi
SOUND_SPEED = 343  # m/s
T = np.arange(SECONDS * 120 + 1) / 120  # camera and level controls
TIME = np.arange(FRAMES) / RATE


def ease(a, b, t):
    u = np.clip((t - a) / (b - a), 0, 1)
    return u*u*(3 - 2*u)


def phase(hz):
    return np.cumsum(hz) * (TAU / RATE)


SHOTS = [[0,8,[4,7,-3],[-2,13,-5],[0,8,-12],[0,12,-11],0.43],[8,14,[-8,2,10],[4,4,15],[0,6,-12],[0,6,-4],0.43],[14,21,[9,4,-1],[8,10,10],[0,4,-4],[0,8,5],0.58],[21,25,[-6,1,14],[-7,1.6,18],[-1,1.7,7],[-1,1.2,12],0.36],[25,30,[9,12,18],[6,7,23],[2.4,10.6,11],[2,9.5,11],0.39],[30,35,[-5,8,20],[-2,11,18],[0,10,11],[0,10,12],0.37],[35,38,[3,11,17],[2,10,16],[0,10,12],[0,10,12],0.38],[38,43,[6,4,27],[-6,3,34],[0,8,11],[0,6,12],0.52],[43,48,[-9,10,27],[-7,4,26],[0,3,13],[0,2.4,14],0.47]]


def camera():
    eye = np.empty((len(T), 3))
    target = np.empty_like(eye)
    for start, end, a, b, c, d, _ in SHOTS:
        sel = (T >= start) & (T <= end)
        u = (T[sel, None]-start)/(end-start)
        eye[sel] = a + u*np.subtract(b, a)
        target[sel] = c + u*np.subtract(d, c)
    right = np.cross([0, 1, 0], target-eye)
    return eye, right/np.linalg.norm(right, axis=1, keepdims=True)


class Foundry:
    def __init__(self):
        self.rng = np.random.default_rng(0xAC1E)
        self.audio = np.zeros((FRAMES, 2))
        self.eye, self.right = camera()

    def noise(self, t, low, high):
        band = butter(2, [low, high], btype="bandpass", fs=RATE, output="sos")
        sound = sosfilt(band, self.rng.standard_normal(len(t)))
        return sound / sound.std()

    def gusts(self, period):
        knots = np.arange(0, SECONDS + period, period)
        return np.interp(T, knots, self.rng.uniform(-1, 1, len(knots)))

    def bearing(self, x, height, z):
        delta = np.stack(np.broadcast_arrays(x, height, z), axis=-1) - self.eye
        distance = np.linalg.norm(delta, axis=1)
        pan = np.sum(delta*self.right, axis=1) / np.maximum(.1, distance)
        return .96*pan, distance

    def arrival(self, when, x, height, z):
        # Use the shot at emission for distance. A cut must not trigger a
        # second report of the same collision or cancel a report in flight.
        pan, distance = self.bearing(x, height, z)
        d = np.interp(when, T, distance)
        start = when + d / SOUND_SPEED
        return start, np.interp(start, T, pan), d

    def add(self, start, sound, pan, level=1):
        # Equal-power pan. Crossfade changes of perspective, leaving the
        # waveform untouched so that short cracks retain their leading edge.
        i = round(start*RATE)
        j = min(i + len(sound), FRAMES)
        for side, sign in enumerate((-1, 1)):
            gain = level*np.sqrt(.5 + .5*sign*pan)
            if np.ndim(gain):
                gain = np.interp(TIME[i:j], T, gaussian_filter1d(gain, 4))
            self.audio[i:j, side] += sound[:j-i]*gain

    def slam(self, when, xyz, gain, hz, tail):
        start, pan, dist = self.arrival(when, *xyz)
        print(f"impact {when} arrives {start:.5f} s")
        t = TIME[:round(RATE*tail)]
        # Damped resonances of flexing sheet metal and a much shorter contact crack.
        body = np.sin(phase(hz*(1+1.2*np.exp(-25*t)))) * np.exp(-5*t/tail)
        body += .6*self.noise(t, 32, 125)*np.exp(-6*t/tail)
        for i in [2.7, 4.13, 7.81, 12.34]:
            body += .16*np.sin(TAU*i*hz*t)*np.exp(-t*(3+i)/tail)
        body += self.noise(t, 600, 8100)*np.exp(-t*60)
        self.add(start, body*ease(0,.001,t), pan, gain*16/(9+dist))
        for i in range(12):
            tt = TIME[:RATE//4]
            shard = np.sin(TAU*tt*self.rng.uniform(740,4600))*np.exp(-tt*36)
            self.add(start+.08+self.rng.random()*tail*.8, shard, self.rng.uniform(-.95,.95), .11*gain)

    def drive(self):
        t = TIME
        for side in [-1,1]:
            self.add(0, self.noise(t,64,620), side*.8, .029*(1+.3*self.gusts(.72)))
        pan, d = self.bearing(0, 9, np.clip(-12+(T-9)*1.5,-12,10.5))
        load = ease(.7,6,t)*(1-ease(36,39,t))
        rotor = phase(30+65*load+28*ease(31,39,t)+.9*np.sin(t*7))
        self.add(0,(np.sin(rotor)+.49*np.sin(rotor*3.08)+.29*np.sin(rotor*11))*load,pan,1.65/(6+d))
        for k in range(8):
            x = -1.65 if k%2 else 1.65
            z = -9+3*k
            when = 10+2*k
            u = TIME[:2*RATE]
            pressure = ease(0,.23,u)*(1-ease(1.25,1.82,u))
            piston = .24*self.noise(u,510,3120)+.22*np.sin(phase(192+210*pressure))
            self.add(when-1.78,piston*pressure,self.bearing(x,4,z)[0],.43)
            self.slam(when,(x,.2,z),.82,47+k%3,1.7)
        for when in (1.1,2.5,4,6.5):
            self.slam(when,(3,9,-12),.36,87,1.3)
            u = TIME[:2*RATE]
            self.add(when,.1*self.noise(u,920,4800)*np.exp(-2*u),-.58)
        for when, xyz in [(26,(3.6,10.9,11.8)),(31,(0,10,12.85)),(36,(0,10,12.85))]:
            u = TIME[:round(.38*RATE)]
            self.add(when-.38,.24*np.sin(phase(1890-3900*u))*ease(0,.3,u),.6)
            self.slam(when,xyz,1.13,64,2)
        u = TIME[:3*RATE]
        self.add(36,.31*np.sin(phase(330+143*u*u))*ease(0,2,u)*(1-ease(2.7,2.93,u)),0)
        self.slam(39,(0,10,12.85),2.5,34,4.5)
        u = TIME[:8*RATE]
        self.add(39.06,self.noise(u,48,1770)*.39*np.exp(-.64*u),0)
        self.slam(41.8,(0,1,12),1.2,46,2.4)
        self.slam(43.7,(-3,1,11),.52,79,1.5)

    def finish(self):
        # Diffuse returns off the hangar walls lose their high end with
        # distance. Keep the bass coherent when folded down to mono.
        lowpass = butter(2, 1850, btype="lowpass", fs=RATE, output="sos")
        reflected = sosfilt(lowpass, self.audio, axis=0)
        for delay, weight in [(.087, .14), (.176, .097), (.325, .069), (.514, .048), (.813, .031)]:
            frames = round(delay*RATE)
            self.audio[frames:] += weight*reflected[:-frames, ::-1]
        highpass = butter(2, 26, btype="highpass", fs=RATE, output="sos")
        master = sosfilt(highpass, self.audio, axis=0)
        master *= (ease(0, .27, TIME)*ease(0, 3.4, TIME[-1] - TIME))[:, None]
        rms = np.sqrt(np.mean(master**2))
        if not np.isfinite(rms) or rms == 0:
            raise ValueError("Empty or invalid Ironclad mix")
        master = .8*np.tanh(master*(.15/rms))
        return np.rint(master*32767).astype("<i2")


def render(path):
    hall = Foundry()
    hall.drive()
    pcm = hall.finish()
    with path.open("xb") as stream, wave.open(stream, "wb") as output:
        output.setparams((2, 2, RATE, FRAMES, "NONE", "not compressed"))
        output.writeframes(pcm.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    render(parser.parse_args().output)
