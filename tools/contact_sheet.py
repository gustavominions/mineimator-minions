import argparse
import io
import json
import os
from pathlib import Path
import sys

from compare_shots import background_request, decoded_frame, decoded_pass, pass_manifest_rows, read_bounded, specification
from review_shot import REVIEW_PASSES, require

THUMBNAIL = (320, 180)
PAD = 12
LINE = 18
BACKGROUND = (24, 24, 24)
PAPER = (40, 40, 40)
TEXT = (244, 244, 244)
NATIVE_FIELDS = {"camera_save_id", "frame", "width", "height", "bytes", "samples", "tone_histogram", "scopes"}


def checked_path(path):
    require(".." not in path.parts, "parent traversal is not allowed")
    path = path.absolute()
    for part in (path, *path.parents):
        require(not part.is_symlink() and not getattr(part, "is_junction", lambda: False)(),
                "symlink or junction is not allowed")
    return path


def wrapped(text, draw, font, width):
    lines = []
    line = ""
    for char in text:
        if line and draw.textlength(line + char, font=font) > width:
            lines.append(line)
            line = ""
        line += char
    if line:
        lines.append(line)
    return lines


def make_sheet(report, read_png, columns, render_pass=None):
    from PIL import Image, ImageDraw, ImageFont, PngImagePlugin

    spec = specification(report)
    camera, frames, width, height, renderer, samples, _ = spec
    require(camera.isascii() and all(32 <= ord(c) <= 126 for c in camera),
            "camera id must be printable ascii for exact labels")
    require(type(columns) is int and 1 <= columns <= 4, "choose 1 to 4 columns")
    if render_pass is not None:
        require(render_pass in REVIEW_PASSES and renderer != "quick", "unsupported contact sheet render pass")
        pass_rows = pass_manifest_rows(report, frames, (render_pass,))
    columns = min(columns, len(frames))
    rows = (len(frames) + columns - 1) // columns
    tw, th = THUMBNAIL
    sheet_width = PAD + columns * (tw + PAD)
    font = ImageFont.load_default()
    measure = ImageDraw.Draw(Image.new("RGB", (1, 1)))
    title = wrapped("camera " + camera, measure, font, sheet_width - 2 * PAD)
    settings = f"{renderer} | {width} x {height} | requested samples {samples}"
    remove_background = background_request(report)
    pass_label = [] if render_pass is None else [f"render pass {render_pass} | display encoded"]
    if remove_background:
        pass_label.append("background removal requested")
    header = PAD + (len(title) + 2 + len(pass_label)) * LINE
    cell_height = th + LINE + PAD
    sheet = Image.new("RGB", (sheet_width, header + rows * cell_height + PAD), PAPER)
    draw = ImageDraw.Draw(sheet)
    for index, line in enumerate(title + [settings] + pass_label):
        draw.text((PAD, PAD + index * LINE), line, font=font, fill=TEXT)
    native_samples = None
    tiles = []
    for index, frame in enumerate(frames):
        meta = report["frames"][index]["native"]
        require(isinstance(meta, dict) and set(meta) == NATIVE_FIELDS,
                "unexpected native frame settings")
        rgba, _, _, actual = decoded_frame(report, index, spec, read_png, Image)
        if native_samples is None:
            native_samples = actual
        require(actual == native_samples and (renderer == "realistic" or actual == 1),
                "mixed native effective sample counts")
        if render_pass is not None:
            record = next(entry for entry in pass_rows[index]["passes"] if entry["pass"] == render_pass)
            require(isinstance(record["native"], dict) and set(record["native"]) == NATIVE_FIELDS | {"render_pass"},
                    "unexpected native render pass settings")
            rgba = decoded_pass(pass_rows[index], index, spec, render_pass, actual, read_png, Image)
        rgba.thumbnail(THUMBNAIL, Image.Resampling.LANCZOS)
        x = PAD + (index % columns) * (tw + PAD)
        y = header + (index // columns) * cell_height
        dx = (tw - rgba.width) // 2
        dy = (th - rgba.height) // 2
        preview = Image.new("RGBA", THUMBNAIL, (*BACKGROUND, 255))
        preview.alpha_composite(rgba, (dx, dy))
        sheet.paste(preview.convert("RGB"), (x, y))
        label = "frame " + json.dumps(frame, allow_nan=False)
        require(draw.textlength(label, font=font) <= tw, "frame label exceeds tile")
        draw.text((x, y + th + 3), label, font=font, fill=TEXT)
        tiles.append({"frame": frame, "label": label, "rect": [x, y, x+tw, y+th],
                      "image_rect": [x+dx, y+dy, x+dx+rgba.width, y+dy+rgba.height]})
    draw.text((PAD, PAD + (len(title) + 1 + len(pass_label)) * LINE), f"native samples {native_samples} | alpha on #181818",
              font=font, fill=TEXT)
    layout = {"version": 1, "camera_save_id": camera, "requested_frames": frames,
              "render": {"width": width, "height": height, "renderer": renderer, "samples": samples},
              "native_samples": native_samples, "columns": columns, "rows": rows,
              "thumbnail": list(THUMBNAIL), "tiles": tiles,
              "display": "aspect-fit downscaled previews, no crop, alpha composited on #181818; renderer declared by review"}
    if remove_background:
        layout["render"]["remove_background"] = True
    if render_pass is not None:
        layout["render_pass"] = render_pass
        layout["display"] += "; native display-encoded diagnostic pass, not metric depth or physical lighting"
    metadata = PngImagePlugin.PngInfo()
    metadata.add_text("review_contact_sheet", json.dumps(layout, allow_nan=False, separators=(",", ":")))
    output = io.BytesIO()
    sheet.save(output, format="PNG", pnginfo=metadata, compress_level=9)
    return output.getvalue()


def main():
    parser = argparse.ArgumentParser(description="make a labelled contact sheet from one local native shot review")
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--columns", type=int, default=4)
    parser.add_argument("--render-pass", choices=REVIEW_PASSES, help="show an explicit native display-encoded diagnostic pass")
    args = parser.parse_args()
    try:
        manifest = checked_path(args.manifest)
        output = checked_path(args.output)
        require(output.suffix.lower() == ".png" and output.parent.is_dir() and not os.path.lexists(output),
                "choose a fresh png in an existing directory")
        report = json.loads(read_bounded(manifest))
        png = make_sheet(report, lambda name: read_bounded(checked_path(manifest.parent / name)), args.columns, args.render_pass)
        checked_path(output)
        with output.open("xb") as stream:
            stream.write(png)
    except (ImportError, KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        print(f"contact sheet failed: {error}", file=sys.stderr)
        return 1
    print(output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
