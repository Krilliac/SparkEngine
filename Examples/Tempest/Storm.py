"""Verify the live mixer and exported PCM. Run python Storm.py path/to/Tempest.exe."""

import argparse
import csv
import math
import subprocess
import sys
import tempfile
import wave
from array import array
from pathlib import Path

RATE = 48000


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def render(run, root, name, *options):
    path = root / (name + ".wav")
    turn = name == "turn"
    run("--turn" if turn else "--audio", path, *options)
    length = (10 if turn else 50) * RATE
    with wave.open(str(path), "rb") as source:
        require(source.getparams()[:5] == (2, 2, RATE, length, "NONE"), f"Bad WAV format in {name}")
        pcm = array("h", source.readframes(length))
        if sys.byteorder != "little":
            pcm.byteswap()
    require(len(pcm) == 2 * length, f"Truncated PCM in {name}")
    peak = max(max(pcm), -min(pcm)) / 32768
    require(0.1 < peak < 0.91, f"Out-of-range peak in {name}: {peak}")
    require(pcm[0] == pcm[1] == pcm[-1] == pcm[-2] == 0, f"Missing boundary fade in {name}")
    require(pcm[::2] != pcm[1::2], f"Duplicated mono in {name}")
    return pcm


def rms(pcm, start, end, channel=None):
    window = pcm[round(start * RATE) * 2:round(end * RATE) * 2]
    if channel is not None:
        window = window[channel::2]
    return math.sqrt(sum(x * x for x in window) / len(window)) / 32768


def check(exe, root):
    def run(*args):
        subprocess.run([exe, *args], cwd=root, check=True, timeout=60)

    run("--check-audio")
    path = root / "timeline.csv"
    run("--trace", path)
    with path.open(encoding="utf-8", newline="") as trace:
        rows = list(csv.DictReader(trace))
    require(len(rows) == 3000, "Incomplete trajectory")
    impact = float(rows[-1]["impact_time_s"])
    release = float(rows[-1]["break_time_s"])
    require(0 < release < impact < 49, "No valid cargo impact")
    default = render(run, root, "default")
    alternate = render(run, root, "no wind", "--controls", "1", "0", "1")
    for name, at in (("lashing", release), ("contact", impact), ("thunder", 8.7),
                     ("bridge thunder", 22.4), ("stern thunder", 37.25)):
        before = rms(default, at - 0.25, at)
        after = rms(default, at, at + 0.25)
        require(before > 0 and after > before * 1.3, f"Missing {name} at {at}s: {before} -> {after}")
        print(f"{name} at {at:.3f}s: RMS {before:.4f} -> {after:.4f}")
    wet = rms(default, impact, impact + .25)
    dry = rms(alternate, impact, impact + .25)
    require(0 < dry < wet * .6, f"Unexpected splash without wind: {dry}")
    require(rms(default, 41, 43) > 1.5 * rms(default, 34.6, 36), "Weak deck wash")
    require(rms(default, 19, 21) < rms(default, 16, 18), "Missing bridge attenuation")
    require(rms(alternate, 3, 5) > .005, "Edited preset muted")
    turn = render(run, root, "turn")
    for t, ear in ((.5, 0), (5.5, 1)):
        loud = rms(turn, t, t + .5, ear)
        quiet = rms(turn, t, t + .5, 1 - ear)
        require(loud > quiet * 1.2 > 0, f"Incorrect rotation at {t}s: {loud} vs {quiet}")
    print(f"Stereo PCM passed. No-wind RMS at original impact {dry:.4f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Tempest audio ") as folder:
        check(args.exe.resolve(strict=True), Path(folder))
