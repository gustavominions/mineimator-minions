import argparse
import io
import json
import os
from pathlib import Path
import sys

from compare_shots import decoded_frame, read_bounded, specification
from review_shot import require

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


def make_sheet(report, read_png, columns):
    from PIL import Image, ImageDraw, ImageFont, PngImagePlugin

    spec = specification(report)
    camera, frames, width, height, renderer, samples, _ = spec
    require(camera.isascii() and all(32 <= ord(c) <= 126 for c in camera),
            "camera id must be printable ascii for exact labels")
    require(type(columns) is int and 1 <= columns <= 4, "choose 1 to 4 columns")
    columns = min(columns, len(frames))
    rows = (len(frames) + columns - 1) // columns
    tw, th = THUMBNAIL
    sheet_width = PAD + columns * (tw + PAD)
    font = ImageFont.load_default()
    measure = ImageDraw.Draw(Image.new("RGB", (1, 1)))
    title = wrapped("camera " + camera, measure, font, sheet_width - 2 * PAD)
    settings = f"{renderer} | {width} x {height} | requested samples {samples}"
    header = PAD + (len(title) + 2) * LINE
    cell_height = th + LINE + PAD
    sheet = Image.new("RGB", (sheet_width, header + rows * cell_height + PAD), PAPER)
    draw = ImageDraw.Draw(sheet)
    for index, line in enumerate(title + [settings]):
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
    draw.text((PAD, PAD + (len(title) + 1) * LINE), f"native samples {native_samples} | alpha on #181818",
              font=font, fill=TEXT)
    layout = {"version": 1, "camera_save_id": camera, "requested_frames": frames,
              "render": {"width": width, "height": height, "renderer": renderer, "samples": samples},
              "native_samples": native_samples, "columns": columns, "rows": rows,
              "thumbnail": list(THUMBNAIL), "tiles": tiles,
              "display": "aspect-fit downscaled previews, no crop, alpha composited on #181818; renderer declared by review"}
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
    args = parser.parse_args()
    try:
        manifest = checked_path(args.manifest)
        output = checked_path(args.output)
        require(output.suffix.lower() == ".png" and output.parent.is_dir() and not os.path.lexists(output),
                "choose a fresh png in an existing directory")
        report = json.loads(read_bounded(manifest))
        png = make_sheet(report, lambda name: read_bounded(checked_path(manifest.parent / name)), args.columns)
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
