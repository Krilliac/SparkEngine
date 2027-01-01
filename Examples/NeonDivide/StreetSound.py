"""Render the original Neon Divide chase effects with NumPy and SciPy.

    python StreetSound.py OUT.wav

The output is a new 48 s stereo PCM file. No samples or music are used.
"""

import argparse
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import butter, sosfilt

RATE = 48_000
SECONDS = 48
SAMPLES = RATE * SECONDS
# Evaluate geometry at 120 Hz. All oscillator phases, gains and pans run at
# audio rate, interpolating the controls on the same timeline as the capture.
STEP = RATE // 120
CLOCK = np.arange(0, SAMPLES + 1, STEP) / RATE
TAU = 2 * np.pi


def smooth(a, b, x):
    u = np.clip((x - a) / (b - a), 0, 1)
    return u * u * (3 - 2 * u)


def phase(hz):
    return np.cumsum(hz) * (TAU / RATE)


def shader_hash(p):
    # NeonDivide.hlsl Hash, including single-precision lane offsets.
    h = np.float32(p) * np.array([.1031, .11369, .13787], dtype=np.float32) % 1
    h += np.sum(h * (np.roll(h, -1) + np.float32(19.19)))
    return float(((h[0] + h[1]) * h[2]) % 1)


class Listener:
    """Camera() eye and right axis, including the reverse shot at 14 s."""

    def __init__(self):
        t = CLOCK
        cuts = [0, 8, 14, 20, 32, 40, SECONDS]
        shot = np.searchsorted(cuts[1:-1], t, side="right")
        u = smooth(np.choose(shot, cuts[:-1]), np.choose(shot, cuts[1:]), t)
        self.hero_x = x = 2.8 + 1.6 * np.sin(.59 * t)
        self.height = y = 118 * smooth(24, 42, t)
        self.x = np.choose(shot, [x - 2.8 + 2.2*u, x - 5.35, x - 1 - 2*u, -.8 + 1.5*u, x - 9, x + 4 - 9*u])
        self.y = y + np.choose(shot, [.67 + 1.1*u, 1 + .48*u, 1.22 + .9*u, 5.4 - 7.6*u, 3.4 + 9*u, 3 + 15*u])
        self.z = 20*t + np.choose(shot, [-6.55 - 1.6*u, -3.8 + 8*u, 7.4, -18 + 6*u, -7 + 13*u, -10 - 31*u])
        dx = np.where(shot == 3, .8, x) - self.x
        dz = 20*t - (shot == 3) - self.z
        length = np.hypot(dx, dz)
        self.right_x, self.right_z = dz / length, -dx / length
        self.cut = np.gradient(shot) != 0

    def passes(self, x, y, z, reach, wrap=None):
        """Yield just the audible intervals of an emitter, with smoothed shot changes."""
        dx, dy, dz = x - self.x, y - self.y, z - self.z
        if wrap:
            # The shader's recycle boundary is always beyond audible range.
            dz = (dz + wrap / 2) % wrap - wrap / 2
        distance = np.sqrt(dx*dx + dy*dy + dz*dz)
        pan = np.clip(1.1 * (dx*self.right_x + dz*self.right_z) / np.maximum(1, distance), -.94, .94)
        gain = (1 - smooth(.55 * reach, reach, distance)) * 11 / (5 + distance)
        # A camera cut is a change in perspective, never a burst of velocity.
        speed = np.where(self.cut, 0, np.gradient(distance) * RATE / STEP)
        doppler = 343 / (343 + np.clip(speed, -75, 75))
        curves = gaussian_filter1d(np.array([gain, pan, doppler]), sigma=2.8, axis=1)
        edges = np.flatnonzero(np.diff(curves[0] > 0, prepend=False, append=False))
        for first, end in edges.reshape(-1, 2):
            start = max(0, first - 1) * STEP
            stop = min(end * STEP, SAMPLES)
            if stop > start:
                t = np.arange(start, stop) / RATE
                yield (start, t, *(np.interp(t, CLOCK, curve) for curve in curves))


class Mix:
    def __init__(self):
        self.rng = np.random.default_rng(0x4E444956)
        self.audio = np.zeros((SAMPLES, 2))
        self.listener = Listener()

    def noise(self, n, low, high):
        sos = butter(2, [low, high], btype="bandpass", fs=RATE, output="sos")
        wavelet = sosfilt(sos, self.rng.standard_normal(n))
        return wavelet / wavelet.std()

    def place(self, start, signal, pan):
        for channel, sign in enumerate((-1, 1)):
            self.audio[start:start + len(signal), channel] += signal * np.sqrt(.5 + .5 * sign * pan)

    def atmosphere(self):
        t = np.arange(SAMPLES) / RATE
        altitude = np.interp(t, CLOCK, gaussian_filter1d(self.listener.y, 4))
        rain = 1 - smooth(30, 99, altitude)
        breeze = .8 + .14*np.sin(1.78*t) + .12*np.sin(3.11*t) + .17*np.sin(.81*t)
        wind = breeze * (.24 + .76 * smooth(22, 85, altitude))
        for side in self.audio.T:
            side += (.013 * self.noise(SAMPLES, 610, 2700) + .009 * self.noise(SAMPLES, 3300, 12100)) * rain
            side += (.023 * self.noise(SAMPLES, 60, 330) + .011 * self.noise(SAMPLES, 530, 2150)) * wind
            side += .009 * self.noise(SAMPLES, 88, 240) * (1 - smooth(0, 120, altitude))

        # Individual droplets striking glass above a diffuse rain wash.
        u = np.arange(1500) / RATE
        for start in self.rng.integers(0, 39*RATE, 2850):
            f = self.rng.uniform(850, 7200)
            ring = np.sin(TAU*f*u*(1 + 3.4*u)) + .34 * self.rng.standard_normal(len(u))
            envelope = (1 - np.exp(-7000*u)) * np.exp(-220*u)
            amplitude = rain[start] * (.013 + .078*self.rng.random()**4)
            self.place(start, amplitude * envelope * ring, self.rng.uniform(-.94, .94))

    def chase(self, second):
        ear = self.listener
        x = -2.8 if second else ear.hero_x
        z = CLOCK * 20 - (9 if second else 0)
        # Put exhaust behind each car. The two independent shift schedules
        # keep the pursuer distinct as the camera swings past the lead car.
        shifts = [2.7, 6.4, 11.6, 15.1, 21.3] if second else [1.55, 5.2, 9.6, 13.3, 18.9, 23.1]
        for start, t, gain, pan, doppler in ear.passes(x, ear.height + .4, z - 2.4, 140):
            n = len(t)
            jet = smooth(24.4, 25.9, t)
            lift = smooth(23.45, 26, t)
            rev = np.interp(t, [0] + [p for s in shifts for p in (s - .13, s + .14)] + [25, 48],
                            [56] + [v for _ in shifts for v in (94, 60)] + [102, 56])
            rev += 3.4*np.sin(1.61*t) + 1.3*np.sin(4.8*t) + .82*self.noise(n, 4, 16)
            crank = phase(rev * (.87 if second else 1) * doppler)
            load = np.ones(n)
            clunks = np.zeros(n)
            for shift in shifts:
                load -= .64 * np.exp(-((t - shift) / .115)**2)
                u = np.maximum(0, t - shift - .055)
                clunks += (1 - np.exp(-600*u)) * np.exp(-25*u)
            motor = np.sin(crank) + .55*np.sin(2*crank + .49) + .36*np.sin(3*crank + .83)
            motor += .21*np.sin(4*crank + .3) + .13*np.sin(6*crank + .86)
            exhaust = .026*self.noise(n, 54, 312) * (1 + .44*np.sin(2*crank))
            engine = load * (.119*np.tanh(1.6*motor) + exhaust + .009*np.sin(9*crank))
            engine += clunks * (.092*self.noise(n, 95, 400) + .029*self.noise(n, 1300, 4180))
            # Water thrown from the wheel wells thins as the tyres leave the road.
            wet = .023*self.noise(n, 295, 1720) + .011*self.noise(n, 3040, 7550)
            engine += wet * (.87 + .22*np.sin(4.2*t) + .16*np.sin(13.5*t)) * (1 - smooth(24, 25, t))

            thrust = 1 + .16*np.sin(2.7*t) + .08*np.sin(29*t + second) - .34*smooth(36, 42, t)
            spool = phase((218 + 711*lift + 112*thrust + 12*self.noise(n, 3, 10)) * doppler)
            nozzle = .085*self.noise(n, 42, 192) + .038*self.noise(n, 225, 1160)
            nozzle += .014*self.noise(n, 2230, 6700) + .012*np.sin(spool) + .006*np.sin(2.023*spool)
            ignition = smooth(24.30, 24.46, t) * (1 - smooth(24.52, 25.66, t))
            jet_sound = lift * (.023*np.sin(spool*.109) + thrust*nozzle)
            jet_sound += ignition * (.144*self.noise(n, 34, 129) + .048*self.noise(n, 950, 3500))
            combined = (1 - .94*jet)*engine + jet_sound
            self.place(start, gain * (.61 if second else 1) * combined, pan)

    def traffic(self, air):
        # Motion.hlsli street cars and all five taxi levels, including their
        # absolute time, lane direction, per-vehicle jitter and recycling.
        for vehicle in range(40 if air else 32):
            seed = shader_hash(vehicle + 110)
            lane = 1 if vehicle % 2 else -1
            level = vehicle % 10 // 2
            speed = 25 + 2 * level if air else 12
            period = 92 if air else 24
            x = lane * (8.94 if air else 7.19)
            y = 20 + 28*level + 1.67*np.sin(.741*CLOCK + vehicle) if air else 0
            z = (vehicle // (10 if air else 2) + .46*seed) * period + CLOCK * speed * lane
            for start, t, gain, pan, doppler in self.listener.passes(x, y, z, 33 if air else 21, 368 if air else 384):
                pitch = phase((77 + 45*seed + 2*np.sin(7*t)) * doppler)
                wash = .025*self.noise(len(t), 72, 310) + .017*self.noise(len(t), 380, 2000)
                wash += .02*np.sin(pitch) + .009*np.sin(pitch * (7.1 if air else 2))
                if air:
                    wash += .015*self.noise(len(t), 1600, 4400)
                self.place(start, gain * (1.2 if air else .76) * wash, pan)

    def street(self):
        # Mirror NdSteam's roadside vent grid, including its pulsing density.
        for side in (-1, 1):
            for index in range(32):
                k = shader_hash(index*17.3 + side*7)
                for start, t, gain, pan, _ in self.listener.passes(side*8.95, 1, 19*index + side*5, 17):
                    steam = .013*self.noise(len(t), 860, 2700) + .009*self.noise(len(t), 3200, 9400)
                    self.place(start, gain * (.9 + .65*np.sin(t + k*32)) * steam, pan)

            # Fluctuating vowel bands form indistinct conversations along the pavement.
            for z in self.rng.uniform(4, 514, 29):
                for start, t, gain, pan, _ in self.listener.passes(10.57*side, 1.65, z, 23):
                    syllables = .55 + .32*np.sin(19*t + z) + .12*np.sin(33*t)
                    murmur = .018*self.noise(len(t), 215, 395) + .013*self.noise(len(t), 520, 750)
                    murmur += .006*self.noise(len(t), 1100, 1490)
                    self.place(start, gain * syllables * murmur, pan)

        for when, side, length, hz in [(3.12, 1, .43, 392), (8.7, -1, .25, 466), (8.99, -1, .2, 466),
                                       (16.62, 1, .55, 324), (22.35, -1, .37, 437)]:
            for start, t, gain, pan, doppler in self.listener.passes(side*7.2, .8, 20*when + 16, 55):
                gate = smooth(when, when + .038, t) * (1 - smooth(when + length, when + length + .15, t))
                horn = phase(hz * doppler * (.97 + .03 * gate))
                blast = np.sin(horn) + .62*np.sin(1.19*horn) + .24*np.sin(2*horn)
                self.place(start, .044 * gain * gate * blast, pan)

    def finish(self):
        # Short, dark reflections from the opposite facades recede above the rooftops.
        t = np.arange(SAMPLES) / RATE
        room = 1 - .87*smooth(26, 41, t)
        reflections = sosfilt(butter(2, [100, 3400], btype="bandpass", fs=RATE, output="sos"), self.audio, axis=0)
        for delay, amount in [(1071, .20), (2323, .15), (4391, .11), (7073, .068), (11533, .041)]:
            self.audio[delay:] += reflections[:-delay, ::-1] * (room[delay:] * amount)[:, None]
        highpass = butter(2, 28, btype="highpass", fs=RATE, output="sos")
        master = np.tanh(2.3 * sosfilt(highpass, self.audio, axis=0))
        master *= (smooth(0, .12, t) * (1 - smooth(46.95, 48, t)))[:, None]
        peak = np.max(np.abs(master))
        if not np.isfinite(peak) or peak == 0:
            raise ValueError("Empty or invalid chase mix")
        return np.rint(master * (.79 * 32767 / peak)).astype("<i2")


def render(path):
    mix = Mix()
    mix.atmosphere()
    mix.chase(False)
    mix.chase(True)
    mix.traffic(False)
    mix.traffic(True)
    mix.street()
    pcm = mix.finish()
    with path.open("xb") as stream, wave.open(stream, "wb") as output:
        output.setparams((2, 2, RATE, SAMPLES, "NONE", "not compressed"))
        output.writeframes(pcm.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    render(parser.parse_args().output)
