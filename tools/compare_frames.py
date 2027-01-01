import argparse
import json
import math
from pathlib import Path
import sys

from compare_shots import compare_region, decoded_frame, read_bounded, specification
from contact_sheet import NATIVE_FIELDS, checked_path
from review_shot import meter_histogram, parse_meter_regions, require


def absolute_changes(before, after):
    from PIL import ImageChops

    diff = ImageChops.difference(before, after)
    nonzero = [0] + [255] * 255
    mask = ImageChops.multiply(before.getchannel("A").point(nonzero), after.getchannel("A").point(nonzero))
    visible = mask.histogram()[255]

    def total(hist):
        return sum(code * count for code, count in enumerate(hist))

    return {"co_visible_pixels": visible,
            "mean_absolute_rgb_code_delta_co_visible": [
                total(diff.getchannel(channel).histogram(mask)) / visible if visible else None
                for channel in ("R", "G", "B")],
            "mean_absolute_alpha_code_delta": total(diff.getchannel("A").histogram()) / (before.width * before.height)}


def compare_frames(report, read_png, region_args, threshold=None):
    from PIL import Image

    spec = specification(report)
    camera, frames, width, height, renderer, samples, _ = spec
    regions = parse_meter_regions(region_args, width, height)
    require(regions, "specify at least one fixed pixel region")
    require(threshold is None or type(threshold) in (int, float) and math.isfinite(threshold)
            and 0 <= threshold <= 1, "max changed fraction must be in [0, 1]")
    native_samples = None
    previous = None
    intervals = []
    for index, frame in enumerate(frames):
        meta = report["frames"][index]["native"]
        require(isinstance(meta, dict) and set(meta) == NATIVE_FIELDS, "unexpected native frame settings")
        rgba, _, _, actual = decoded_frame(report, index, spec, read_png, Image)
        if native_samples is None:
            native_samples = actual
        require(actual == native_samples and (renderer == "realistic" or actual == 1),
                "mixed native effective sample counts")
        current = []
        for region in regions:
            crop = rgba.crop(tuple(region["rect"]))
            current.append((crop, meter_histogram(crop)))
        if previous is not None:
            results = []
            for region, (a, ah), (b, bh) in zip(regions, previous, current):
                result = compare_region(a, b, ah, bh, region["name"], region["rect"])
                fraction = result["visible_union_changed_pixels"] / (a.width * a.height)
                result.update(absolute_changes(a, b))
                result["visible_union_changed_fraction"] = fraction
                if threshold is not None:
                    result["above_changed_fraction_limit"] = fraction > threshold
                results.append(result)
            intervals.append({"from_frame": frames[index-1], "to_frame": frame,
                              "from_label": "frame " + json.dumps(frames[index-1], allow_nan=False),
                              "to_label": "frame " + json.dumps(frame, allow_nan=False),
                              "regions": results})
        previous = current
    result = {"version": 1, "camera_save_id": camera, "requested_frames": frames,
              "render": {"width": width, "height": height, "renderer": renderer, "samples": samples},
              "native_samples": native_samples, "regions": regions, "intervals": intervals,
              "units": "8-bit display code values; changed fractions divide by total rectangle pixels",
              "comparison": "adjacent requested frames, fixed screen-space rectangles; no segmentation, motion compensation, camera pose verification, flicker verdict or aesthetic score; renderer declared by review"}
    if threshold is not None:
        result["max_changed_fraction"] = threshold
    return result


def main():
    parser = argparse.ArgumentParser(description="compare adjacent frames in fixed pixel regions of one local native shot review")
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--region", nargs=5, action="append", required=True, metavar=("NAME", "X0", "Y0", "X1", "Y1"))
    parser.add_argument("--max-changed-fraction", type=float, help="optional caller-defined visible change fraction limit")
    args = parser.parse_args()
    try:
        manifest = checked_path(args.manifest)
        report = json.loads(read_bounded(manifest))
        result = compare_frames(report, lambda name: read_bounded(checked_path(manifest.parent / name)),
                                args.region, args.max_changed_fraction)
        print(json.dumps(result, indent=2, allow_nan=False))
    except (ImportError, KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        print(f"frame comparison failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
