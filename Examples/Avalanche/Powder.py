"""Generate Avalanche's 48-second location effects with NumPy and SciPy.

    python Powder.py OUT.wav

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
SOUND_SPEED = 330  # m/s in cold air
T = np.arange(SECONDS * 120 + 1) / 120  # camera and level controls
TIME = np.arange(FRAMES) / RATE
BRAKING = np.clip(T - 11, 0, 3)
CAT = -31 + 6*np.minimum(T, 11) + BRAKING*(6 - BRAKING)


def ease(a, b, t):
    u = np.clip((t - a) / (b - a), 0, 1)
    return u*u*(3 - 2*u)


def phase(hz):
    return np.cumsum(hz) * (TAU / RATE)


def hill(x, height, z):
    """Position above Snow.h's ground, in metres. +Z points downhill."""
    x, h, z = np.broadcast_arrays(x, height, z)
    base = np.where(z < 25, .56*(60 - z), .004*np.maximum(95 - z, 0)**2)
    relief = .32*np.sin(.085*x + .041*z) + .13*np.sin(.19*x - .116*z) + .065*np.sin(.317*x + .241*z)
    wall = np.maximum(np.abs(x) - 50, 0)**2 * (.016 + .0035*np.sin(.13*z + .1*x))
    return np.stack((x, base + relief + wall + h, z), axis=-1)


def camera():
    """Match the seven Camera shots in Avalanche.cpp, including the bank."""
    cuts = np.array([0, 8, 14, 21, 27, 34, 40, SECONDS])
    shot = np.searchsorted(cuts[1:-1], T, side="right")
    u = (T - cuts[shot]) / np.diff(cuts)[shot]
    eye = hill(np.choose(shot, [CAT - 10 + 7*u, -39 + 39*u, 55 + 5*u, -32 - 15*u, 25 - 11*u, 46 + 20*u, -47 + 27*u]),
               np.choose(shot, [1.7 + 2.2*u, 48 + 8*u, 32, 22 + 6*u, 6 + 24*u, 29 + 8*u, 27 - 15*u]),
               np.choose(shot, [109 + 5*u, -70 - 14*u, -50 + 81*u, 34 + 51*u, 114 + 27*u, 127 - 26*u, 135 - 21*u]))
    target = hill(np.choose(shot, [CAT - 1.3, 4, -4, 4, 2, 4, 0]),
                  np.choose(shot, [1.05, 8, 7, 5, 4, 4, 4 + 4*u]),
                  np.choose(shot, [105, -124, -91 + 87*u, -4 + 63*u, 78, 86, 78]))
    forward = target - eye
    forward /= np.linalg.norm(forward, axis=1, keepdims=True)
    right = np.cross([0, 1, 0], forward)
    right /= np.linalg.norm(right, axis=1, keepdims=True)
    roll = np.where(shot == 2, -.08, 0)[:, None]
    return eye, right*np.cos(roll) + np.cross(forward, right)*np.sin(roll)


class Valley:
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
        delta = hill(x, height, z) - self.eye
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

    def wind(self):
        # Long gusts over the saddle, with much faster spindrift and thin
        # bands of wind through the trees on opposite sides of the listener.
        gust = 1 + .35*self.gusts(1.67) + .2*self.gusts(.37)
        gust *= 1 - .54*ease(9.5, 10.96, T)*(1 - ease(11.3, 14, T))
        for side in (-1, 1):
            sweep = gust*(1 + .21*self.gusts(.54))
            air = .008*self.noise(TIME, 85, 330) + .004*self.noise(TIME, 430, 1800)
            air += .002*self.noise(TIME, 535 + 94*side, 597 + 94*side)
            self.add(0, air, .83*side, sweep)
            snow = .0027*self.noise(TIME, 2100, 8600)
            self.add(0, snow, .92*side, sweep**2*(1 + .6*self.gusts(.096)))

    def snowcat(self):
        # Six-cylinder four-stroke under fluctuating load. Only the close
        # pass is prominent. At the ridge cut the engine is ~200 m away.
        t = TIME[:12*RATE]
        pan, d = self.bearing(CAT - .7, 1.4, 105)
        load = 1 + .076*self.gusts(.91) + .024*self.gusts(.16)
        firing = phase(76*np.interp(t, T, load) + .95*self.noise(t, 2, 13))
        exhaust = .045*np.sin(firing) + .019*np.sin(2*firing - .9) + .012*np.sin(3*firing + .7)
        exhaust += .015*np.sin(.5*firing) + .014*self.noise(t, 60, 230)
        clatter = (.47 + .49*np.cos(firing))**4 * (1 + .3*np.sin(firing/6))
        exhaust += clatter*(.047*self.noise(t, 310, 980) + .019*self.noise(t, 1140, 3110))
        self.add(0, exhaust, pan, load*15/(5 + d)*(1 - ease(8, 11, T)))

        # Thirty shoes per loop on each belt. A worn pin squeaks once per
        # revolution. The snow under each shoe crushes in shorter grains.
        t = TIME[:9*RATE]
        loop = 4*1.82 + TAU*.48
        turn = TAU*6*t/loop
        for side in (-1, 1):
            pan, d = self.bearing(CAT + 1.82, .25, 105 + side*1.25)
            gain = (15/(5 + d))**1.5 * (1 - ease(8, 8.5, T))
            strike = (.5 + .5*np.cos(30*turn + .22*side))**6
            grit = .023*self.noise(t, 230, 630) + .015*self.noise(t, 1450, 6900)
            grit *= .45 + .7*np.abs(self.noise(t, 16, 130))
            self.add(0, grit*(.3 + strike), pan, gain)
            wear = (.5 + .5*np.cos(turn + 1.2*side))**46
            squeak = phase(1160 + 173*side + 242*wear + 28*self.noise(t, 5, 73))
            pin = np.sin(squeak) + .42*np.sin(2.13*squeak) + .65*self.noise(t, 960, 2950)
            self.add(0, .012*pin*wear, pan, gain*(1 + .68*self.gusts(.34)))

    def pressure(self, start, pan, level, hz):
        """Short compression followed by a low, dispersing rumble."""
        t = TIME[:2*RATE]
        pulse = phase(hz + 98*np.exp(-38*t) + 19*np.exp(-6*t))
        boom = (.19*np.sin(pulse) + .06*np.sin(2.8*pulse))*np.exp(-5.6*t)
        boom += .069*self.noise(t, 38, 154)*np.exp(-3.3*t)
        self.add(start, boom*ease(0, .008, t)*ease(0, .1, t[-1] - t), .34*pan, level)

    def fracture(self):
        # Follow the anisotropic release in SnowModel::Pack from the first
        # weak parcel to the two edges of the slab and up to its crown.
        t = TIME[:RATE]
        for x, z, strength in [(-7.5, -104.5, 1.25), (1, -106, .54), (-22, -100, .63),
                               (-6, -132, .82), (20, -112, .66), (-42, -117, .57),
                               (38, -102, .48), (46, -128, .66)]:
            release = 11 + .016*abs(x + 7.5) + .014*abs(z + 104.5)
            start, pan, d = self.arrival(release, x, 8, z)
            level = strength*90/(49 + d)
            crack = .135*self.noise(t, 690, 4720)*np.exp(-60*t)
            crack += .088*self.noise(t, 190, 800)*np.exp(-11*t)
            crack += .032*self.noise(t, 900, 2180)*np.exp(-5*t)
            self.add(start, crack*ease(0, .0011, t)*ease(0, .04, t[-1] - t), pan, level)
            self.pressure(start, pan, level, self.rng.uniform(34, 56))

    def slide(self):
        # Approximate front path through the observed centreline crossings
        # at -50, 0 and +50 m. Three broad sources move with the leading
        # edge. The outer lobes lag behind the main torrent.
        t = TIME[:34*RATE]
        for lane in (-1, 0, 1):
            clock = T - .44*abs(lane)
            z = np.interp(clock, [11, 17.8, 21.7, 25.2, 27.2, 28.25, 32, 41],
                          [-104.5, -50, 0, 50, 78, 90, 114, 126])
            pan, d = self.bearing(27*lane + 4*self.gusts(1.16), 3, z)
            heard = clock - d/SOUND_SPEED
            swell = np.interp(heard, [11, 12, 16, 20, 24, 27, 29, 31, 35, 40, 44],
                              [0, .12, .27, .49, .77, .99, 1, .83, .34, .072, 0])
            strength = swell*98/(57 + d)*(1 + .24*self.gusts(.48) + .15*self.gusts(.12))
            ground = .057*self.noise(t, 29, 89) + .035*self.noise(t, 93, 247)
            self.add(11, ground, .46*pan, strength)
            churn = .025*self.noise(t, 256, 820) + .012*self.noise(t, 840, 2130)
            churn *= .68 + .47*np.abs(self.noise(t, 4, 23))
            self.add(11, churn, pan, strength)
            spray = .009*self.noise(t, 1750, 6250) + .003*self.noise(t, 5800, 9800)
            self.add(11, spray, pan, strength*ease(14, 27, heard)*(1 + .48*self.gusts(.076)))

    def timber(self, start, pan, level, span, hz):
        """Bending fibres slip in a changing rhythm. Short splinters break
        away from the main fracture, progressively damping in the snow.
        """
        t = TIME[:round(span*RATE)]
        u = t/span
        slip = phase(8 + 34*u*u + 2*self.noise(t, 2, 14))
        bend = phase(hz*(1.21 - .69*u + .06*np.sin(slip) + .046*self.noise(t, 2, 18)))
        grain = np.sin(bend) + .51*np.sin(2.57*bend) + .31*np.sin(4.26*bend)
        grain += .66*self.noise(t, 121, 635) + .28*self.noise(t, 780, 1940)
        groan = grain*(.23 + (.5 + .5*np.cos(slip))**3)*np.sin(np.pi*u)
        self.add(start, groan, pan, .071*level)

        t = TIME[:round(.29*RATE)]
        for i in range(13):
            offset = 0 if i == 0 else self.rng.random()**2
            pitch = self.rng.uniform(218, 796)
            tap = TAU*pitch*t
            chip = (np.sin(tap) + .58*np.sin(2.76*tap) + .23*np.sin(5.41*tap))*np.exp(-35*t)
            chip += 1.42*self.noise(t, 1420, 5930)*np.exp(-84*t)
            chip *= ease(0, .0008, t)*ease(0, .036, t[-1] - t)
            weight = 1 if i == 0 else self.rng.uniform(.09, .38)*(1 - .56*offset)
            self.add(start + span*offset, chip, pan, .114*level*weight)

    def forest(self):
        # Selected Alpine::Forest positions, rounded to decimetres. Estimate
        # the tree onsets from the same centreline crossings as the roar,
        # including each fir's seeded delay and time to tip over.
        trees = [(-8.5, -51.3, 17.78, 1.44, True), (17.9, -48, 18.21, 1.12, False),
                 (12.4, -44.6, 18.49, 1.42, True), (28.4, -38.7, 18.96, 1.02, True),
                 (1.5, -25.1, 19.79, 1.07, False), (-12.1, -22.9, 20.05, 1.50, True),
                 (.3, -16.4, 20.50, 1.17, False), (-30.7, -7.6, 21.12, 1.13, True),
                 (-7.9, -7.9, 21.35, 1.55, False), (-16.4, 2.6, 21.88, 1.07, True),
                 (19.3, 13.5, 22.82, 1.56, True), (-20.7, 26.1, 23.63, 1.20, True),
                 (-28.6, 31.8, 24.13, 1.41, True), (.7, 38.3, 24.58, 1., True),
                 (-10.6, 46.6, 25.01, 1.15, False), (-20.3, 54, 25.78, 1.41, True),
                 (8.5, 61.7, 26.26, 1.22, True)]
        for x, z, when, fall, snaps in trees:
            start, pan, d = self.arrival(when, x, 2, z)
            weight = 103/(46 + d)
            self.timber(start, pan, weight*(1 if snaps else .46), fall*.69, self.rng.uniform(136, 312))
            # A softer second contact as the crown lands further downhill.
            start, pan, _ = self.arrival(when + fall, x, 3, z + 9)
            self.pressure(start, pan, .32*weight, self.rng.uniform(62, 101))

    def chalets(self):
        # Snow.h CheckSnow arrivals. The three hits are close together, but
        # the camera sees the west and east houses on opposite sides.
        for x, z, when, hz in [(-12, 78, 27.20, 55), (26, 73, 27.45, 43), (9, 90, 28.25, 36)]:
            start, pan, d = self.arrival(when, x, 2, z)
            level = 115/(40 + d)
            self.pressure(start, pan, 1.34*level, hz)
            self.timber(start, pan, 1.3*level, 1.33, hz*2.75)
            # Individual logs shift while the porch sinks and the roof loads.
            for lag, height, weight in [(.43, 1, .43), (.94, 6, .64), (1.61, 4, .36)]:
                start, pan, _ = self.arrival(when + lag, x, height, z)
                self.timber(start, pan, level*weight, .77, self.rng.uniform(93, 223))

        for when, x, z, weight in [(31.7, -12, 78, .46), (33.4, 26, 73, .37), (36.9, 9, 90, .26),
                                   (39.24, 26, 73, .17), (41.4, -12, 78, .16), (44.1, 9, 90, .071)]:
            start, pan, _ = self.arrival(when, x, 5, z)
            self.timber(start, pan, weight, 1.04, self.rng.uniform(93, 183))

    def finish(self):
        # Diffuse returns off the valley walls lose their high end with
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
            raise ValueError("Empty or invalid Avalanche mix")
        master = .8*np.tanh(master*(.15/rms))
        return np.rint(master*32767).astype("<i2")


def render(path):
    valley = Valley()
    valley.wind()
    valley.snowcat()
    valley.fracture()
    valley.slide()
    valley.forest()
    valley.chalets()
    pcm = valley.finish()
    with path.open("xb") as stream, wave.open(stream, "wb") as output:
        output.setparams((2, 2, RATE, FRAMES, "NONE", "not compressed"))
        output.writeframes(pcm.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    render(parser.parse_args().output)
