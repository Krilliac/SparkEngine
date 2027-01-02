"""Generate Ironclad's 48-second location effects with NumPy and SciPy.

    python Forge.py OUT.wav

All sources are synthesized here, without recordings or music. The destination
must be new. Output is stereo 48 kHz PCM16.
"""

import argparse
import sys
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import butter, sosfilt

sys.dont_write_bytecode = True
from Thermal import sample

RATE = 48_000
SECONDS = 48
FRAMES = SECONDS * RATE
TAU = 2 * np.pi
SOUND_SPEED = 343  # m/s
T = np.arange(SECONDS * 120 + 1) / 120  # camera and level controls
TIME = np.arange(FRAMES) / RATE
CORE = (0, 10, 12.4)
CUTS = ((26, (3.6, 10.9, 11.88)), (31, (.48, 10.36, 12.87)), (36, CORE))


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
        self.heat, self.melt, self.pressure, self.steam, self.front = np.array([sample(s) for s in T]).T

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
        if i >= FRAMES:
            return
        j = min(i + len(sound), FRAMES)
        for side, sign in enumerate((-1, 1)):
            gain = level*np.sqrt(.5 + .5*sign*pan)
            if np.ndim(gain):
                gain = np.interp(TIME[i:j], T, gaussian_filter1d(gain, 4))
            self.audio[i:j, side] += sound[:j-i]*gain

    def reflections(self, when, xyz, sound, level):
        # Image sources across the sheet walls, closed end doors and roof
        # in Foundry.h. These arrive before the diffuse tail of the room.
        x, y, z = xyz
        images = [(-44-x, y, z), (44-x, y, z), (x, y, -64-z), (x, y, 104-z), (x, 52-y, z)]
        reflected = sosfilt(butter(2, 2600, fs=RATE, output="sos"), sound)
        for image in images:
            start, pan, distance = self.arrival(when, *image)
            self.add(start, reflected, pan, level*6.5/(9+distance))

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
        body *= ease(0, .001, t)*ease(tail, .88*tail, t)
        level = gain*16/(9+dist)
        self.add(start, body, pan, level)
        self.reflections(when, xyz, body, gain)
        # Granular floor contact under the sole, then backlash as the
        # suspension bottoms out. Upper-body hits shed ringing fasteners.
        ground = xyz[1] < 2
        u = TIME[:RATE//2]
        if ground:
            grit = self.noise(u, 240, 4100)*(.53+.42*np.sin(phase(53+9*self.noise(u, 4, 80))))
            self.add(start+.012, grit*ease(0, .035, u)*np.exp(-8*u), pan, .31*level)
            latch = self.noise(u, 170, 880)*np.exp(-22*u) + np.sin(TAU*113*u)*np.exp(-18*u)
            self.add(start+.117, latch, pan, .19*level)
        for _ in range(7 if ground else 15):
            freq = self.rng.uniform(220, 1150) if ground else self.rng.uniform(490, 3300)
            shard = np.sin(TAU*freq*u) + .45*np.sin(TAU*freq*2.39*u)
            shard += self.noise(u, 610, 5700)*np.exp(-190*u)
            shard *= np.exp(-u*self.rng.uniform(19, 61))
            p = np.clip(pan+self.rng.uniform(-.56, .56), -.96, .96)
            self.add(start+.07+self.rng.random()**2*tail*.8, shard, p, self.rng.uniform(.022, .094)*level)

    def machinery(self):
        for side in (-1, 1):
            self.add(0, self.noise(TIME, 64, 620), side*.8, .029*(1+.3*self.gusts(.72)))
        # Follow the acceleration and brake intervals from MechRig::PoseAt.
        launch, brake = np.clip(T-8, 0, 2), np.clip(T-23.5, 0, 1)
        z = -12 + .375*launch**2 + 1.5*np.clip(T-10, 0, 13.5) + 1.5*brake*(1-.5*brake)
        pan, distance = self.bearing(0, 7+3*ease(1.4, 6.65, T), z)
        t = TIME[:36*RATE]
        run = ease(1.4, 6.65, t)*(1-ease(31, 33.2, t))
        # Uneven shaft torque, twin pump lobes and bearing noise. When
        # circulation fails the unloaded impeller coasts to a stop.
        load = ease(8, 10, t)*(1-ease(23.5, 25, t))
        shaft = phase(19 + 25*run + 3.5*load + np.interp(t, T, self.gusts(.19)))
        lobes = np.sin(2*shaft+.14*np.sin(shaft)) + .34*np.sin(6*shaft)
        engine = (.79*lobes + .33*np.sin(shaft) + .31*self.noise(t, 72, 295))*run
        whirr = np.sin(13*shaft+.8*np.sin(shaft)) + .38*np.sin(26*shaft)
        engine += (.14*whirr + .18*self.noise(t, 420, 1270))*run*(.56+.44*load)
        self.add(0, engine, pan, 2.1/(6+distance))
        for when in (1.1, 2.5, 4, 6.5):
            self.slam(when, (3, 9, -12), .36, 87, 1.3)
        # Four hydraulic cradle arms slew independently out of the shot.
        u = TIME[:round(4.9*RATE)]
        for side in (-1, 1):
            for offset, height, depth in ((0, 11.5, -14.8), (.75, 9.48, -10.15)):
                start = (1.35 if side > 0 else 1.) + offset
                fold = ease(start, start+4.9, T)
                arm, d = self.bearing(side*(6.26+5.49*fold), height+(16.65-height)*fold, depth)
                speed = np.sin(np.pi*u/4.9)
                hydraulic = self.noise(u, 330, 960) + .48*np.sin(phase(115+86*speed))
                vent = self.noise(u, 1350, 4900)*np.exp(-4*u)
                self.add(start, hydraulic*speed + 2*vent, arm, .61/(6+d))

    def stride(self, k):
        when, x, z = 10+2*k, (-1.65 if k%2 else 1.65), -9+3*k
        start = when-1.82
        pos = ease(start+.06*1.82, start+.96*1.82, T)
        prior = -12 if k < 2 else z-6
        pan, distance = self.bearing(x, 4, prior+(z-prior)*pos)
        t = TIME[:round(1.82*RATE)]
        # The reduction gear bites hardest on lift, runs up during swing
        # and unloads just before the contact patch locks to the floor.
        lift = ease(0, .16, t)*(1-ease(.48, 1.06, t))
        brake = ease(.97, 1.51, t)*(1-ease(1.58, 1.81, t))
        torque = lift+.73*brake
        speed = np.sin(np.pi*t/1.82)
        shaft = phase((7.4+13*speed)*(1+.017*x) + .27*self.noise(t, 8, 30))
        mesh = 19*shaft + .55*np.sin(shaft)
        teeth = np.sin(mesh) + .35*np.sin(2*mesh) + .21*np.sin(3*mesh)
        chatter = self.noise(t, 149, 735)*(.56+.42*np.cos(shaft))
        piston = self.noise(t, 830, 3660)*(.81*lift+.47*brake)
        gear = (.58*teeth+chatter)*(.58*speed+.64*torque) + piston
        self.add(start, gear, pan, 1.82/(7+distance))
        self.slam(when, (x, .2, z), .82, 47+k%3, 1.7)

    def cutter(self, when, xyz):
        # The entire column ignites at once. No projectile pitch sweep.
        # Place the electrical current along the beam and the burn at the
        # target. The break in the plate travels to the listener separately.
        start = when-.32
        t = TIME[:round(.41*RATE)]
        on = ease(0, .0015, t)*(1-ease(.407, .41, t))
        source = np.array((-8, 13, 42))
        axis = self.bearing(*(source+.63*(np.array(xyz)-source)))[0]
        target, distance = self.bearing(*xyz)
        current = phase(643 + 11*self.noise(t, 16, 63))
        core = .22*np.sin(current) + .078*np.sin(2*current) + .17*self.noise(t, 205, 570)
        self.add(start, core*on, axis)
        # A turbulent sheath stays audible between the individual arcs.
        arc = self.noise(t, 2230, 7820)*(.15+.035*self.noise(t, 17, 134))
        burn = self.noise(t, 690, 2380)*(.06+.18*ease(0, .32, t))
        self.add(start, (arc+burn)*on, target, 15/(8+distance))
        for _ in range(38):
            i = int(self.rng.random()*(len(t)-1))
            u = t[:min(1100, len(t)-i)]
            if len(u) < 16:
                continue
            spark = self.noise(u, 2700, 11200)*np.exp(-u*self.rng.uniform(230, 810))
            pan = np.clip(np.interp(start+t[i], T, target)+self.rng.uniform(-.32, .32), -.97, .97)
            self.add(start+t[i], spark*on[i:i+len(u)], pan, self.rng.uniform(.17, .48))
        self.slam(when, xyz, 1.13, 64, 2)

    def buckle(self, start, pan, level):
        # Stick/slip as a panel folds. Each noisy bite excites the same
        # bending modes, which detune as the free span of metal changes.
        t = TIME[:round(.61*RATE)]
        stress = np.maximum(0, .51+self.noise(t, 13, 45))
        strain = phase(self.rng.uniform(105, 230)*(1+.12*stress-.32*t))
        groan = np.sin(strain) + .47*np.sin(2.67*strain) + .36*np.sin(5.73*strain)
        grind = self.noise(t, 430, 3150) + .45*self.noise(t, 83, 260)
        envelope = ease(0, .012, t)*ease(.61, .22, t)*np.exp(-4*t)
        self.add(start, (groan+grind)*stress*envelope, pan, level)

    def meltdown(self):
        t = TIME[:8*RATE]
        clock = 31+t
        heat, melt, pressure, steam = (np.interp(clock, T, curve) for curve in
                                      (self.heat, self.melt, self.pressure, self.steam))
        pan, d = self.bearing(*CORE)
        # Break the coolant circuit. The high-pressure jets sputter against
        # the casing while the impeller slows and vapour pockets collapse.
        for side in (-1, 1):
            port = self.bearing(1.32*side, 10, 12)[0]
            leak = self.noise(t, 1680, 8370)*(.71+.19*self.noise(t, 5, 46))
            flow = (.17*np.exp(-t*1.3)+.037+.25*steam)*ease(.07, .15, t)
            self.add(31, leak*flow, port, 10/(7+d))
        churn = .65*self.noise(t, 51, 260)+.38*self.noise(t, 409, 1360)
        pockets = np.maximum(.02, .65+.41*self.noise(t, 3, 16))
        self.add(31, churn*pockets*(.18*heat+.24*melt), pan, 12/(7+d))
        for offset in (0.13, .41, 1.88, 3.56, 5.14, 5.95, 6.58, 7.04, 7.38):
            start, p, _ = self.arrival(31+offset, self.rng.uniform(-1.9, 1.9), 10, 12)
            self.buckle(start, p, .18+.31*np.interp(31+offset, T, self.pressure))
        # Steam forced through the narrowing relief slot excites a pair
        # of ragged resonances. The shell underneath them starts to heave.
        surge = ease(36, 37.1, clock)
        whistle = phase(690+1440*pressure+82*self.noise(t, 8, 48))
        vent = np.sin(whistle)+.36*np.sin(1.57*whistle)+.63*self.noise(t, 1100, 3300)
        heave = self.noise(t, 36, 108)*(.68+.29*np.sin(phase(4+10*pressure)))
        self.add(31, (.27*vent+.48*heave)*surge*pressure, pan, 14/(7+d))

    def rupture(self):
        start, pan, distance = self.arrival(39, *CORE)
        self.slam(39, CORE, 2.5, 34, 4.5)
        # A short positive front followed by rarefaction and a much longer
        # expanding jet. Evaluate the table on the retarded source clock.
        t = TIME[:8*RATE]
        front = np.interp(39+t, T, self.front)
        wave = (1-front/7)*np.exp(-front/7)
        snap = self.noise(t, 250, 4900)*np.exp(-front/18)
        blast = (2.4*wave+.84*snap)*ease(0, .0006, t)
        self.add(start, blast, pan)
        self.reflections(39, CORE, blast[:RATE], 1)
        steam = np.interp(39+t, T, self.steam)
        fall = ease(39.18, 41.73, T)
        for side in (-1, 1):
            vent = self.bearing(side*(1+3*fall), 10-8*fall, 12.4+2*fall)[0]
            spray = .29*self.noise(t, 53, 475)+.14*self.noise(t, 580, 3090)
            spray *= (.91+.16*self.noise(t, 3, 19))*steam*ease(8, 6, t)
            self.add(start, spray, vent, 18/(8+distance))
        # The chassis peels open and sags, then hits the floor in two parts.
        for offset, x in ((.04, -1), (.16, 2), (.36, -3), (.92, 1), (1.51, -2), (2.22, 3), (3.31, -2)):
            at, p, d = self.arrival(39+offset, x, max(1, 10-3*offset), 13)
            self.buckle(at, p, 12/(8+d))
        self.slam(41.8, (0, 1, 12), 1.2, 46, 2.4)
        self.slam(43.7, (-3, 1, 11), .52, 79, 1.5)
        # Ejected liquid reaches the floor in staggered showers. Small
        # spatters hiss on the wet slab as the large inclusions ring out.
        u = TIME[:RATE//3]
        for _ in range(146):
            when = 39.62+7.48*self.rng.random()**1.7
            at, p, d = self.arrival(when, self.rng.uniform(-11, 11), .1, self.rng.uniform(8, 23))
            molten = np.interp(when-.62, T, self.melt)
            spit = self.noise(u, 2350, 10700)*np.exp(-u*self.rng.uniform(21, 83))
            tick = np.sin(TAU*u*self.rng.uniform(480, 3840))*np.exp(-u*44)
            self.add(at, (.4+molten)*spit + tick, p, self.rng.uniform(.58, 2.2)/(7+d))

    def drive(self):
        self.machinery()
        for step in range(8):
            self.stride(step)
        for when, target in CUTS:
            self.cutter(when, target)
        self.meltdown()
        self.rupture()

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
        # Brief subjective loss of sound, including delayed room returns.
        # Restore the bus just as the shell rupture reaches this shot.
        at, _, _ = self.arrival(39, *CORE)
        hush = ease(38.71, 38.915, TIME)*(1-ease(at-.006, at, TIME))
        master *= (1-.97*hush)[:, None]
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
