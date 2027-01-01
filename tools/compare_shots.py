import argparse
import hashlib
import io
import json
import math
import os
from pathlib import Path
import stat
import sys

from review_shot import MAX_REPLY, meter_histogram, meter_statistics, parse_meter_regions, require, verify_frame


def read_bounded(path):
    require(not path.is_symlink() and path.is_file(), "expected a regular review file")
    fd = os.open(path, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0))
    with os.fdopen(fd, "rb") as stream:
        info = os.fstat(stream.fileno())
        require(stat.S_ISREG(info.st_mode) and info.st_size <= MAX_REPLY, "review file exceeds bounds")
        data = stream.read(MAX_REPLY + 1)
        require(len(data) <= MAX_REPLY, "review file exceeds bounds")
        return data


def specification(report):
    require(type(report["version"]) is int and report["version"] == 1, "unsupported review version")
    camera = report["camera_save_id"]
    frames = report["requested_frames"]
    render = report["render"]
    require(isinstance(camera, str) and 0 < len(camera) <= 256 and camera.strip() == camera, "invalid camera id")
    require(isinstance(frames, list) and 2 <= len(frames) <= 16 and
            all(type(f) in (int, float) and 0 <= f < 2**53 and math.isfinite(f) for f in frames) and
            all(a < b for a, b in zip(frames, frames[1:])), "invalid frame list")
    width, height, renderer, samples = (render[k] for k in ("width", "height", "renderer", "samples"))
    require(type(width) is int and type(height) is int and 64 <= width <= 1280 and 64 <= height <= 720,
            "invalid review resolution")
    require(renderer in ("quick", "standard", "realistic") and type(samples) is int and
            1 <= samples <= 16 and (renderer == "realistic" or samples == 1), "invalid review render settings")
    regions = report.get("spot_meter", {}).get("regions", [])
    require(isinstance(regions, list) and len(regions) <= 8 and all(
        isinstance(r, dict) and set(r) == {"name", "rect"} and isinstance(r["name"], str) and
        isinstance(r["rect"], list) and len(r["rect"]) == 4 and all(type(n) is int for n in r["rect"])
        for r in regions), "invalid meter region schema")
    require(parse_meter_regions([(r["name"], *map(str, r["rect"])) for r in regions], width, height) == regions,
            "invalid meter regions")
    require(isinstance(report["frames"], list) and len(report["frames"]) == len(frames), "invalid frame records")
    return camera, frames, width, height, renderer, samples, regions


def decoded_frame(report, index, spec, read_png, image_module):
    camera, frames, width, height, _, _, regions = spec
    row = report["frames"][index]
    filename = f"frame-{index + 1:02}.png"
    require(row["file"] == filename, "unexpected review frame filename")
    png = read_png(filename)
    require(len(png) <= MAX_REPLY and hashlib.sha256(png).hexdigest() == row["sha256"], "review png hash mismatch")
    meta = row["native"]
    verify_frame(meta, png, camera, frames[index], width, height)
    with image_module.open(io.BytesIO(png)) as image:
        require(image.format == "PNG" and image.size == (width, height) and image.mode in ("RGB", "RGBA") and
                getattr(image, "n_frames", 1) == 1,
                "unsupported review png format")
        rgba = image.convert("RGBA")
    full = meter_histogram(rgba)
    require(full == meta["tone_histogram"], "decoded frame differs from native histogram")
    meters = []
    for region in regions:
        rect = region["rect"]
        histogram = full if rect == [0, 0, width, height] else meter_histogram(rgba.crop(tuple(rect)))
        meters.append({**region, "tone_histogram": histogram, **meter_statistics(histogram)})
    require(row.get("meter_regions", []) == meters, "decoded frame differs from stored meter regions")
    return rgba, full, meters, meta["samples"]


def pixel_deltas(before, after, rect):
    changed = visible_changed = alpha_changed = newly_clipped = newly_visible_clipped = recovered = 0
    x0, y0, x1, y1 = rect
    xmin, ymin, xmax, ymax = x1, y1, x0, y0
    for index, (a, b) in enumerate(zip(before.getdata(), after.getdata())):
        visible_a, visible_b = a[3] != 0, b[3] != 0
        clip_a = visible_a and 255 in a[:3]
        clip_b = visible_b and 255 in b[:3]
        changed += a != b
        visible_changed += a != b and (visible_a or visible_b)
        alpha_changed += a[3] != b[3]
        if clip_b and not clip_a:
            newly_clipped += 1
            y, x = divmod(index, before.width)
            x, y = x+x0, y+y0
            xmin, ymin = min(xmin, x), min(ymin, y)
            xmax, ymax = max(xmax, x+1), max(ymax, y+1)
        newly_visible_clipped += clip_b and not visible_a
        recovered += clip_a and not clip_b
    return {"rgba_changed_pixels": changed, "visible_union_changed_pixels": visible_changed,
            "alpha_changed_pixels": alpha_changed, "new_any_channel_255_pixels": newly_clipped,
            "new_any_channel_255_bbox": [xmin, ymin, xmax, ymax] if newly_clipped else None,
            "newly_visible_any_channel_255_pixels": newly_visible_clipped,
            "no_longer_any_channel_255_pixels": recovered}


def summarize(histogram):
    return {**meter_statistics(histogram), **{name: histogram[name] for name in (
        "visible_pixels", "transparent_pixels", "partial_alpha_pixels", "opaque_pixels", "any_channel_255_pixels")}}


def difference(a, b):
    return b-a if a is not None and b is not None else None


def compare_region(a, b, hist_a, hist_b, name, rect):
    left, right = summarize(hist_a), summarize(hist_b)
    return {"name": name, "rect": rect, "before": left, "after": right,
            "delta_mean_luma_rec709_code": difference(left["mean_luma_rec709_code"], right["mean_luma_rec709_code"]),
            "delta_mean_rgb_code": [difference(x, y) for x, y in zip(left["mean_rgb_code"], right["mean_rgb_code"])],
            **pixel_deltas(a, b, rect)}


def compare_manifests(before, after, read_before, read_after, image_module):
    spec = specification(before)
    require(spec == specification(after), "review camera, frames, render settings or meter regions differ")
    camera, frames, width, height, renderer, samples, regions = spec
    results = []
    full_rect = [0, 0, width, height]
    for index, frame in enumerate(frames):
        a, ah, am, actual_a = decoded_frame(before, index, spec, read_before, image_module)
        b, bh, bm, actual_b = decoded_frame(after, index, spec, read_after, image_module)
        require(actual_a == actual_b, "native effective sample counts differ")
        full = compare_region(a, b, ah, bh, "full", full_rect)
        rows = []
        for ar, br, region in zip(am, bm, regions):
            rect = region["rect"]
            if rect == full_rect:
                rows.append({**full, "name": region["name"]})
            else:
                rows.append(compare_region(a.crop(tuple(rect)), b.crop(tuple(rect)),
                                           ar["tone_histogram"], br["tone_histogram"], region["name"], rect))
        results.append({"frame": frame, "native_samples": actual_a, "full": full, "meter_regions": rows})
    return {"version": 1, "camera_save_id": camera, "render": {"width": width, "height": height,
            "renderer": renderer, "samples": samples}, "requested_frames": frames, "frames": results,
            "units": "8-bit display code values, not physical light or exposure stops",
            "alpha": "zero alpha excluded from meter and clipping; partial alpha counted once",
            "comparison": "same camera id and render settings, not verified camera pose; fixed frame pixels; clipping bounding boxes use half-open frame coordinates; not segmentation, correspondence, causality or an aesthetic score"}


def main():
    parser = argparse.ArgumentParser(description="compare fixed pixels from two local shot reviews with the same camera id and render settings; camera pose is not verified")
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    try:
        from PIL import Image
        left = json.loads(read_bounded(args.before))
        right = json.loads(read_bounded(args.after))
        result = compare_manifests(left, right, lambda name: read_bounded(args.before.parent / name),
                                   lambda name: read_bounded(args.after.parent / name), Image)
        print(json.dumps(result, indent=2, allow_nan=False))
    except (ImportError, KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        print(f"comparison failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
