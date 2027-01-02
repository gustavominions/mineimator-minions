import argparse
import base64
import hashlib
import http.client
import io
import json
import math
import os
from pathlib import Path
import struct
import sys
import zlib

MAX_REPLY = 16 * 1024 * 1024
REVIEW_PASSES = ("depth", "normal", "shadows")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def png_size(png):
    require(png.startswith(b"\x89PNG\r\n\x1a\n"), "invalid png signature")
    pos = 8
    size = None
    image = False
    while pos + 12 <= len(png):
        length, kind = struct.unpack_from(">I4s", png, pos)
        end = pos + 12 + length
        require(end <= len(png), "truncated png chunk")
        payload = png[pos + 8:end - 4]
        crc = zlib.crc32(kind + payload) & 0xffffffff
        require(crc == struct.unpack_from(">I", png, end - 4)[0], "invalid png crc")
        if pos == 8:
            require(kind == b"IHDR" and length == 13, "invalid png header")
            size = struct.unpack_from(">II", payload)
        elif kind == b"IDAT":
            image = True
        elif kind == b"IEND":
            require(length == 0 and end == len(png) and image, "invalid png end")
            return size
        pos = end
    raise ValueError("missing png end")


def counts(values, length):
    require(isinstance(values, list) and len(values) == length, "invalid native scope bins")
    require(all(type(n) is int and n >= 0 for n in values), "invalid native scope count")
    return sum(values)


def verify_frame(meta, png, camera, frame, width, height):
    require(meta["camera_save_id"] == camera and meta["frame"] == frame, "unexpected native camera or frame")
    require((meta["width"], meta["height"]) == (width, height) == png_size(png), "unexpected native image size")
    require(meta["bytes"] == len(png), "unexpected native png length")
    require(type(meta["samples"]) is int and 0 <= meta["samples"] <= 256, "invalid native sample count")
    histogram = meta["tone_histogram"]
    visible = histogram["visible_pixels"]
    alpha = [histogram[name] for name in ("transparent_pixels", "partial_alpha_pixels", "opaque_pixels")]
    require(counts(alpha, 3) == width * height and visible == alpha[1] + alpha[2], "invalid native alpha counts")
    for name in ("red", "green", "blue", "luma_rec709_code"):
        require(counts(histogram[name], 256) == visible, "invalid native histogram coverage")
    scopes = meta["scopes"]
    waveform = scopes["waveform"]
    require(len(waveform) == 32 and counts([c["visible_pixels"] for c in waveform], 32) == visible,
            "invalid native waveform coverage")
    vectorscope = scopes["vectorscope"]
    require(vectorscope["visible_pixels"] == visible and counts(vectorscope["hue_sectors"], 12) <= visible,
            "invalid native vectorscope coverage")


def parse_meter_regions(rows, width, height):
    require(len(rows) <= 8, "choose up to 8 named meter regions")
    regions = []
    names = set()
    rectangles = set()
    area = 0
    for name, *coords in rows:
        require(0 < len(name) <= 64 and name.isascii() and
                all(c.isalnum() or c in "_-" for c in name) and name not in names,
                "meter region names must be distinct ascii letters, digits, underscores or hyphens")
        require(len(coords) == 4 and all(v.isascii() and v.isdecimal() and len(v) <= 5 for v in coords),
                "meter rectangles require four nonnegative integer pixel coordinates")
        rect = tuple(map(int, coords))
        x0, y0, x1, y1 = rect
        require(0 <= x0 < x1 <= width and 0 <= y0 < y1 <= height and rect not in rectangles,
                "meter rectangles must be distinct, nonempty and inside the rendered frame")
        names.add(name)
        rectangles.add(rect)
        area += (x1-x0)*(y1-y0)
        regions.append({"name": name, "rect": list(rect)})
    require(area <= 4*width*height, "total meter rectangle area exceeds four rendered frames")
    return regions


def meter_histogram(rgba):
    names = ("red", "green", "blue", "luma_rec709_code")
    bins = [[0]*256 for _ in names]
    transparent = partial = opaque = black = white = low = high = 0
    for r, g, b, a in rgba.getdata():
        if a == 0:
            transparent += 1
            continue
        if a == 255:
            opaque += 1
        else:
            partial += 1
        bins[0][r] += 1
        bins[1][g] += 1
        bins[2][b] += 1
        bins[3][(2126*r + 7152*g + 722*b + 5000)//10000] += 1
        minimum, maximum = min(r,g,b), max(r,g,b)
        black += maximum == 0
        white += minimum == 255
        low += minimum == 0
        high += maximum == 255
    return {"transparent_pixels": transparent, "partial_alpha_pixels": partial, "opaque_pixels": opaque,
            "visible_pixels": opaque+partial, "rgb_black_pixels": black, "rgb_white_pixels": white,
            "any_channel_zero_pixels": low, "any_channel_255_pixels": high, **dict(zip(names,bins))}


def meter_statistics(histogram):
    visible = histogram["visible_pixels"]

    def mean(name):
        return sum(i*n for i,n in enumerate(histogram[name]))/visible if visible else None

    def percentile(p):
        if not visible:
            return None
        rank = (visible*p+99)//100
        total = 0
        for i,n in enumerate(histogram["luma_rec709_code"]):
            total += n
            if total >= rank:
                return i
        raise ValueError("invalid meter histogram percentile")

    return {"mean_rgb_code": [mean(k) for k in ("red","green","blue")],
            "mean_luma_rec709_code": mean("luma_rec709_code"),
            "luma_percentile_code": {f"p{p}": percentile(p) for p in (10,50,90)}}


def meter_frame(png, meta, regions, image_module):
    width, height = meta["width"], meta["height"]
    with image_module.open(io.BytesIO(png)) as image:
        require(image.format == "PNG" and image.size == (width,height) and image.mode in ("RGB","RGBA"),
                "unsupported native meter image format")
        rgba = image if image.mode == "RGBA" else image.convert("RGBA")
        full = meter_histogram(rgba)
        require(full == meta["tone_histogram"], "decoded native meter pixels do not match native full-frame scope")
        results = []
        for region in regions:
            rect = region["rect"]
            histogram = full if rect == [0,0,width,height] else meter_histogram(rgba.crop(tuple(rect)))
            results.append({**region, "tone_histogram": histogram, **meter_statistics(histogram)})
        return results


def verify_motion(report, targets, frames, speed, jerk, foot_threshold=None):
    require(report["frame_count"] == len(frames) and math.isfinite(report["fps"]) and report["fps"] > 0,
            "invalid native motion timing")
    timelines = report["timelines"]
    require([row["save_id"] for row in timelines] == targets, "unexpected native motion target ids")
    for row in timelines:
        require([sample["frame"] for sample in row["samples"]] == frames, "unexpected native motion sample frames")
        for sample in row["samples"]:
            for name in ("world_pos", "rot"):
                require(len(sample[name]) == 3 and all(math.isfinite(n) for n in sample[name]),
                        "invalid native motion sample")
        for name in ("arc_length", "max_speed", "max_acceleration", "max_jerk"):
            require(math.isfinite(row[name]) and row[name] >= 0, "invalid native motion metric")
        for name, threshold in (("speed_spikes", speed), ("jerk_spikes", jerk)):
            require(all(item["frame"] in frames and item["threshold"] == threshold and
                        math.isfinite(item["value"]) and item["value"] > threshold for item in row[name]),
                    "invalid native motion anomaly")
        if foot_threshold is None:
            require(not row["foot_slides"], "unexpected native foot-slide analysis")
        else:
            require(all(item["frame"] in frames[1:] and item["threshold"] == foot_threshold and
                        math.isfinite(item["value"]) and item["value"] > foot_threshold for item in row["foot_slides"]),
                    "invalid native foot pivot drift")


def review(opts):
    out = opts.output.absolute()
    require(out.parent.is_dir() and not os.path.lexists(out), "choose a fresh output directory under an existing parent")
    require(1 <= opts.port <= 65535, "invalid loopback port")
    require(0 < len(opts.camera) <= 256 and opts.camera.strip() == opts.camera, "invalid camera save id")
    frames = opts.frame
    require(2 <= len(frames) <= 16 and all(math.isfinite(f) and 0 <= f < 2**53 for f in frames)
            and all(a < b for a, b in zip(frames, frames[1:])), "choose 2 to 16 strictly increasing nonnegative frames")
    require(64 <= opts.width <= 1280 and 64 <= opts.height <= 720, "review resolution must be within 64x64 and 1280x720")
    require(1 <= opts.samples <= 16 and (opts.renderer == "realistic" or opts.samples == 1), "invalid review sample count")

    passes = getattr(opts, "render_pass", [])
    require(len(passes) == len(set(passes)) and all(name in REVIEW_PASSES for name in passes),
            "choose distinct supported render passes")
    require(not passes or opts.renderer != "quick", "render pass review requires standard or realistic rendering")
    remove_background = getattr(opts, "remove_background", False)
    require(type(remove_background) is bool, "invalid background removal request")
    require(not remove_background or not passes, "background removal cannot be combined with render pass review")
    require(not remove_background or opts.renderer != "quick", "background removal review requires standard or realistic rendering")

    regions = parse_meter_regions(getattr(opts, "meter_region", []), opts.width, opts.height)
    image_module = None
    if regions:
        try:
            from PIL import Image as image_module
        except ImportError as error:
            raise ValueError("meter regions require Pillow in the review Python environment") from error

    targets = opts.motion_target
    require(len(targets) <= 32 and len(set(targets)) == len(targets) and
            all(0 < len(sid) <= 256 and sid.strip() == sid for sid in targets),
            "choose up to 32 distinct nonempty motion target ids")
    require(targets or (opts.speed_spike_threshold is None and opts.jerk_spike_threshold is None),
            "motion thresholds require motion targets")
    speed = 200.0 if opts.speed_spike_threshold is None else opts.speed_spike_threshold
    jerk = 5000.0 if opts.jerk_spike_threshold is None else opts.jerk_spike_threshold
    require(all(math.isfinite(n) and n >= 0 for n in (speed, jerk)), "motion thresholds must be finite and nonnegative")

    feet = opts.foot_target
    require(len(feet) <= 32 and len(set(feet)) == len(feet) and
            all(0 < len(sid) <= 256 and sid.strip() == sid for sid in feet),
            "choose up to 32 distinct nonempty foot target ids")
    foot_settings = (opts.foot_reference_z, opts.foot_contact_tolerance, opts.foot_slide_threshold)
    require(bool(feet) == all(n is not None for n in foot_settings) and
            (feet or all(n is None for n in foot_settings)), "foot targets require all three explicit pivot drift settings")
    if feet:
        reference, tolerance, displacement = foot_settings
        require(all(math.isfinite(n) and abs(n) < 2**53 for n in foot_settings) and
                tolerance >= 0 and displacement >= 0, "invalid foot pivot drift settings")

    rid = 0
    headers = {"Content-Type": "application/json", "Accept": "application/json"}
    token = os.environ.get("MINEIMATOR_MCP_TOKEN")
    if token:
        headers["Authorization"] = "Bearer " + token

    def call(name, **args):
        nonlocal rid
        rid += 1
        request = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                              "params": {"name": name, "arguments": args}}, allow_nan=False).encode()
        conn = http.client.HTTPConnection("127.0.0.1", opts.port, timeout=180)
        try:
            conn.request("POST", "/mcp", request, headers)
            response = conn.getresponse()
            require(response.status == 200, f"native editor returned http {response.status}")
            data = response.read(MAX_REPLY + 1)
            require(len(data) <= MAX_REPLY, "native response too large")
        finally:
            conn.close()
        reply = json.loads(data)
        require(reply.get("id") == rid and reply.get("jsonrpc") == "2.0", "invalid native response id")
        require("error" not in reply, "native rpc request failed")
        result = reply["result"]
        content = result["content"]
        if result.get("isError"):
            raise ValueError(f"{name}: {content[0].get('text', 'native request failed')}")
        require(content and content[0]["type"] == "text", "missing native response metadata")
        return json.loads(content[0]["text"]), content[1:]

    def get(name, **args):
        meta, extra = call(name, **args)
        require(isinstance(meta, dict) and not extra, "unexpected native text response")
        return meta

    context_args = dict(camera_save_id=opts.camera, start_frame=frames[0], end_frame=frames[-1])

    def snapshot():
        app = get("get_app_state")
        require(app["assets_ready"] and not app["timeline_playing"] and not app["window_state"] and not app["placing"],
                "pause the native editor before reviewing a shot")
        context = get("get_shot_context", **context_args)
        require(context["camera_source"] == "explicit" and context["camera"]["save_id"] == opts.camera,
                "unexpected native camera")
        require(context["preview"]["dispatch_allowed"] and context["queue_preconditions"]["editor_idle"],
                "native editor is busy")
        camera = get("get_timelines", save_ids=[opts.camera], include_keyframes=False, include_children=False)
        return app, context, camera

    before = snapshot()
    require(frames[-1] <= before[0]["timeline_length"], "review frame is beyond the timeline")
    def motion_state(ids):
        rows = get("get_timelines", save_ids=ids, include_keyframes=False, include_children=False)
        require([row["save_id"] for row in rows["timelines"]] == ids, "unexpected motion target ids")
        return rows

    motion = None
    foot_drift = None
    if targets:
        target_before = motion_state(targets)
        native = get("sample_timeline_motion", save_ids=targets, frames=frames,
                     speed_spike_threshold=speed, jerk_spike_threshold=jerk)
        verify_motion(native, targets, frames, speed, jerk)
        require(snapshot() == before and motion_state(targets) == target_before, "native editor changed during motion review")
        motion = {"targets": targets, "speed_spike_threshold": speed, "jerk_spike_threshold": jerk,
                  "native": native}
    if feet:
        foot_before = motion_state(feet)
        native = get("sample_timeline_motion", save_ids=feet, frames=frames, check_foot_slide=True,
                     ground_z=reference, contact_tolerance=tolerance, foot_slide_threshold=displacement,
                     speed_spike_threshold=0, jerk_spike_threshold=0)
        verify_motion(native, feet, frames, 0, 0, displacement)
        require(snapshot() == before and motion_state(feet) == foot_before, "native editor changed during foot pivot review")
        foot_drift = {"targets": feet, "reference_pivot_z": reference, "contact_tolerance": tolerance,
                      "displacement_threshold": displacement,
                      "units": "world units; horizontal displacement per sampled interval",
                      "method": "both sampled world-z pivots within reference band; not physical contact or support-relative motion",
                      "native": native}
    images = []
    rows = []
    pass_rows = []
    for i, frame in enumerate(frames):
        render_args = dict(camera_save_id=opts.camera, frame=frame, width=opts.width, height=opts.height,
                           renderer=opts.renderer, samples=opts.samples, scopes=True, tone_histogram=True)
        if remove_background:
            render_args["remove_background"] = True
        meta, content = call("render_camera_frame", **render_args)
        require(len(content) == 1 and content[0]["type"] == "image" and content[0]["mimeType"] == "image/png",
                "missing native preview image")
        png = base64.b64decode(content[0]["data"], validate=True)
        verify_frame(meta, png, opts.camera, frame, opts.width, opts.height)
        filename = f"frame-{i + 1:02}.png"
        row = {"file": filename, "sha256": hashlib.sha256(png).hexdigest(), "native": meta}
        if regions:
            row["meter_regions"] = meter_frame(png, meta, regions, image_module)
        rows.append(row)
        images.append((filename, png))
        if passes:
            require(snapshot() == before, "native editor changed before render pass review")
            diagnostics = []
            for name in passes:
                pass_meta, pass_content = call("render_camera_frame", camera_save_id=opts.camera, frame=frame,
                                               width=opts.width, height=opts.height, renderer=opts.renderer,
                                               samples=opts.samples, render_pass=name, scopes=True, tone_histogram=True)
                require(len(pass_content) == 1 and pass_content[0]["type"] == "image" and
                        pass_content[0]["mimeType"] == "image/png", "missing native render pass image")
                pass_png = base64.b64decode(pass_content[0]["data"], validate=True)
                verify_frame(pass_meta, pass_png, opts.camera, frame, opts.width, opts.height)
                require(pass_meta.get("render_pass") == name and pass_meta["samples"] == meta["samples"],
                        "unexpected native render pass or sample count")
                pass_filename = f"frame-{i + 1:02}-{name}.png"
                diagnostics.append({"pass": name, "file": pass_filename,
                                    "sha256": hashlib.sha256(pass_png).hexdigest(), "native": pass_meta})
                images.append((pass_filename, pass_png))
                require(snapshot() == before, "native editor changed during render pass review")
            pass_rows.append({"frame": frame, "passes": diagnostics})

    require(snapshot() == before, "native editor changed during shot review")
    report = {"version": 1, "project": before[0]["project_name"], "project_changed": before[0]["project_changed"],
              "camera_save_id": opts.camera, "requested_frames": frames,
              "render": {"width": opts.width, "height": opts.height, "renderer": opts.renderer, "samples": opts.samples},
              "shot_context": before[1], "frames": rows}
    if remove_background:
        report["render"]["remove_background"] = True
    if passes:
        report["render_passes"] = {
            "requested": passes, "frames": pass_rows,
            "method": "separate native renders at the same explicit camera id, frame and requested render settings",
            "encoding": "native display-encoded diagnostic pngs, not metric depth, linear lighting or simultaneous buffers"}
    if motion is not None:
        require(motion_state(targets) == target_before, "native motion targets changed during shot review")
        report["motion"] = motion
    if foot_drift is not None:
        require(motion_state(feet) == foot_before, "native foot targets changed during shot review")
        report["foot_pivot_drift"] = foot_drift
    if regions:
        report["spot_meter"] = {"regions": regions, "coordinates": "fixed frame pixels; top-left origin; half-open rectangles",
                                "units": "8-bit display code values, not linear light, lux or exposure stops",
                                "alpha": "zero alpha excluded; partial alpha counted once, not weighted",
                                "luma": "Rec.709 integer code bins; percentiles use nearest rank",
                                "verification": "decoded full frame histogram equals native tone_histogram"}
    manifest = (json.dumps(report, indent=2, allow_nan=False) + "\n").encode("utf-8")
    out.mkdir(mode=0o700)
    for name, png in images:
        with (out / name).open("xb") as f:
            f.write(png)
    with (out / "manifest.json").open("xb") as f:
        f.write(manifest)
    return out / "manifest.json"


def main():
    parser = argparse.ArgumentParser(description="collect native shot previews and scopes from a local editor")
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--camera", required=True, metavar="SAVE_ID")
    parser.add_argument("--frame", type=float, action="append", required=True, help="explicit sample frame; repeat in increasing order")
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=360)
    parser.add_argument("--renderer", choices=("quick", "standard", "realistic"), default="standard")
    parser.add_argument("--samples", type=int, default=1)
    parser.add_argument("--remove-background", action="store_true", help="request native transparent beauty previews")
    parser.add_argument("--render-pass", action="append", choices=REVIEW_PASSES, default=[],
                        help="include an explicit native display-encoded diagnostic pass; repeat for distinct passes")
    parser.add_argument("--motion-target", action="append", default=[], metavar="SAVE_ID",
                        help="include native world motion samples for this timeline; repeat for multiple targets")
    parser.add_argument("--speed-spike-threshold", type=float, help="world units per second; 0 disables detection")
    parser.add_argument("--jerk-spike-threshold", type=float, help="world units per second cubed; 0 disables detection")
    parser.add_argument("--foot-target", action="append", default=[], metavar="SAVE_ID",
                        help="explicit foot pivot id for world-space drift checks; repeat for multiple targets")
    parser.add_argument("--foot-reference-z", type=float, help="expected world-z pivot height, not a ground surface")
    parser.add_argument("--foot-contact-tolerance", type=float, help="inclusive height band in world units")
    parser.add_argument("--foot-slide-threshold", type=float, help="horizontal world-unit displacement per sampled interval; 0 flags any drift")
    parser.add_argument("--meter-region", nargs=5, action="append", default=[], metavar=("NAME","X0","Y0","X1","Y1"),
                        help="fixed display-space rectangle in frame pixels; repeat for up to 8 regions (requires Pillow)")
    parser.add_argument("--output", type=Path, required=True, help="fresh directory for previews and manifest")
    try:
        print(review(parser.parse_args()))
    except (KeyError, TypeError, ValueError, OSError, http.client.HTTPException) as error:
        print(f"review failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
