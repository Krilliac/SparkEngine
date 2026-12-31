"""Render the original Cloudrail and Switchyard one-shots using only Python 3.12."""
import argparse
from math import cos, exp, sin, tanh, tau
from pathlib import Path
from random import Random
from struct import pack
import wave

RATE = 48_000


class Cue:
    """A mono source. Times in milliseconds, frequencies in Hz."""

    def __init__(self, duration, seed):
        self.mix = [0.0] * (duration * RATE // 1000)
        self.random = Random(seed)

    def layer(self, at, gain, attack, decay, start, end, sweep, *, noise_q=None):
        """Exponential pitch glide or swept noise band with the same envelope."""
        first = round(at * RATE / 1000)
        phase = prev = older = y1 = y2 = 0.0
        for i in range(first, len(self.mix)):
            ms = 1000 * (i - first) / RATE
            envelope = (1 - exp(-ms / attack)) * exp(-ms / decay)
            omega = tau * (end + (start - end) * exp(-ms / sweep)) / RATE
            if noise_q is None:
                phase += omega
                sample = sin(phase)
            else:
                # Bandpass biquad. Compensate for bandwidth as its centre moves.
                alpha = sin(omega) / (2 * noise_q)
                x = self.random.uniform(-1, 1)
                y = (alpha * (x - older) + 2 * cos(omega) * y1 - (1 - alpha) * y2) / (1 + alpha)
                older, prev = prev, x
                y2, y1 = y1, y
                sample = y * (0.5 * (1 + alpha) / alpha) ** 0.5
            self.mix[i] += gain * envelope * sample

    def scatter(self, times, low, high, gain):
        """Individually damped grains from grit or arcing contacts."""
        pick = self.random.uniform
        for ms in times:
            hz = pick(low, high)
            self.layer(ms, gain * pick(.45, 1), .16, pick(1.2, 4.8),
                       hz, .65 * hz, 3, noise_q=3)
            gain *= .87

    def write(self, path, peak):
        # Short early reflections, soft saturation and a cosine release. Leave
        # headroom for simultaneous effects, including recoils on a hit frame.
        n = len(self.mix)
        dry = self.mix
        taps = ((569, .12), (907, -.084), (1481, .052), (2083, .028))
        samples = []
        for i, value in enumerate(dry):
            value += sum(dry[i - delay] * scale for delay, scale in taps if i >= delay)
            fade = .5 - .5 * cos(tau * .5 * min(1, (n - 1 - i) / 960))
            samples.append(tanh(value * 1.55) * fade)
        scale = 32767 * peak / max(map(abs, samples))
        pcm = pack(f"<{n}h", *(round(x * scale) for x in samples))
        with wave.open(str(path), "wb") as out:
            out.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            out.writeframes(pcm)


def jump():
    cue = Cue(265, 0xC101)
    # Toe push, spring in the boot, then two airy folds of the courier wing.
    cue.layer(0, .43, .65, 15, 260, 105, 8)
    cue.layer(1, .23, .9, 13, 950, 1940, 9, noise_q=1.1)
    cue.layer(7, .30, 7, 48, 230, 675, 69)
    cue.layer(9, .105, 10, 36, 525, 1570, 60)
    cue.layer(6, .42, 24, 53, 390, 2190, 95, noise_q=1.8)
    cue.layer(47, .12, 16, 39, 1280, 4650, 83, noise_q=1)
    cue.scatter((8, 15, 24), 2200, 4100, .08)
    return cue


def land():
    cue = Cue(295, 0xC102)
    # Staggered heel contacts and hollow deck resonance followed by sole scuff.
    for ms, gain in ((0, 1), (27, .54)):
        cue.layer(ms, .64 * gain, 1, 34, 187, 76, 10)
        cue.layer(ms + 1, .35 * gain, .65, 17, 359, 227, 14)
        cue.layer(ms, .34 * gain, .4, 9, 2700, 610, 6, noise_q=1.3)
        cue.layer(ms + 2, .24 * gain, 2, 31, 440, 215, 19, noise_q=1)
    cue.layer(37, .15, 9, 43, 1760, 546, 29, noise_q=.9)
    cue.scatter((5, 9, 24, 45, 51, 75, 111, 123), 1240, 3980, .13)
    return cue


def pulse():
    cue = Cue(215, 0x5901)
    # Relay snap and rapidly collapsing discharge, with a short inductive tail.
    cue.layer(0, .38, .18, 5, 4250, 1630, 3, noise_q=1.3)
    cue.layer(1, .45, .6, 31, 1330, 142, 17)
    cue.layer(1, .18, .8, 21, 2460, 322, 14)
    cue.layer(2, .48, 1.5, 29, 280, 92, 16)
    cue.layer(4, .27, 4, 30, 3070, 480, 19, noise_q=2.7)
    cue.layer(32, .12, 6, 19, 627, 284, 22, noise_q=7)
    cue.scatter((0, 2, 8, 18, 33), 2850, 6600, .135)
    return cue


def impact():
    cue = Cue(365, 0x5902)
    # Chassis compression, inharmonic panel modes and skittering metal flakes.
    cue.layer(0, .65, .5, 46, 207, 68, 11)
    cue.layer(1, .45, .3, 24, 1090, 214, 9, noise_q=.85)
    cue.layer(0, .33, .2, 9, 5570, 1940, 7, noise_q=1.4)
    for hz, level, decay in ((367, .24, 47), (921, .17, 71), (1561, .11, 52), (2717, .08, 43)):
        cue.layer(2, level, .6, decay, hz * 1.025, hz, 7)
    cue.layer(17, .25, 3, 52, 490, 168, 28, noise_q=.9)
    cue.scatter((4, 9, 24, 31, 46, 68, 74, 107, 134, 181), 1750, 5870, .23)
    return cue


if __name__ == "__main__":
    kits = {"PlatformerKit": ((jump, .62), (land, .64)),
            "TopDownStarter": ((pulse, .58), (impact, .68))}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--template", choices=kits)
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parent)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name, cues in kits.items():
        if args.template is None or name == args.template:
            for generate, headroom in cues:
                generate().write(args.output / (generate.__name__ + ".wav"), headroom)
