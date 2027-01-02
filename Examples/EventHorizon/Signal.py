"""Render Event Horizon's 48-second flight recorder track.

    python Signal.py OUT.wav

NumPy and SciPy only. Original hull conduction and sonified sensor returns,
without music or samples. Writes a new stereo 48 kHz PCM16 WAV.
"""

import argparse
import wave
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import butter, sosfilt

RATE = 48_000
SECONDS = 48
FRAMES = RATE * SECONDS
TAU = 2 * np.pi
# Keep camera, animation and mix automation at 120 Hz, audio at sample rate.
T = np.arange(120 * SECONDS + 1) / 120
TIME = np.arange(FRAMES) / RATE


def ease(a, b, t):
    u = np.clip((t - a) / (b - a), 0, 1)
    return u * u * (3 - 2 * u)


def phase(hz):
    return np.cumsum(hz) * (TAU / RATE)


def camera():
    """Interpolate Camera() in EventHorizon.cpp, retaining the optical roll."""
    cuts = np.array([0, 9, 16, 27, 33, 41, SECONDS])
    shot = np.searchsorted(cuts[1:-1], T, side="right")
    u = (T - cuts[shot]) / np.diff(cuts)[shot]
    a = (T - 9) * .205 - .38
    turn = 2.94 * ease(41, 47, T)
    x = np.choose(shot, [11 - 8*u, -13*np.cos(a), 2 + 10*u, -8 + 6*u, 15 - 8*u, 0])
    y = np.choose(shot, [4 - 1.5*u, 2.6 - .56*(T - 9), 3.6 - 3.8*u, -2.8, 5 - 9*u, 1])
    z = np.choose(shot, [-23 + 7*u, 13*np.sin(a), -13 - 6*u, -17 - 5*u, -14 - 11*u, -16 + 24*u])
    eye = np.column_stack((x, y, z))
    target = np.column_stack((
        np.choose(shot, [5 - 2*u, 0, 6.8 - 2*u, -2, 1, 60*np.sin(turn)]),
        np.choose(shot, [2.8, 0, .6, 1.7, 0, -1]),
        np.choose(shot, [0, .8, 2, 3, 5 + 15*u, z + 60*np.cos(turn)])))
    roll = np.choose(shot, [0, 0, -.19*u, 0, .55*u, .55 + 1.8*u*u])[:, None]
    forward = target - eye
    forward /= np.linalg.norm(forward, axis=1, keepdims=True)
    right = np.cross([0, 1, 0], forward)
    right /= np.linalg.norm(right, axis=1, keepdims=True)
    return eye, right*np.cos(roll) + np.cross(forward, right)*np.sin(roll)


class Recorder:
    def __init__(self):
        self.audio = np.zeros((FRAMES, 2))
        self.rng = np.random.default_rng(0x45484F)
        self.eye, self.right = camera()

    def noise(self, t, low, high):
        band = butter(2, [low, high], btype="bandpass", fs=RATE, output="sos")
        sound = sosfilt(band, self.rng.standard_normal(len(t)))
        return sound / sound.std()

    def bearing(self, x, y, z):
        delta = np.stack(np.broadcast_arrays(x, y, z), axis=-1) - self.eye
        distance = np.linalg.norm(delta, axis=1)
        pan = np.sum(delta * self.right, axis=1) / np.maximum(distance, .1)
        return .93 * pan, distance

    def add(self, start, wavelet, pan=0, level=1):
        """Equal-power stereo. Smooth perspective cuts but retain fast transients."""
        i = round(start * RATE)
        j = min(FRAMES, i + len(wavelet))
        for channel, sign in enumerate((-1, 1)):
            gain = level * np.sqrt(.5 + .5*sign*pan)
            if np.ndim(gain):
                gain = np.interp(TIME[i:j], T, gaussian_filter1d(gain, 5))
            self.audio[i:j, channel] += wavelet[:j-i] * gain

    def propulsion(self):
        # Track Vessel::Drive, including the staggered flameouts. The low
        # structural vibration stays centred under the directional pickup.
        t = TIME[:38*RATE]
        load = ease(14, 24, T) + 1.6*ease(28, 34, T)
        pull = ease(29, 35, T)
        for x, z, offset, scale in [(0, -5.95, 0, 1.15), (-3.25, -5.4, 1, .91), (3.25, -5.4, 3, .91)]:
            pan, distance = self.bearing(x*(1 - .11*pull), 0, z*(1 + .42*pull + 1.15*ease(33, 41, T)) + 2*pull)
            burn = 1 - ease(33.8 + .3*offset, 36.5 + .3*offset, T)
            pulse = 1 + .09*np.sin(17*T + offset) + .055*np.sin(32*T + 2*offset)
            rpm = (46 + 2.17*offset + 3*load + 4*(pulse - 1)) * (.57 + .43*burn)
            rotor = phase(np.interp(t, T, rpm) + .74*self.noise(t, .6, 7))
            chamber = .026*np.sin(rotor) + .011*np.sin(3*rotor) + .007*np.sin(7*rotor)
            chamber += .024*self.noise(t, 42, 144)
            self.add(0, chamber, .32*pan, scale*burn*pulse)
            jet = .019*self.noise(t, 140, 510) + .008*self.noise(t, 480, 1530)
            jet += .003*self.noise(t, 1720, 4650)
            self.add(0, jet, pan, scale*burn*pulse*(23 + 3*load)/(9 + distance))

        # Small valve bursts at the four visibly firing reaction ports.
        t = TIME[:36*RATE]
        for side in (-1, 1):
            for sign in (-1, 1):
                pan, distance = self.bearing(3.78*side, .43*sign, -3.91)
                valve = ease(.45, .92, np.sin(1.77*T + 2*side + sign)) * (1 - ease(32, 35, T))
                vent = .014*self.noise(t, 330, 1370) + .006*self.noise(t, 1900, 6750)
                self.add(0, vent, pan, valve*17/(6 + distance))

    def telemetry(self):
        # Phase-continuous frequency-shift keying. Receiver opens just before
        # the data and stays open progressively longer as contact is lost.
        for start in (1.62, 4.91, 9.32, 13.47, 16.24, 23.72, 26.8, 30.5, 32.73, 35.83, 38.95):
            loss = ease(28, 39, start)
            t = TIME[:round((.46 + .76*loss)*RATE)]
            bits = self.rng.integers(0, 2, 24)
            symbol = np.clip((t - .037) * (74 - 46*loss), 0, len(bits) - 1).astype(int)
            carrier = phase((1280 + 519*bits[symbol]) * np.exp(-(.28 + 1.6*loss)*t))
            gate = ease(.035, .04, t) * (1 - ease(.32 + .46*loss, .34 + .46*loss, t))
            packet = .016*np.sin(carrier) * gate * (1 + .23*np.sin(194*t))
            packet += (.005 + .004*loss)*self.noise(t, 630, 3350)
            squelch = ease(0, .003, t) * ease(0, .064, t[-1] - t)
            self.add(start, packet*squelch, self.rng.uniform(-.47, .47))

    def fragments(self, start, duration, count, pan, level, metal):
        """Short, scattered mode excitations. Stone damps much faster than steel."""
        t = TIME[:round((.49 if metal else .16)*RATE)]
        for _ in range(count):
            u = self.rng.random()**1.5
            when = start + duration*u
            freq = self.rng.uniform(590, 3240) if metal else self.rng.uniform(113, 760)
            pitch = TAU*freq*t*(1 - .29*u*t)
            modes = np.sin(pitch) + .52*np.sin(2.38*pitch) + .24*np.sin(3.65*pitch)
            decay = 14 + freq*.005 if metal else 49 + freq*.05
            chip = modes*np.exp(-decay*t) + 1.7*self.rng.standard_normal(len(t))*np.exp(-492*t)
            chip *= ease(0, .0006, t) * ease(0, .017, t[-1] - t)
            bearing = np.interp(when, T, pan) + self.rng.uniform(-.48, .48)*(.3 + u)
            self.add(when, chip, np.clip(bearing, -.95, .95), level*self.rng.uniform(.24, 1)*(1 - .78*u))

    def belt(self):
        # Sensor returns follow the two closest visible breakup tracks in
        # Vessel::Belt. The first veers out to starboard as the second passes.
        veer = ease(19, 24, T)
        for start, xyz, level in [(18.14, (8 + 9.5*veer, -5*veer, 4 - 4*(T - 19)), 1),
                                  (20.36, (-8, 3.2, 4.3*(21 - T)), .78)]:
            pan, distance = self.bearing(*xyz)
            t = TIME[:round(3.45*RATE)]
            sweep = phase(610*np.exp(-1.15*t) + 44)
            grain = .041*self.noise(t, 48, 201) + .019*self.noise(t, 230, 1150)
            grain += .015*np.sin(sweep)*self.noise(t, 5, 88)
            swell = ease(0, .23, t) * ease(0, 2.32, t[-1] - t)
            self.add(start, grain*swell, pan, level*23/(10 + distance))
            for delay, weight in [(0, .9), (.47, 1.28), (1.27, .62), (1.98, .45)]:
                self.fragments(start + delay, .83, 16, pan, .062*level*weight, False)

    def stress(self):
        # Flexure, then stick-slip judder as load migrates along the spine.
        for start, span, x, hz, strength in [(29, 1.63, -3, 166, .68), (30.21, 2.3, 3, 105, .8),
                                             (31.94, 2.57, 0, 137, 1), (33.08, 1.51, -3, 274, .86),
                                             (35.15, 1.54, 3, 205, 1.07), (37.26, 2.94, 0, 114, .77)]:
            pan, _ = self.bearing(x, 0, 2*x)
            t = TIME[:round(span*RATE)]
            u = t/span
            slip = phase(7 + 43*u*u + 1.3*self.noise(t, 1, 13))
            vibration = phase(hz*(1.16 - .56*u + .055*np.sin(slip) + .031*self.noise(t, 1, 8)))
            beam = .046*np.sin(vibration) + .022*np.sin(2.74*vibration) + .013*np.sin(5.63*vibration)
            beam += .019*self.noise(t, 148, 641) + .012*u*self.noise(t, 1420, 4120)
            judder = .32 + .89*(.5 + .5*np.sin(slip))**3
            self.add(start, beam*judder*np.sin(np.pi*u)**.75, pan, strength)
            self.fragments(start + .19, span*.78, 12, pan, .018*strength, True)

    def ruptures(self):
        # Coupling positions and first hot ejecta in Vessel::Ejecta. Lead
        # with the brittle snap, then let the low pressure wave spread out.
        for start, xyz, hz in [(34.7, (0, 0, 2), 48), (36.8, (3.1, 0, -4), 39)]:
            pan, _ = self.bearing(*xyz)
            t = TIME[:3*RATE]
            attack = ease(0, .0013, t) * ease(0, .05, t[-1] - t)
            body = phase(hz + 136*np.exp(-31*t) + 28*np.exp(-4*t))
            shock = .31*np.sin(body) + .12*np.sin(3*body) + .055*np.sin(5*body)
            shock *= ease(0, .012, t) * np.exp(-3.76*t)
            shock += .09*self.noise(t, 45, 194)*np.exp(-2.5*t)
            self.add(start, attack*shock, .24*pan)
            snap = .145*self.noise(t, 660, 6050)*np.exp(-53*t)
            snap += .085*self.noise(t, 185, 1300)*np.exp(-8*t)
            tear = phase(240 + 1670*np.exp(-3.52*t) + 98*self.noise(t, 5, 78))
            snap += .061*np.sin(tear)*np.exp(-2.9*t) * (1 + .58*np.sin(326*t))
            self.add(start, attack*snap, pan)
            self.fragments(start, .42, 34, pan, .042, True)
            self.fragments(start + .42, 3.92, 51, pan, .031, True)

    def fall(self):
        # Stretch the sensor bandwidth down as the hot debris streams away.
        # Narrow noisy sidebands follow a drifting carrier into the fade.
        t = TIME[:10*RATE]
        for side in (-1, 1):
            sweep = phase((843 + 37*side)*np.exp(-.343*t) + 33 + 9*self.noise(t, .5, 9))
            hiss = .024*self.noise(t, 4, 43) + .009*self.noise(t, 54, 176)
            echo = (.009 + hiss)*np.sin(sweep) + .008*np.sin(2.53*sweep)
            echo += .037*self.noise(t, 37, 127) + .009*self.noise(t, 145, 525)
            pan = side*(.33 + .54*ease(41, 46, T))
            self.add(38, echo*ease(0, 3.1, t), pan)

    def finish(self):
        # Early structure-borne reflections bleed into the other pickup.
        dry = self.audio.copy()
        for ms, amount in ((4.7, .13), (11.3, -.091), (19.1, .072), (31.9, .043)):
            delay = round(ms*RATE/1000)
            self.audio[delay:] += amount*dry[:-delay, ::-1]
        highpass = butter(2, 29, btype="highpass", fs=RATE, output="sos")
        master = sosfilt(highpass, self.audio, axis=0)
        master *= (ease(0, .43, TIME) * (1 - ease(44, SECONDS, TIME)))[:, None]
        rms = np.sqrt(np.mean(master**2))
        if not np.isfinite(rms) or rms == 0:
            raise ValueError("Empty or invalid Event Horizon mix")
        # Linked gain and a soft knee keep transient peaks below -1.9 dBFS.
        master = .8*np.tanh(master*(.15/rms))
        return np.rint(master*32767).astype("<i2")


def render(path):
    recorder = Recorder()
    recorder.propulsion()
    recorder.telemetry()
    recorder.belt()
    recorder.stress()
    recorder.ruptures()
    recorder.fall()
    pcm = recorder.finish()
    with path.open("xb") as stream, wave.open(stream, "wb") as output:
        output.setparams((2, 2, RATE, FRAMES, "NONE", "not compressed"))
        output.writeframes(pcm.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    render(parser.parse_args().output)
