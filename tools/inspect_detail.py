import argparse
import json
import math
from pathlib import Path
import sys

from compare_shots import decoded_frame, read_bounded, specification
from contact_sheet import NATIVE_FIELDS, checked_path
from review_shot import parse_meter_regions, require


def pair_totals(luma, mask, a, b):
    from PIL import ImageChops

    covered = ImageChops.multiply(mask.crop(a), mask.crop(b))
    delta = ImageChops.difference(luma.crop(a), luma.crop(b))
    hist = delta.histogram(covered)
    return (sum(hist), sum(code * n for code, n in enumerate(hist)),
            sum(code * code * n for code, n in enumerate(hist)))


def summarize(totals):
    count, absolute, squared = totals
    return {"pairs": count, "sum_absolute_luma_code_delta": absolute,
            "sum_squared_luma_code_delta": squared,
            "mean_absolute_luma_code_delta": absolute / count if count else None,
            "rms_luma_code_delta": math.sqrt(squared / count) if count else None}


def detail_region(rgba):
    from PIL import Image

    w, h = rgba.size
    luma = Image.frombytes("L", (w, h), bytes(
        (2126*r + 7152*g + 722*b + 5000)//10000 for r, g, b, _ in rgba.getdata()))
    mask = rgba.getchannel("A").point([0] + [255]*255)
    horizontal = pair_totals(luma, mask, (0, 0, w-1, h), (1, 0, w, h)) if w > 1 else (0, 0, 0)
    vertical = pair_totals(luma, mask, (0, 0, w, h-1), (0, 1, w, h)) if h > 1 else (0, 0, 0)
    return {"horizontal": summarize(horizontal), "vertical": summarize(vertical),
            "combined": summarize(tuple(a+b for a, b in zip(horizontal, vertical)))}


def inspect_detail(report, read_png, region_args):
    from PIL import Image

    spec = specification(report)
    camera, frames, width, height, renderer, samples, _ = spec
    regions = parse_meter_regions(region_args, width, height)
    require(regions, "specify at least one fixed pixel region")
    effective = None
    results = []
    for i, frame in enumerate(frames):
        meta = report["frames"][i]["native"]
        require(isinstance(meta, dict) and set(meta) == NATIVE_FIELDS, "unexpected native frame settings")
        rgba, _, _, actual = decoded_frame(report, i, spec, read_png, Image)
        if effective is None:
            effective = actual
        require(actual == effective and (renderer == "realistic" or actual == 1),
                "mixed native effective sample counts")
        results.append({"frame": frame, "regions": [
            {**region, **detail_region(rgba.crop(tuple(region["rect"])))} for region in regions]})
    return {"version": 1, "camera_save_id": camera, "requested_frames": frames,
            "render": {"width": width, "height": height, "renderer": renderer, "samples": samples},
            "native_samples": effective, "regions": regions, "frames": results,
            "units": "8-bit Rec.709 display luma code differences between immediate pixel neighbors",
            "alpha": "both pixels must have nonzero alpha; partial alpha is unweighted; no compositing",
            "method": "horizontal/vertical pairs entirely inside each fixed rectangle; combined pools both directions; empty pairs have null means",
            "interpretation": "local display contrast only; not a focus, sharpness, occlusion, segmentation or aesthetic score; renderer declared by review"}


def main():
    parser = argparse.ArgumentParser(description="inspect adjacent-pixel display contrast in fixed regions of a local native shot review")
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--region", nargs=5, action="append", required=True, metavar=("NAME", "X0", "Y0", "X1", "Y1"))
    args = parser.parse_args()
    try:
        manifest = checked_path(args.manifest)
        report = json.loads(read_bounded(manifest))
        result = inspect_detail(report, lambda name: read_bounded(checked_path(manifest.parent / name)), args.region)
        print(json.dumps(result, indent=2, allow_nan=False))
    except (ImportError, KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        print(f"detail inspection failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
