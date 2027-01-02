"""Render the original starter template one-shots using only Python 3.12."""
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


def reflections(cue, delay_ms, gain):
    """Diffuse the return from the far walls, leaving each dry attack intact."""
    # A cascade of all-pass delays scatters the return without adding pitches.
    echo = cue.mix.copy()
    for lag in (239, 419, 683, 991, 1429):
        line = [0.0] * lag
        for i, x in enumerate(echo):
            slot = i % lag
            echo[i] = line[slot] - .66 * x
            line[slot] = x + .66 * echo[i]
    delay = round(delay_ms * RATE / 1000)
    low = 0.0
    for i in range(delay, len(cue.mix)):
        low += .35 * (echo[i - delay] - low)
        cue.mix[i] += gain * low


def spell():
    cue = Cue(465, 0xAC01)
    # Pip's blade cuts an arc of air. Contact at the crest of the swing
    # rings through the warden's armour and sets the star vibrating.
    cue.layer(0, .47, 11, 49, 380, 2780, 67, noise_q=1.4)
    cue.layer(1, .34, 6, 41, 145, 813, 79, noise_q=4)
    cue.layer(12, .15, 11, 51, 790, 2890, 82)
    cue.layer(65, .56, .6, 41, 317, 97, 12)
    cue.layer(65, .38, .25, 11, 5260, 1230, 7, noise_q=1.5)
    cue.layer(68, .23, 1, 37, 1100, 333, 16, noise_q=1.8)
    for hz, level, decay in ((447, .19, 51), (1162, .15, 96), (1170, .08, 87), (2951, .09, 61)):
        cue.layer(66, level, .9, decay, hz * 1.04, hz, 8)
    cue.scatter((70, 74, 89, 113, 145, 161), 2870, 7800, .19)
    return cue


def harvest():
    cue = Cue(1180, 0xAC02)
    # A wooden catch lets go. Follow the Harvest Star's 640 ms arc to
    # Pip's mantle, where the little brass bell takes the last impact.
    cue.layer(0, .47, .8, 27, 630, 280, 7)
    cue.layer(0, .35, .5, 10, 3350, 895, 5, noise_q=1.3)
    cue.layer(4, .31, 3, 33, 890, 462, 9, noise_q=5)
    cue.scatter((3, 7, 24, 38, 67), 1830, 5300, .21)
    cue.layer(10, .37, 68, 193, 460, 2930, 202, noise_q=3.8)
    cue.layer(17, .21, 54, 124, 622, 1510, 160, noise_q=46)
    cue.layer(271, .23, 87, 149, 2990, 480, 240, noise_q=4.7)
    cue.layer(361, .14, 106, 107, 1750, 680, 222, noise_q=51)
    cue.layer(634, .29, .9, 23, 410, 180, 8)
    cue.layer(639, .27, .5, 16, 4210, 1730, 7, noise_q=1.7)
    for hz, level, decay in ((987, .26, 118), (995, .11, 120), (2251, .13, 91), (3847, .07, 60)):
        cue.layer(640, level, 1.6, decay, hz * 1.009, hz, 5)
    cue.scatter((637, 648, 675, 703, 741), 3070, 5700, .12)
    reflections(cue, 26, .21)
    return cue


def portal():
    cue = Cue(1480, 0xAE01)
    # The fifth lamp locks. The gate draws in air, snaps open, then
    # settles into the low flutter of two nearly coincident resonances.
    cue.layer(0, .43, .3, 12, 3150, 630, 8, noise_q=1.2)
    cue.layer(1, .40, 1, 43, 529, 134, 17)
    cue.layer(2, .22, .6, 82, 1860, 1720, 8)
    cue.layer(2, .56, 88, 137, 2320, 151, 113, noise_q=2.2)
    cue.layer(9, .36, 56, 159, 114, 785, 189, noise_q=11)
    cue.layer(168, .51, 3, 138, 204, 73, 49)
    cue.layer(169, .65, .7, 42, 1940, 183, 39, noise_q=1.3)
    cue.layer(172, .29, 28, 221, 210, 1470, 158, noise_q=2)
    for hz in (171, 177):
        cue.layer(204, .16, 33, 249, 326, hz, 83)
    for ms, hz in ((187, 2300), (237, 1657), (321, 2079), (438, 1354), (569, 2560)):
        cue.layer(ms, .093, 8, 134, hz * .77, hz, 104, noise_q=51)
    cue.scatter((169, 186, 203, 244, 310, 363, 422), 2230, 6160, .16)
    reflections(cue, 51, .36)
    return cue


def strike():
    cue = Cue(320, 0xAE02)
    # Fast mana arc into the hollow hull of the court's training bot.
    cue.layer(0, .29, .4, 22, 3650, 551, 13)
    cue.layer(0, .29, .8, 13, 5340, 2310, 6, noise_q=2.4)
    cue.layer(9, .62, .45, 33, 328, 95, 9)
    cue.layer(9, .39, .6, 19, 1630, 292, 11, noise_q=.9)
    cue.layer(13, .24, .8, 55, 439, 368, 13)
    cue.layer(13, .15, .4, 44, 846, 832, 6)
    cue.layer(16, .11, .5, 39, 2207, 2163, 10)
    cue.layer(46, .22, 2, 33, 710, 293, 16, noise_q=4)
    cue.scatter((9, 12, 19, 37, 56, 58, 99), 2230, 6880, .22)
    return cue


def shot():
    cue = Cue(315, 0xB701)
    # Gull 07. Keep the breech report short for the 200 ms fire interval.
    # The quieter slap off the loading bay can overlap the following round.
    cue.layer(0, .64, .12, 5, 6930, 2210, 3, noise_q=.83)
    cue.layer(0, .56, .33, 16, 2890, 417, 8, noise_q=.73)
    cue.layer(1, .74, .6, 29, 321, 85, 6)
    cue.layer(2, .63, 1, 42, 448, 108, 13, noise_q=1.3)
    cue.layer(4, .30, .85, 15, 1150, 303, 6)
    cue.layer(8, .24, 2, 38, 1060, 510, 15, noise_q=2.1)
    cue.layer(32, .21, .3, 13, 3100, 1740, 6, noise_q=2)
    cue.layer(33, .14, .45, 24, 1308, 1270, 9)
    cue.layer(61, .21, 3, 44, 930, 237, 27, noise_q=.84)
    cue.layer(88, .14, 2, 31, 1650, 551, 14, noise_q=1.3)
    cue.scatter((1, 3, 7, 32, 34, 48, 69), 2630, 7340, .18)
    reflections(cue, 33, .29)
    return cue


def reload():
    cue = Cue(995, 0xB702)
    # Release and extract the pack, swing through maximum extension at
    # 500 ms, seat the replacement and snap shut just before ready.
    cue.layer(0, .30, .5, 13, 1740, 1180, 7)
    cue.layer(0, .36, .25, 13, 4270, 860, 4, noise_q=1.6)
    cue.layer(16, .28, .3, 19, 670, 381, 4)
    cue.layer(44, .35, 25, 63, 660, 3200, 101, noise_q=2.7)
    cue.layer(91, .25, 16, 109, 433, 243, 116, noise_q=1.2)
    cue.scatter((107, 120, 144, 153, 192, 231), 2270, 5560, .21)
    cue.layer(291, .18, 40, 96, 2000, 584, 66, noise_q=.8)
    cue.layer(517, .26, 32, 73, 3640, 830, 103, noise_q=2)
    cue.layer(557, .28, 12, 83, 487, 231, 72, noise_q=2.6)
    for ms, gain, hz in ((671, 1, 201), (703, .46, 315), (859, .80, 370), (896, .72, 244)):
        cue.layer(ms, .48 * gain, .45, 18, hz * 2.8, hz, 6)
        cue.layer(ms, .39 * gain, .18, 10, 4990, 683, 4, noise_q=1.3)
        cue.layer(ms + 1, .14 * gain, .45, 26, hz * 6.1, hz * 5.93, 4)
    cue.layer(793, .23, 9, 44, 850, 3470, 52, noise_q=3)
    cue.scatter((662, 666, 682, 709, 860, 875, 899), 3240, 7410, .19)
    return cue


def leap():
    cue = Cue(425, 0x1501)
    # Iona pushes off stone. The coat catches air before the lighter
    # silk pennant whips past the ear in two quick folds.
    cue.layer(0, .53, .9, 28, 214, 79, 13)
    cue.layer(1, .34, 2, 29, 540, 292, 14, noise_q=1.3)
    cue.layer(3, .25, .9, 12, 2430, 951, 9, noise_q=1)
    cue.scatter((1, 4, 11, 29, 31, 44, 69), 1570, 5320, .15)
    cue.layer(12, .41, 34, 79, 233, 1080, 128, noise_q=1.4)
    cue.layer(14, .23, 19, 89, 275, 1400, 180, noise_q=12)
    for ms, gain in ((56, .30), (123, .19)):
        cue.layer(ms, gain, 13, 39, 880, 3800, 48, noise_q=1.4)
        cue.layer(ms + 9, gain * .6, 5, 33, 2760, 720, 25, noise_q=1.9)
    return cue


def beacon():
    cue = Cue(1360, 0x1502)
    # The iris escapement clicks over. Crystal modes bloom into a
    # wind-blown halo that hangs over the distant islets.
    cue.layer(0, .51, .4, 23, 760, 253, 8)
    cue.layer(0, .39, .2, 9, 4630, 1420, 6, noise_q=1.7)
    cue.scatter((7, 26, 41, 53, 63, 71), 2120, 5360, .24)
    cue.layer(72, .36, 1, 51, 319, 129, 15)
    cue.layer(75, .33, 19, 154, 422, 2360, 220, noise_q=2.9)
    for hz, level, decay in ((726, .19, 241), (730, .13, 234), (1790, .14, 235),
                             (3286, .087, 147), (5204, .048, 92)):
        cue.layer(76, level, 3, decay, hz * .963, hz, 42)
    cue.layer(110, .37, 96, 246, 292, 643, 188, noise_q=8)
    cue.layer(184, .16, 154, 209, 830, 4010, 330, noise_q=2)
    reflections(cue, 44, .38)
    return cue


def blast():
    cue = Cue(530, 0x1C01)
    # Ion Court elimination. A pair of crossing discharges collapse
    # into a heavy centre hit and a spray of sparks on the tiles.
    cue.layer(0, .54, .18, 9, 4240, 1040, 5, noise_q=1.1)
    cue.layer(0, .32, 1, 57, 1560, 112, 36)
    cue.layer(1, .19, 2, 34, 164, 2310, 114)
    cue.layer(5, .63, 1, 66, 267, 63, 19)
    cue.layer(7, .72, .7, 37, 1670, 133, 28, noise_q=.95)
    cue.layer(9, .29, 6, 64, 790, 205, 46, noise_q=2.2)
    cue.layer(55, .27, 4, 51, 1220, 481, 44, noise_q=.9)
    cue.layer(91, .14, 13, 76, 2210, 260, 96, noise_q=8)
    cue.scatter((17, 31, 44, 48, 72, 96, 133, 149, 174, 226), 2370, 7430, .25)
    reflections(cue, 31, .26)
    return cue


def shield():
    cue = Cue(895, 0x1C02)
    # The centre shield lights at the end of the countdown. An expanding
    # field and a resonant lock leave room for the first elimination.
    cue.layer(0, .41, .4, 19, 1030, 274, 9)
    cue.layer(1, .32, .4, 12, 4320, 760, 7, noise_q=1.4)
    cue.layer(4, .32, 16, 119, 73, 394, 99)
    cue.layer(5, .24, 19, 109, 131, 776, 92)
    cue.layer(7, .42, 26, 110, 370, 4300, 178, noise_q=3)
    cue.layer(142, .50, 1.4, 66, 206, 81, 30)
    cue.layer(145, .29, .35, 34, 3140, 564, 16, noise_q=1.2)
    for hz in (388, 397, 1107, 1814):
        cue.layer(148, .12, 5, 144, hz * 1.13, hz, 47)
    cue.layer(160, .17, 39, 125, 1690, 440, 128, noise_q=6)
    reflections(cue, 29, .23)
    return cue


if __name__ == "__main__":
    kits = {"PlatformerKit": ((jump, .62), (land, .64)),
            "TopDownStarter": ((pulse, .58), (impact, .68)),
            "RPGStarter": ((spell, .61), (harvest, .60)),
            "MMOStarter": ((portal, .61), (strike, .60)),
            "FPSStarter": ((shot, .69), (reload, .61)),
            "ThirdPersonStarter": ((leap, .59), (beacon, .61)),
            "MultiplayerArena": ((blast, .60), (shield, .62))}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--template", choices=kits)
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parent)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name, cues in kits.items():
        if args.template is None or name == args.template:
            for generate, headroom in cues:
                generate().write(args.output / (generate.__name__ + ".wav"), headroom)
