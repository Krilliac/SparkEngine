"""Author original Skyrail Express aircraft effects with no sampled recordings.

From the template root use python ArtSource/flight_foley.py. Reference environment
Python 3.12, NumPy 2.5.2, SciPy 1.18.1. No runtime dependencies. Each of the
576 frames at 24 fps begins on stereo sample pair 2000 * frame.
"""
import argparse
from pathlib import Path
import wave

import numpy as np
from scipy.signal import butter, sosfilt

RATE = 48000
FPS = 24
FRAMES = 576
SAMPLES = FRAMES * RATE // FPS
TAU = 2 * np.pi


def ease(a, b, x):
    u = np.clip((x - a) / (b - a), 0, 1)
    return u * u * (3 - 2 * u)


def band(signal, low, high):
    return sosfilt(butter(2, (low, high), btype="bandpass", fs=RATE, output="sos"), signal)


def render():
    rng = np.random.Generator(np.random.PCG64(0x5A7917))
    t = np.arange(SAMPLES) / RATE
    f = t * FPS
    bus = np.zeros((2, SAMPLES))

    def add(x, pan=0.0):
        bus[0] += x * np.sqrt(1 - pan)
        bus[1] += x * np.sqrt(1 + pan)

    def grain(low, high):
        x = band(rng.standard_normal(SAMPLES), low, high)
        return x / np.sqrt(np.mean(x * x))

    def drift(rate):
        k = np.arange(int(rate * FRAMES / FPS) + 2)
        return np.interp(t * rate, k, rng.uniform(-1, 1, len(k)))

    def ramp(a, b):
        return ease(a, b, f)

    def swell(at, width):
        return np.exp(-((f - at) / width) ** 2)

    def hit(at, duration, low, high, gain, pan=0.0, attack=.003):
        # All impact transients start on or after contact.
        first = int(round(at * RATE / FPS))
        n = min(SAMPLES - first, int(RATE * duration * 6))
        seconds = np.arange(n) / RATE
        sound = band(rng.standard_normal(n), low, high)
        sound *= gain / max(np.std(sound), 1.e-9)
        sound *= np.exp(-seconds / duration) * ease(0, attack, seconds)
        bus[0, first:first + n] += sound * np.sqrt(1 - pan)
        bus[1, first:first + n] += sound * np.sqrt(1 + pan)

    # Physical shaft phase follows Skyrail.h, in degrees per frame.
    boost = ramp(267, 292) - ramp(315, 328)
    spool = ramp(0, 54) - .5 * ramp(420, 504) - .5 * ramp(504, 570)
    prop_hz = (42 + 6 * boost) * spool * FPS / 360
    prop = TAU * np.cumsum(prop_hz) / RATE
    speed = ramp(24, 90) - .125 * ramp(420, 504) - .875 * ramp(504, 552)
    ignition = ramp(3, 17) - ramp(536, 568)
    perspective = 1 - .20 * (ramp(223, 231) - ramp(260, 271)) - .26 * (ramp(366, 375) - ramp(438, 472))
    power = ignition * (.37 + .63 * spool) * (1 + .23 * boost) * perspective
    for side in (-1, 1):
        # Six cylinders, four strokes and a ten-to-one gearbox for each nacelle.
        crank_hz = 10 * prop_hz * (1 + .0023 * side + .004 * drift(4) + .0018 * drift(37))
        crank = TAU * np.cumsum(crank_hz) / RATE + 1.3 * side
        piston = 3 * crank + .12 * np.sin(.5 * crank) + .065 * drift(100)
        rumble = (.75 * np.sin(piston) + .43 * np.sin(2 * piston + 1.35) +
                  .27 * np.sin(3 * piston + 1.83) + .20 * np.sin(4 * piston + 2.85) +
                  .17 * np.sin(5 * piston + .92) + .31 * np.sin(2 * crank + .61))
        pulse = (.5 + .5 * np.cos(piston)) ** 4
        pipes = np.tanh(1.46 * rumble + .23 * grain(67, 390) + .28 * pulse * grain(510, 2210))
        add(.23 * pipes * power * (1 + .09 * drift(12)), side * .37)
        whine = np.sin(22 * crank + .15 * np.sin(2 * crank) + .11 * drift(170))
        add(.019 * whine * spool * power * (1 + .35 * drift(4)), side * .42)
        blade = 3 * prop + side * .79
        beat = (.5 + .5 * np.cos(blade)) ** 3
        slip = .058 * grain(88, 330) + .025 * grain(330, 1350) + .009 * grain(2050, 6900)
        add(slip * (1 + 1.22 * beat) * spool * perspective, side * .62)

    # Clutch throw, starter motor and staggered catches.
    hit(.6, .09, 70, 310, .21)
    hit(1.3, .045, 860, 4030, .071, -.3)
    for i, at in enumerate([3, 5.4, 7.1, 8.8, 11.2, 13.6, 15.5, 17.2, 18.7, 20, 21.1, 22, 22.8]):
        hit(at, .068, 48, 152, .23 - .009 * i, (-1)**i * .38)
        hit(at, .028, 220, 1190, .073 - .002 * i, (-1)**i * .4)
    starter = TAU * np.cumsum(240 + 180 * ramp(0, 19) + 11 * drift(13)) / RATE
    add(.034 * np.sin(starter) * (ramp(1, 4) - ramp(16, 26)))

    # Slow pressure waves, shear at the canopy and higher air hiss.
    wind = (.17 + .83 * speed) * (1 + .39 * drift(1.7) + .24 * drift(5) + .22 * boost)
    add(.057 * wind * grain(30, 118))
    for side in [-1, 1]:
        local = wind * (1 + .36 * drift(3.2) + .23 * drift(8.7))
        add(local * (.048 * grain(127, 490) + .032 * grain(570, 1770) +
                     .013 * grain(1890, 8300)), side * .88)

    # Air squeezed past each arch, two heavy shutters and beacon ignition.
    for n, at in enumerate((174, 214, 254, 299)):
        pan = (-1)**n * .76 * np.tanh((f - at) * .31)
        add((.117 * grain(48, 189) + .069 * grain(480, 1660)) * swell(at, 4.5), pan)
        hit(at + .4, .16, 150, 405, .095, .12 * (-1)**n, .036)
    add(.052 * grain(244, 1084) * (ramp(312, 315) - ramp(325, 326)))
    for side in (-1, 1):
        hit(325, .19, 49, 144, .19, side * .46)
        hit(325.4, .11, 490, 989, .064, side * .51)
        hit(325.8, .061, 2170, 6630, .043, side * .54)
    hit(361, .32, 47, 223, .185, .21, .032)
    hit(361.5, .47, 570, 1860, .077, .23, .084)
    for i in range(17):
        hit(362 + rng.uniform(0, 15), .013, 720, 4700, rng.uniform(.01, .043), .36)

    # Tires on concrete. Unequal axle impacts and a short slip chirp
    # at touchdown, followed by decelerating runway expansion joints.
    wheels = speed * (1 - ramp(87, 90) + ramp(504, 504.6))
    add((.109 * grain(40, 117) + .06 * grain(180, 710)) * wheels * (1 + .34 * drift(19)))
    for at in (40, 53, 61, 68, 74, 79, 84, 89, 509, 514, 520, 527, 536, 548):
        hit(at, .031, 65, 232, .145, -.12)
        hit(at + .39, .022, 205, 780, .081, .3)
    for when, side in ((504, -.48), (504.7, .44), (507.2, .01)):
        hit(when, .104, 39, 115, .48 if when == 504 else .28, side)
        hit(when, .041, 209, 804, .21, side)
        hit(when + .1, .16, 870, 5270, .072, side)
    chirp = TAU * np.cumsum(710 + 265 * swell(505, 1.2) - 321 * ramp(505, 511) + 65 * drift(96)) / RATE
    add(.109 * (np.sin(chirp) + .32 * np.sin(2 * chirp)) * (ramp(504, 504.5) - ramp(505, 509)), -.32)
    hit(551, .16, 1200, 6300, .025, .3, .06)
    hit(552, .083, 44, 141, .117)
    hit(565, .072, 89, 320, .089)
    hit(569, .037, 540, 1520, .038)

    # Short reflected arrivals feed the opposite channel. Preserve centre impact,
    # roll out subsonics before the compressor, taper the exact loop boundaries.
    direct = bus.copy()
    for delay, level in ((709, .105), (1477, .058), (2111, .041), (3479, .023)):
        bus[:, delay:] += direct[::-1, :-delay] * level
    bus = band(bus, 29, 15900)
    bus = np.tanh(bus * 1.31)
    bus *= ramp(0, .43) - ramp(570, 576)
    bus *= .839 / np.max(np.abs(bus))
    dither = rng.random(bus.shape) - rng.random(bus.shape)
    pcm = np.rint(bus * 32767 + dither).astype("<i2")
    pcm[:, (0, -1)] = 0
    return pcm.T.copy()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    out = Path(__file__).resolve().parents[1] / "Assets/Audio/skyrail_flight.wav"
    parser.add_argument("output", nargs="?", type=Path, default=out)
    destination = parser.parse_args().output
    samples = render()
    destination.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(destination), "wb") as wav:
        wav.setparams((2, 2, RATE, SAMPLES, "NONE", "uncompressed"))
        wav.writeframes(samples.tobytes())
    normalized = samples.astype(float) / 32768
    print("Sample frames", len(samples), "peak dBFS", 20 * np.log10(np.abs(normalized).max()),
          "RMS dBFS", 10 * np.log10(np.mean(normalized ** 2, axis=0)))
