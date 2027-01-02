"""Check a completed 60 Hz Cinderfall capture. Usage: CheckFracture.py LOG FRAMES [--full]."""

import argparse
import hashlib
import re
import struct
from pathlib import Path


def require(ok, reason):
    if not ok:
        raise SystemExit(f"FAIL: {reason}")


def check_log(path, full):
    raw = path.read_bytes()
    log = raw.decode("utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig", errors="replace")
    require("Cinderfall:" not in log, "renderer reported an error")

    def one(pattern):
        matches = re.findall(pattern, log)
        require(len(matches) == 1, f"expected one log record matching {pattern}")
        return tuple(map(int, matches[0]))

    bodies, peak, steps, hz, added, floor, pillars, pairs = one(
        r"Jolt dynamic=(\d+) peak_active=(\d+) steps=(\d+) hz=(\d+) contacts_added=(\d+) "
        r"floor=(\d+) pillars=(\d+) shard_pairs=(\d+)\b")
    require((bodies, peak, steps, hz) == (8192, 8192, 960, 120), "unexpected Jolt population or timestep")
    require(min(floor, pillars, pairs) > 0 and added == floor + pillars + pairs, "missing or inconsistent contacts")
    candidates, clustered, retained, slots, discarded, payload, largest = one(
        r"(?m)^Jolt impact candidates=(\d+) clustered=(\d+) retained=(\d+) peak=(\d+) discarded=(\d+) "
        r"peak_payload=(\d+) largest_group=(\d+)\r?$")
    require(discarded == 0 and candidates == retained + clustered <= floor, "lost or inconsistent floor impacts")
    # The bake must exercise slot reuse. Slot and payload peaks can occur on different ticks.
    require(1024 <= slots <= 2048 < retained, f"unexpected impact slot usage: {slots} peak, {retained} total")
    require(1 < largest <= clustered + 1 and candidates <= retained * largest, "inconsistent impact group size")
    require(bodies <= payload <= min(24576, slots * largest, slots + clustered) and largest <= payload,
            f"unexpected peak impact payload: {payload}")
    heavy, outbound = one(r"Jolt heavy masonry=(\d+) outward_over_2m_and_rising_at_250ms=(\d+)(?=\s|$)")
    require(heavy == 464 and heavy * 9 <= outbound * 10 <= heavy * 10,
            f"invalid outward masonry motion at 250 ms: {outbound}/{heavy}")
    sample = one(r"Jolt 60 fps sample active\[1006\]=(\d+) active\[1007\]=(\d+) far=(\d+)\b")
    require(sample == (5488, 8192, 2704), f"wrong outer bay release: {sample}")

    width, height = one(r"(\d+)x(\d+) quality 2\s+startup ")
    require(width > 0 and height > 0, "invalid capture size")
    # The trailing fps value is throughput. Progress is emitted once per second of film.
    progress = re.findall(r"frame-(\d+)\.bmp\s+(\d+)/(\d+)\s+[\d.]+ s\s+[\d.]+ fps", log)
    require(progress, "missing capture progress")
    start, _, count = map(int, progress[0])
    require(start <= 959 and 1007 < start + count <= 1440 and count > 60, "capture must span impact and bay releases")
    require(not full or (start, count) == (0, 1440), "expected the complete 24-second film")
    marks = sorted({1, *range(60, count + 1, 60), count})
    require([tuple(map(int, row)) for row in progress] == [(start + i - 1, i, count) for i in marks],
            "missing, repeated or out-of-order progress, or wrong film clock")
    print(f"Jolt: {peak} active, {steps} steps at {hz} Hz, {added} contacts, {sample[2]} far shards at 1007")
    return width, height, range(start, start + count)


def check_frames(folder, width, height, frames):
    require(len(list(folder.glob("frame-*.bmp"))) == len(frames), "unexpected number of BMPs")
    # Sample the star and the right-hand near, middle and far bays at their projected
    # positions. This detects frozen regions, not the identity of individual fragments.
    gates = {"impact": (959, 966, .50), "near": (979, 980, .80),
             "middle": (991, 992, .61), "far": (1006, 1007, .58)}
    before, seen = {}, {}
    size = width * height * 4
    header = struct.pack("<2sI4xIIiiHHII", b"BM", 54 + size, 54, 40, width, -height, 1, 32, 0, size)
    for frame in frames:
        path = folder / f"frame-{frame:05}.bmp"
        data = path.read_bytes()
        require(len(data) == 54 + size and data.startswith(header), f"invalid 32-bit top-down BMP: {path}")
        rgb = memoryview(data)[54:]
        require(data[57::4].count(255) == width * height, f"invalid alpha at {frame}")
        digest = hashlib.sha256(rgb).digest()
        require(digest not in seen, f"frame {frame} repeats {seen.get(digest)}")
        seen[digest] = frame

        for label, (first, last, center) in gates.items():
            if frame not in (first, last):
                continue
            x0 = round(width / 2 + (center - .5) * height * 16 / 9)
            pixels = [rgb[4 * (y * width + x):4 * (y * width + x) + 3].tobytes()
                      for y in range(height * 2 // 5, height * 3 // 5, 2)
                      for x in range(x0 - height // 16, x0 + height // 16, 2) if 0 <= x < width]
            if frame == first:
                before[label] = pixels
                continue
            changed = sum(any(abs(a - b) >= 8 for a, b in zip(p, q)) for p, q in zip(before.pop(label), pixels))
            require(pixels and 100 * changed >= len(pixels), f"{label} region frozen at {first} -> {last}")
            print(f"{label} {first} -> {last}: {changed}/{len(pixels)} RGB samples changed by at least 8")
    print(f"PASS: {len(seen)} distinct {width}x{height} frames, {frames.start} through {frames.stop - 1}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("frames", type=Path)
    parser.add_argument("--full", action="store_true", help="require frames 00000 through 01439")
    args = parser.parse_args()
    try:
        check_frames(args.frames, *check_log(args.log, args.full))
    except OSError as error:
        raise SystemExit(f"FAIL: {error}") from error
