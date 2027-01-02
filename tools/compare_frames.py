import argparse
import json
import math
from pathlib import Path
import sys

from compare_shots import background_request, compare_region, decoded_frame, decoded_pass, pass_deltas, pass_manifest_rows, read_bounded, specification
from contact_sheet import NATIVE_FIELDS, checked_path
from review_shot import REVIEW_PASSES, meter_histogram, parse_meter_regions, require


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


def compare_frames(report, read_png, region_args, threshold=None, render_passes=()):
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
    pass_intervals = []
    pass_previous = {}
    if render_passes:
        require(len(render_passes) == len(set(render_passes)) and all(name in REVIEW_PASSES for name in render_passes),
                "choose distinct supported render passes")
        require(renderer != "quick", "render pass comparison requires standard or realistic rendering")
        pass_rows = pass_manifest_rows(report, frames, render_passes)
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
        if render_passes:
            diagnostic = []
            for name in render_passes:
                record = next(entry for entry in pass_rows[index]["passes"] if entry["pass"] == name)
                require(isinstance(record["native"], dict) and set(record["native"]) == NATIVE_FIELDS | {"render_pass"},
                        "unexpected native render pass settings")
                image = decoded_pass(pass_rows[index], index, spec, name, actual, read_png, Image)
                crops = [image.crop(tuple(region["rect"])) for region in regions]
                if name in pass_previous:
                    diagnostic.append({"pass": name, "regions": [
                        {"name": region["name"], **pass_deltas(a, b, region["rect"])}
                        for region, a, b in zip(regions, pass_previous[name], crops)]})
                pass_previous[name] = crops
            if index:
                pass_intervals.append({"from_frame": frames[index-1], "to_frame": frame,
                                       "frame_delta": frame - frames[index-1], "passes": diagnostic})
    result = {"version": 1, "camera_save_id": camera, "requested_frames": frames,
              "render": {"width": width, "height": height, "renderer": renderer, "samples": samples},
              "native_samples": native_samples, "regions": regions, "intervals": intervals,
              "units": "8-bit display code values; changed fractions divide by total rectangle pixels",
              "comparison": "adjacent requested frames, fixed screen-space rectangles; no segmentation, motion compensation, camera pose verification, flicker verdict or aesthetic score; renderer declared by review"}
    if threshold is not None:
        result["max_changed_fraction"] = threshold
    if background_request(report):
        result["render"]["remove_background"] = True
    if render_passes:
        result["render_passes"] = {"requested": list(render_passes), "intervals": pass_intervals,
            "units": "absolute 8-bit display RGB code differences; normalized mean divides by 255; all rectangle pixels counted",
            "comparison": "adjacent explicit frames, same native pass and fixed pixels; half-open bounds; no motion compensation, pose verification, metric depth, physical lighting, flicker verdict or aesthetic score; beauty change limit does not apply to pass diagnostics"}
    return result


def main():
    parser = argparse.ArgumentParser(description="compare adjacent frames in fixed pixel regions of one local native shot review")
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--region", nargs=5, action="append", required=True, metavar=("NAME", "X0", "Y0", "X1", "Y1"))
    parser.add_argument("--max-changed-fraction", type=float, help="optional caller-defined visible change fraction limit")
    parser.add_argument("--render-pass", action="append", choices=REVIEW_PASSES, default=[],
                        help="include adjacent-frame diagnostics for an explicit native display-encoded pass")
    args = parser.parse_args()
    try:
        manifest = checked_path(args.manifest)
        report = json.loads(read_bounded(manifest))
        result = compare_frames(report, lambda name: read_bounded(checked_path(manifest.parent / name)),
                                args.region, args.max_changed_fraction, args.render_pass)
        print(json.dumps(result, indent=2, allow_nan=False))
    except (ImportError, KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        print(f"frame comparison failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
