"""Render the Sanctuary camera tour's original coastal ambience and foley.

    python Coast.py OUT.wav

Requires NumPy and SciPy. All sounds are synthesized, without samples or music.
The output is a new 48 second stereo PCM16 WAV at 48 kHz.
"""

import argparse
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import butter, oaconvolve, sosfilt

RATE = 48_000
SECONDS = 48
SAMPLES = RATE * SECONDS
TAU = 2 * np.pi
# Geometry and weather controls at 120 Hz. Interpolate gains at audio rate.
T = np.arange(SECONDS * 120 + 1) / 120
TIME = np.arange(SAMPLES) / RATE


def smooth(a, b, t):
    u = np.clip((t - a) / (b - a), 0, 1)
    return u * u * (3 - 2 * u)


def phase(hz):
    return np.cumsum(hz) * (TAU / RATE)


def camera():
    """Eye and horizontal right vector from Sanctuary.cpp Camera()."""
    cuts = np.array([0, 8, 14, 20, 26, 33, 40, SECONDS])
    shot = np.searchsorted(cuts[1:-1], T, side="right")
    u = (T - cuts[shot]) / np.diff(cuts)[shot]
    x = np.choose(shot, [.65 - .8*u, -1.25 - 3.6*u, .84 + .67*u, 4.95 - 3.75*u,
                         -1.6 + 4.45*u, 5.18 - 6.25*u, .05 - 1.37*u])
    y = np.choose(shot, [1.46 + .09*u, 1.12 - .34*u, 1.62 - .46*u, 1.38,
                         1.41 - 1.03*u, 1.18 - .62*u, 1.49])
    z = np.choose(shot, [-4.72 + 3.5*u, 2.59 - .92*u, 1.16 - .54*u, 1.45 + 1.68*u,
                         5.1 + 4.73*u, 13.22 - 1.65*u, 5.8 - 3.3*u])
    dx = np.choose(shot, [-1.32 + 1.65*u, -4.2, 3.64 - .61*u, 5.48 - 4.32*u,
                          3.55, -.63, .38 - 3.61*u]) - x
    dz = np.choose(shot, [3.8, -1.19, -.93, 4.75, 18.4, 1.88, -2.55]) - z
    length = np.hypot(dx, dz)
    return x, y, z, dz / length, -dx / length


class Coast:
    def __init__(self):
        self.rng = np.random.default_rng(0x434F415354)
        self.audio = np.zeros((SAMPLES, 2))
        self.x, self.y, self.z, self.right_x, self.right_z = camera()
        self.doors = smooth(20, 25, T)
        self.indoor = 1 - smooth(3.25, 5.1, self.z)
        self.night = smooth(24, 40, T)
        self.breeze = self.drift(1.25, .52, 1.0) * (1 - .29*self.night)

    def drift(self, seconds, low, high):
        keys = np.arange(-seconds, SECONDS + 2*seconds, seconds)
        values = self.rng.uniform(low, high, len(keys))
        return gaussian_filter1d(np.interp(T, keys, values), 19*seconds)

    def noise(self, n, low, high):
        band = butter(2, [low, high], btype="bandpass", fs=RATE, output="sos")
        sound = sosfilt(band, self.rng.standard_normal(n))
        return sound / sound.std()

    def place(self, sound, xyz, radius, start=0, level=1):
        """Distance rolloff and equal-power stereo, crossfading perspective at edits."""
        dx, dy, dz = xyz[0] - self.x, xyz[1] - self.y, xyz[2] - self.z
        distance = np.sqrt(dx*dx + dy*dy + dz*dz)
        gain = level * radius / (radius + distance)
        pan = .92 * (dx*self.right_x + dz*self.right_z) / np.maximum(.5, distance)
        begin = round(start * RATE)
        end = min(begin + len(sound), SAMPLES)
        for channel, sign in enumerate((-1, 1)):
            curve = gaussian_filter1d(gain * np.sqrt(.5 + .5*sign*pan), 7)
            self.audio[begin:end, channel] += sound[:end-begin] * np.interp(TIME[begin:end], T, curve)

    def breakers(self):
        # Each crest crosses the beach in the same direction. Foam lingers
        # over receding water after the deeper pressure transient has passed.
        crests = np.cumsum(self.rng.uniform(5.1, 8.3, 11)) - 11
        strength = self.rng.uniform(.56, 1.12, len(crests))
        for x in (-26, 0, 26):
            roll = np.full_like(T, .47)
            foam = np.full_like(T, .19)
            for when, weight in zip(crests, strength):
                t = T - when - .026*x - self.rng.uniform(-.19, .19)
                roll += weight * np.exp(-((t + .56) / 1.45)**2)
                foam += weight * smooth(-.7, .38, t) * np.exp(-np.maximum(0, t - .38) / 1.97)
            body = .023*self.noise(SAMPLES, 54, 255) + .011*self.noise(SAMPLES, 211, 835)
            spray = .016*self.noise(SAMPLES, 520, 2150) + .005*self.noise(SAMPLES, 2250, 6600)
            wash = body * np.interp(TIME, T, roll)
            wash += spray * np.interp(TIME, T, foam * self.drift(.13, .69, 1.19))
            self.place(wash, (x, -5, 37), 44)

    def garden(self):
        for side, z in [(-1, 6.96), (1, 6.32)]:
            air = .012*self.noise(SAMPLES, 89, 353) + .008*self.noise(SAMPLES, 305, 1070)
            self.place(air, (side*11, 4, 9), 12, level=self.breeze * self.drift(.8, .65, 1.2))
            leaves = .009*self.noise(SAMPLES, 820, 2400) + .005*self.noise(SAMPLES, 2860, 8510)
            rustle = self.breeze * self.drift(.51, .19, 1.43) * self.drift(.053, .36, 1.37)
            self.place(leaves, (-6.97 if side < 0 else 6.75, 2.8, z), 5, level=rustle)

        # Small, irregularly spaced calls from two different olive trees.
        for start, side in [(1.8, -1), (5.6, 1), (9.03, -1), (12.42, 1),
                            (17.05, -1), (22.5, 1), (26.49, -1), (29.26, 1), (32.15, -1)]:
            tree = (-6.97, 3.1, 6.96) if side < 0 else (6.75, 2.45, 6.32)
            base = self.rng.uniform(1630, 1980) if side < 0 else self.rng.uniform(2230, 2590)
            for _ in range(self.rng.integers(2, 5)):
                duration = self.rng.uniform(.078, .235)
                t = TIME[:round(duration * RATE)]
                u = t / duration
                turn = self.rng.uniform(.8, 1.48)
                contour = np.interp(u, [0, .27, .66, 1], [.95, turn, 1.19, .71])
                p = phase(base * contour + 56*np.sin(134*t) + 19*np.sin(312*t))
                voice = np.sin(p) + .12*np.sin(2*p) + .052*self.noise(len(t), 1890, 5050)
                call = voice * np.sin(np.pi*u)**1.55 * self.rng.uniform(.016, .033)
                self.place(call, tree, 8, start, 1 - self.night)
                start += duration + self.rng.uniform(.038, .21)

    def pool(self):
        # Tiny rising bubble resonances under the continuous overflow. Group
        # by position before spatializing so each stream stays fixed in space.
        t = TIME[:round(.073 * RATE)]
        for x in (-4.8, -.4, 4.35):
            flow = self.drift(.31, .46, 1.24)
            water = .011*self.noise(SAMPLES, 650, 1900) + .006*self.noise(SAMPLES, 2400, 7400)
            for i in self.rng.integers(0, SAMPLES - len(t), 1420):
                f = self.rng.uniform(25, 64)**2
                ring = np.sin(TAU*f*t*(1 + self.rng.uniform(1.5, 5.3)*t))
                decay = (1 - np.exp(-3600*t)) * np.exp(-(76 + .047*f)*t)
                water[i:i+len(t)] += (.018 + .114*self.rng.random()**3) * ring * decay
            self.place(water, (x, -.08, 17), 3.2, level=flow)
        for x in (-5.95, 5.95):
            lap = .012*self.noise(SAMPLES, 190, 697) + .006*self.noise(SAMPLES, 990, 2410)
            ripples = self.drift(.74, .24, 1.2) * self.drift(.15, .39, 1.21)
            self.place(lap, (x, -.08, 11.8), 2.6, level=ripples)

    def insects(self):
        # Distinct pulse groups at different distances. The calls drift apart
        # and leave occasional pockets of silence as the terrace cools.
        for x, z, pitch in [(-7, 7, 4140), (9.64, -.54, 4960), (6.75, 6.32, 3680), (-13, 12, 5230)]:
            sound = np.zeros(SAMPLES)
            when = self.rng.uniform(26, 33)
            while when < SECONDS - .4:
                hz = pitch * self.rng.uniform(.986, 1.017)
                level = self.rng.uniform(.0025, .008)
                for _ in range(self.rng.integers(3, 7)):
                    i = round(when * RATE)
                    t = TIME[:self.rng.integers(650, 1120)]
                    pulse = np.sin(phase(hz * (1.018 - 2.1*t))) + .13*self.rng.standard_normal(len(t))
                    sound[i:i+len(t)] += level * pulse * np.hanning(len(t))
                    when += self.rng.uniform(.029, .041)
                when += self.rng.uniform(.24, .87) + 1.3*(self.rng.random() < .14)
            sound += .00083*self.noise(SAMPLES, pitch - 260, pitch + 370)
            self.place(sound, (x, .47, z), 7, level=self.night * self.drift(1.35, .48, 1.1))

    def glass(self):
        # Filter only the outdoor bus. The open aperture admits direct sound
        # even when the last shot moves back from the deck into the lounge.
        closed = np.interp(TIME, T, gaussian_filter1d(self.indoor * (1 - .78*self.doors), 9))
        muffled = sosfilt(butter(2, 830, fs=RATE, output="sos"), self.audio, axis=0)
        self.audio *= (1 - .78*closed)[:, None]
        self.audio += muffled * (.30*closed)[:, None]

    def interior(self):
        for side in (-1, 1):
            air = .007*self.noise(SAMPLES, 68, 281) + .003*self.noise(SAMPLES, 490, 1290)
            self.place(air, (side*5, 3.4, -2.1), 7, level=self.indoor * self.drift(2, .73, 1.19))
            # Follow the moving lower inner fold of each sheer, including
            # the increased travel when the glass slides out of its way.
            u, v = .9, .89
            gust = 1.7*T + .7*side - 2.1*v + u
            ripple = 3.86*T + 6*u - 5*v + side
            drift = (.44 + .56*self.doors) * v*v * (.096 + .904*u)
            dx = drift * (.55*np.sin(gust) + .116*np.sin(ripple))
            dz = drift * (.43 + .24*np.sin(ripple) + .131*np.sin(gust))
            hem = (side*(7.91 - (3.45 - 1.62*self.doors)*u + dx), 3.69 - 3.645*v, 3.58 - dz)
            speed = 120 * np.hypot(np.gradient(hem[0]), np.gradient(hem[2]))
            weave = .015*self.noise(SAMPLES, 455, 1550) + .006*self.noise(SAMPLES, 2120, 6300)
            flutter = (.08 + speed) * self.drift(.12, .51, 1.4)
            self.place(weave, hem, 2.5, level=flutter)

    def slide(self, start, stop, xyz, glass=False):
        """Runner noise follows smoothstep velocity. Soft detents mark travel limits."""
        t = TIME[:round((stop - start) * RATE)]
        u = t / (stop - start)
        speed = 4*u*(1 - u)
        wheel = phase((48 if glass else 75) * speed)
        roll = .018*self.noise(len(t), 81, 338) + .007*self.noise(len(t), 475, 1430)
        roll *= 1 + .17*np.sin(wheel) + .12*np.sin(2.19*wheel)
        brush = .005*self.noise(len(t), 1650, 5120)
        self.place(speed * (roll + brush), xyz, 3.4, start)
        for when, level in [(start, .044), (stop, .085 if not glass else .056)]:
            t = TIME[:round(.32 * RATE)]
            f = (104 if glass else 172) * self.rng.uniform(.96, 1.04)
            body = np.sin(TAU*f*t) + .56*np.sin(TAU*1.72*f*t) + .23*np.sin(TAU*3.17*f*t)
            catch = self.noise(len(t), 380, 2590) * np.exp(-245*t)
            contact = (1 - np.exp(-2300*t)) * (body*np.exp(-36*t) + .43*catch)
            self.place(level * contact, xyz, 3.4, when)

    def foley(self):
        drawer = smooth(15, 16.5, T) * (1 - smooth(18, 19.7, T))
        front = (2.62, .706, -.648 + .46*drawer)
        self.slide(15, 16.5, front)
        self.slide(18, 19.7, front)
        # A few quiet, inharmonic contacts as the steel utensils settle.
        t = TIME[:round(.18 * RATE)]
        for stop in (16.5, 19.7):
            for x in (2.35, 2.6, 2.78):
                f = self.rng.uniform(1830, 2790)
                modes = np.sin(TAU*f*t) + .33*np.sin(TAU*2.66*f*t)
                tick = .012*modes * (1 - np.exp(-4300*t)) * np.exp(-51*t)
                self.place(tick, (x, .635, front[2] - .313), 3.4, stop + self.rng.uniform(.006, .068))
        for side in (-1, 1):
            panel = (side*(2 + 3.935*self.doors), 1.85, 3.93)
            self.slide(20, 25, panel, glass=True)

    def finish(self):
        # Short stone and glass reflections, then a diffuse, darker decay.
        # The return drops away outside and softens as the doors open.
        send = self.indoor * (1 - .35*self.doors)
        room = np.interp(TIME, T, gaussian_filter1d(send, 11))
        dry = self.audio.copy()
        t = TIME[:round(.61 * RATE)]
        for channel in range(2):
            ir = self.noise(len(t), 126, 3680) * smooth(.018, .063, t) * np.exp(-10.7*t)
            ir *= .105 / np.linalg.norm(ir)
            for ms, gain in [(6.8, .13), (15.1, .115), (23.8, .094), (36, .062)]:
                ir[round((ms + 1.46*channel)*RATE/1000)] += gain
            bounce = .61*dry[:, channel] + .39*dry[:, 1-channel]
            self.audio[:, channel] += room * oaconvolve(bounce, ir)[:SAMPLES]
        highpass = butter(2, 34, btype="highpass", fs=RATE, output="sos")
        master = sosfilt(highpass, self.audio, axis=0)
        master *= (smooth(0, .48, TIME) * (1 - smooth(46.34, SECONDS, TIME)))[:, None]
        peak = np.max(np.abs(master))
        if not np.isfinite(peak) or peak == 0:
            raise ValueError("Empty or invalid Sanctuary mix")
        gain = min(.78 / peak, .078 / np.sqrt(np.mean(master**2)))
        return np.rint(master * (32767 * gain)).astype("<i2")


def render(path):
    mix = Coast()
    mix.breakers()
    mix.garden()
    mix.pool()
    mix.insects()
    mix.glass()
    mix.interior()
    mix.foley()
    pcm = mix.finish()
    with path.open("xb") as stream, wave.open(stream, "wb") as output:
        output.setparams((2, 2, RATE, SAMPLES, "NONE", "not compressed"))
        output.writeframes(pcm.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    render(parser.parse_args().output)
