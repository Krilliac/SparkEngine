"""Compare matching Cinderfall SDR captures at 60 Hz. Requires NumPy and Pillow.

python Compare.py dx11 dx12 ultra --first 950 --count 120 --slow slow --sheet comparison.png

This checks the saved pixels. Use renderer logs for delivery order, timing and fence evidence.
"""

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont


WIDTH, HEIGHT = 640, 360
FPS = 60
IMPACT = 16 * FPS
SLOW_COUNT = 12
STREAMS = ("DX11", "DX12", "DX12 Ultra")

# Same-feature controls should differ by rounding at most. Apply these limits
# per frame, so a single mismatched frame cannot disappear in a sequence mean.
MAX_MAE = 0.5
MAX_P99 = 2
MIN_MOTION = 0.05
# TraceLight starts at 16 s. Compare against the pre-impact FXC/DXC difference
# floor. Require a sustained change, not a single bright flash or a few pixels.
LUMA_STEP = 4
MIN_EXTRA_FRACTION = 0.001
MIN_POST_SHARE = 0.25


def check_inventory(folder, frames):
    expected = {f"frame-{i:05}.bmp" for i in frames}
    actual = {p.name for p in folder.iterdir() if p.suffix.lower() == ".bmp"}
    if actual != expected:
        missing = sorted(expected - actual)
        extra = sorted(actual - expected)
        raise ValueError(f"{folder} expected {len(expected)} BMPs, found {len(actual)}, "
                         f"missing {missing[:5]}, unexpected {extra[:5]}")


def read_frame(folder, frame):
    path = folder / f"frame-{frame:05}.bmp"
    with Image.open(path) as image:
        if image.format != "BMP" or image.size != (WIDTH, HEIGHT):
            raise ValueError(f"{path} expected {WIDTH}x{HEIGHT} BMP, found {image.format} {image.size}")
        rgb = np.asarray(image.convert("RGB"))
    return rgb, hashlib.sha256(rgb).digest()


def p99(histogram):
    # Nearest-rank percentile of absolute differences in 8-bit channel values.
    rank = (99 * int(histogram.sum()) + 99) // 100
    return int(np.searchsorted(histogram.cumsum(), rank))


def lighting_fraction(control, ultra):
    # Absolute difference in display luma, not scene radiance or HDR luminance.
    delta = ultra.astype(np.float32) - control
    luma = delta[:, :, 0] * 0.2126 + delta[:, :, 1] * 0.7152 + delta[:, :, 2] * 0.0722
    return float(np.mean(np.abs(luma) >= LUMA_STEP))


def font(size, bold=False):
    for name in (("segoeuib.ttf", "DejaVuSans-Bold.ttf") if bold else ("segoeui.ttf", "DejaVuSans.ttf")):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            continue
    return ImageFont.load_default()


def contact_sheet(samples, labels, output):
    # Keep captures at native resolution. All labels live outside the pixels.
    left, top, gap = 194, 154, 12
    width = left + 3 * WIDTH + 2 * gap + 32
    height = top + len(samples) * (HEIGHT + gap) + 22
    sheet = Image.new("RGB", (width, height), "#111619")
    draw = ImageDraw.Draw(sheet)
    white, muted, amber = "#F5F4F0", "#AABAC0", "#FFAF65"
    title, heading, body, small = font(40, True), font(25, True), font(22), font(18)
    draw.text((32, 18), "CINDERFALL", white, font=title)
    draw.text((width - 32, 44), "SHATTERED ORBIT    /    640 x 360    /    SDR    /    60 Hz",
              muted, font=body, anchor="rm")
    draw.line((32, 87, width - 32, 87), fill="#364348", width=2)
    draw.text((32, 111), "FILM TIME", muted, font=small)
    for col, name in enumerate(STREAMS):
        x = left + col * (WIDTH + gap)
        draw.text((x, 101), name, white, font=heading)
        draw.text((x + WIDTH, 120), "CONTROL" if col < 2 else "RAY TRACING", muted, font=small, anchor="rm")
        draw.line((x, top - 5, x + WIDTH - 1, top - 5), fill=amber if col == 2 else "#78B4BF", width=3)
    for row, (frame, images) in enumerate(samples.items()):
        y = top + row * (HEIGHT + gap)
        mid = y + HEIGHT // 2
        draw.text((32, mid - 50), f"F {frame:05}", white, font=heading)
        draw.text((32, mid - 13), f"{frame / FPS:.3f} s", muted, font=body)
        draw.text((32, mid + 30), labels[frame], amber, font=small)
        for col, pixels in enumerate(images):
            sheet.paste(Image.fromarray(pixels), (left + col * (WIDTH + gap), y))
    sheet.save(output, format="PNG")


def compare(args, frames):
    folders = dict(zip(STREAMS, (args.dx11, args.dx12, args.ultra)))
    if args.slow:
        folders["slow"] = args.slow
    if len({path.resolve() for path in folders.values()}) != len(folders):
        raise ValueError("each stream requires its own capture directory")
    for name, path in folders.items():
        check_inventory(path, frames[:SLOW_COUNT] if name == "slow" else frames)

    labels = {frames.start: "Start", frames.stop - 1: "End", 959: "Contraction",
              966: "Rebound", 980: "Near bay", 992: "Middle bay", 1007: "Far bay"}
    samples, previous = {}, {}
    seen = {name: {} for name in folders}
    motion = {name: [] for name in STREAMS}
    histogram = np.zeros(256, dtype=np.int64)
    means, percentiles, lighting = [], [], []
    ray_effect = []
    if args.masked:
        check_inventory(args.masked, frames)
    mismatches = []
    for frame in frames:
        pixels = {}
        for name, folder in folders.items():
            if name == "slow" and frame >= frames.start + SLOW_COUNT:
                continue
            rgb, digest = read_frame(folder, frame)
            if digest in seen[name]:
                raise ValueError(f"{name} frame {frame} repeats {seen[name][digest]}")
            seen[name][digest] = frame
            if name == "slow":
                if seen["DX12"].get(digest) != frame:
                    mismatches.append(frame)
                continue
            pixels[name] = rgb
            if name in previous:
                step = np.abs(rgb.astype(np.int16) - previous[name])
                motion[name].append(float(step.mean()))
            previous[name] = rgb

        if frame in labels:
            samples[frame] = list(pixels.values())
        diff = np.abs(pixels["DX11"].astype(np.int16) - pixels["DX12"])
        bins = np.bincount(diff.ravel(), minlength=256)
        histogram += bins
        means.append(float(diff.mean()))
        percentiles.append(p99(bins))
        lighting.append(lighting_fraction(pixels["DX12"], pixels["DX12 Ultra"]))
        if args.masked:
            masked, _ = read_frame(args.masked, frame)
            delta = np.abs(masked.astype(np.int16) - pixels["DX12 Ultra"])
            if frame < IMPACT and delta.any():
                raise ValueError(f"masked Ultra diverged before the first shard at frame {frame}")
            if frame >= IMPACT:
                ray_effect.append(float((delta.max(axis=2) >= LUMA_STEP).mean()))

    report = evaluate(frames, motion, means, percentiles, histogram, lighting, mismatches)
    if args.masked:
        report["ultra_ray_effect"] = {"mean_fraction_after_impact": float(np.mean(ray_effect)),
                                      "min_channel_difference": LUMA_STEP}
        if np.mean(ray_effect) < MIN_EXTRA_FRACTION:
            report["failures"].append("masking DXR geometry had no significant effect")
            report["passed"] = False
    contact_sheet(samples, labels, args.sheet)
    report["sheet"] = str(args.sheet)
    report["sheet_frames"] = list(samples)
    report["unique_rgb_frames"] = {name: len(hashes) for name, hashes in seen.items()}
    report["slow_exact_matches"] = len(seen["slow"]) - len(mismatches) if args.slow else None
    return report


def evaluate(frames, motion, means, percentiles, histogram, lighting, mismatches):
    failures = []
    for name, steps in motion.items():
        if min(steps) < MIN_MOTION:
            failures.append(f"{name} insufficient motion to frame {frames.start + 1 + steps.index(min(steps))}")
    control_motion = [abs(a - b) for a, b in zip(motion["DX11"], motion["DX12"])]
    if max(control_motion) > MAX_MAE:
        failures.append(f"control motion diverged at {frames.start + 1 + control_motion.index(max(control_motion))}")
    bad_frames = [i for i, mean, tail in zip(frames, means, percentiles) if mean > MAX_MAE or tail > MAX_P99]
    if bad_frames:
        failures.append(f"control error above tolerance at {bad_frames}")
    if mismatches:
        failures.append(f"slow readback disagrees with DX12 at {mismatches}")

    split = IMPACT - frames.start
    baseline = float(np.median(lighting[:split]))
    post = lighting[split:]
    changed = sum(x >= baseline + MIN_EXTRA_FRACTION for x in post)
    if changed < MIN_POST_SHARE * len(post):
        failures.append("insufficient sustained Ultra luma difference after impact")

    return {
        "passed": not failures, "failures": failures, "first": frames.start, "count": len(frames),
        "min_motion_required": MIN_MOTION,
        "control": {"mean_abs": float(np.mean(means)), "p99_abs": p99(histogram),
                    "worst_frame_mean_abs": max(means), "worst_frame_p99_abs": max(percentiles),
                    "max_motion_gap": max(control_motion), "mean_limit": MAX_MAE, "p99_limit": MAX_P99},
        "motion": {name: {"min": min(steps), "mean": float(np.mean(steps)), "steps": len(steps)}
                   for name, steps in motion.items()},
        "ultra_vs_dx12": {"luma_step": LUMA_STEP, "pre_median_fraction": baseline,
                          "post_median_fraction": float(np.median(post)), "extra_fraction": MIN_EXTRA_FRACTION,
                          "changed_frames": changed, "post_frames": len(post), "required_share": MIN_POST_SHARE},
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for backend in ("dx11", "dx12", "ultra"):
        parser.add_argument(backend, type=Path)
    parser.add_argument("--first", type=int, required=True)
    parser.add_argument("--count", type=int, required=True)
    parser.add_argument("--slow", type=Path, help="delayed DX12 repeat of the first 12 frames")
    parser.add_argument("--masked", type=Path, help="Ultra repeat with --mask-rays")
    parser.add_argument("--sheet", type=Path, default=Path("comparison.png"))
    options = parser.parse_args()
    end = options.first + options.count
    if not (0 <= options.first < IMPACT and IMPACT + 4 <= end <= 24 * FPS):
        parser.error("include pre-impact frames and at least four frames from 16 s in the 24 s film at 60 Hz")
    if options.slow and options.count < SLOW_COUNT:
        parser.error("--slow requires at least 12 reference frames")
    if options.sheet.suffix.lower() != ".png":
        parser.error("--sheet must name a PNG")
    try:
        report = compare(options, range(options.first, end))
    except (OSError, ValueError) as error:
        report = {"passed": False, "failures": [str(error)]}
    print(json.dumps(report, indent=2))
    raise SystemExit(0 if report["passed"] else 1)
