import copy
import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from contact_sheet import BACKGROUND, THUMBNAIL, make_sheet
from review_shot import meter_histogram
from test_compare_shots import fixture


def review_image(width, height):
    image = Image.new("RGBA", (width, height), (35, 70, 125, 255))
    buffer = io.BytesIO()
    image.save(buffer, format="PNG")
    png = buffer.getvalue()
    hist = meter_histogram(image)
    native = {"camera_save_id": "camera", "frame": 0, "width": width, "height": height,
              "bytes": len(png), "samples": 1, "tone_histogram": hist,
              "scopes": {"waveform": [{"visible_pixels": width * height if i == 0 else 0} for i in range(32)],
                         "vectorscope": {"visible_pixels": width * height, "hue_sectors": [0]*12}}}
    rows = [{"file": f"frame-{i+1:02}.png", "sha256": hashlib.sha256(png).hexdigest(),
             "native": {**native, "frame": i}} for i in range(2)]
    return {"version": 1, "camera_save_id": "camera", "requested_frames": [0, 1],
            "render": {"width": width, "height": height, "renderer": "standard", "samples": 1},
            "frames": rows}, png


def open_sheet(png):
    with Image.open(io.BytesIO(png)) as image:
        assert image.format == "PNG" and image.mode == "RGB"
        layout = json.loads(image.info["review_contact_sheet"])
        return image.copy(), layout


class ContactSheetTest(unittest.TestCase):
    def setUp(self):
        self.report, self.png = fixture([(250, 0, 0, 255), (20, 20, 20, 128), (255, 0, 0, 0)])

    def make(self, columns=2):
        return make_sheet(self.report, lambda _: self.png, columns)

    def test_explicit_pass_sheet_and_default_isolation(self):
        diagnostic, diagnostic_png = fixture([(0, 220, 0, 255), (0, 20, 0, 128)])
        legacy = self.make(2)
        self.report["render_passes"] = {
            "requested": ["normal"], "method": "separate native renders at the same explicit camera id, frame and requested render settings",
            "encoding": "native display-encoded diagnostic pngs, not metric depth, linear lighting or simultaneous buffers",
            "frames": [{"frame": i, "passes": [{"pass": "normal", "file": f"frame-{i+1:02}-normal.png",
                        "sha256": diagnostic["frames"][i]["sha256"],
                        "native": {**diagnostic["frames"][i]["native"], "render_pass": "normal"}}]} for i in range(2)]}
        def read(name):
            return diagnostic_png if name.endswith("-normal.png") else self.png
        before=copy.deepcopy(self.report)
        self.assertEqual(make_sheet(self.report, read, 2), legacy)
        png=make_sheet(self.report, read, 2, "normal")
        self.assertEqual(make_sheet(self.report, read, 2, "normal"), png)
        self.assertEqual(self.report,before)
        image,layout=open_sheet(png)
        self.assertEqual(layout["render_pass"],"normal")
        self.assertEqual(layout["requested_frames"],[0,1])
        for tile in layout["tiles"]:
            x,y,_,_=tile["image_rect"]
            self.assertEqual(image.getpixel((x,y)),(0,220,0))
        for change in (
            lambda d:d["render_passes"]["frames"][0]["passes"][0].update(sha256="0"*64),
            lambda d:d["render_passes"]["frames"][0]["passes"][0].update(file="../normal.png"),
            lambda d:d["render_passes"]["frames"][0]["passes"][0]["native"].update(render_pass="depth"),
            lambda d:d["render_passes"]["frames"][0]["passes"][0]["native"].update(samples=2),
            lambda d:d["render_passes"]["frames"][0]["passes"][0]["native"].update(region=[0,0,1,1]),
            lambda d:d.pop("render_passes"),
        ):
            bad=copy.deepcopy(before);change(bad)
            self.assertEqual(make_sheet(bad,read,2),legacy)
            with self.assertRaises((KeyError,ValueError)):
                make_sheet(bad,read,2,"normal")
        with self.assertRaises(ValueError):
            make_sheet(self.report,read,2,"depth")

    def test_requested_background_metadata(self):
        old,old_layout=open_sheet(self.make(2))
        self.report["render"]["remove_background"]=True
        image,layout=open_sheet(self.make(2))
        self.assertTrue(layout["render"]["remove_background"])
        for a,b in zip(old_layout["tiles"],layout["tiles"]):
            self.assertEqual(old.crop(tuple(a["image_rect"])).tobytes(),image.crop(tuple(b["image_rect"])).tobytes())
        self.report["render"]["remove_background"]="true"
        with self.assertRaises(ValueError):
            self.make(2)
        self.report["render"]["remove_background"]=True
        self.report["render_passes"]={}
        with self.assertRaises(ValueError):
            self.make(2)

    def test_exact_labels_and_alpha(self):
        camera = "native-camera-" + "M" * 120
        frames = [0.125, 9007199254740991]
        self.report["camera_save_id"] = camera
        self.report["requested_frames"] = frames
        for row, frame in zip(self.report["frames"], frames):
            row["native"]["camera_save_id"] = camera
            row["native"]["frame"] = frame
        before = copy.deepcopy(self.report)
        png = self.make(1)
        self.assertEqual(self.make(1), png)
        self.assertEqual(self.report, before)
        image, layout = open_sheet(png)
        self.assertEqual(layout["camera_save_id"], camera)
        self.assertEqual(layout["requested_frames"], frames)
        self.assertEqual((layout["rows"], layout["columns"]), (2, 1))
        for tile, frame in zip(layout["tiles"], frames):
            self.assertEqual(tile["label"], "frame " + json.dumps(frame))
            x0, y0, x1, y1 = tile["rect"]
            x, y, right, bottom = tile["image_rect"]
            self.assertEqual((x1-x0, y1-y0), THUMBNAIL)
            self.assertEqual((right-x, bottom-y), (64, 64))
            self.assertEqual((x-x0, y-y0), ((320-64)//2, (180-64)//2))
            self.assertEqual(image.getpixel((x, y)), (250, 0, 0))
            expected = Image.alpha_composite(Image.new("RGBA", (1, 1), (*BACKGROUND, 255)),
                                             Image.new("RGBA", (1, 1), (20, 20, 20, 128))).getpixel((0, 0))[:3]
            self.assertEqual(image.getpixel((x+1, y)), expected)
            self.assertEqual(image.getpixel((x+2, y)), BACKGROUND)
            self.assertEqual(image.getpixel((x0, y0)), BACKGROUND)

    def test_landscape_and_portrait_aspect_fit(self):
        for width, height, expected in ((1280, 160, (320, 40)), (160, 720, (40, 180))):
            report, png = review_image(width, height)
            image, layout = open_sheet(make_sheet(report, lambda _: png, 4))
            self.assertEqual((layout["rows"], layout["columns"]), (1, 2))
            for tile in layout["tiles"]:
                x0, y0, x1, y1 = tile["rect"]
                x, y, right, bottom = tile["image_rect"]
                self.assertEqual((right-x, bottom-y), expected)
                self.assertEqual((x-x0, y-y0), ((320-expected[0])//2, (180-expected[1])//2))
                self.assertEqual(image.getpixel((x, y)), (35, 70, 125))
                self.assertEqual(image.getpixel((right-1, bottom-1)), (35, 70, 125))
                self.assertEqual((x1-x0, y1-y0), THUMBNAIL)

    def test_refuses_wrong_native_settings_and_pixels(self):
        for change in (
            lambda d: d["frames"][1]["native"].update(samples=2),
            lambda d: d["frames"][1]["native"].update(render_pass="depth"),
            lambda d: d["frames"][1]["native"].update(region=[0,0,1,1]),
            lambda d: d["frames"][1]["native"].update(camera_save_id="other"),
            lambda d: d["frames"][1]["native"].update(width=65),
            lambda d: d["frames"][1].update(sha256="0"*64),
            lambda d: d["frames"][0].update(file="../frame-01.png"),
            lambda d: d.update(requested_frames=[0,0]),
            lambda d: d.update(camera_save_id="bad\nname"),
        ):
            report = copy.deepcopy(self.report)
            change(report)
            with self.subTest(change=change):
                with self.assertRaises(ValueError):
                    make_sheet(report, lambda _: self.png, 2)
        for columns in (0, 5, True):
            with self.assertRaises(ValueError):
                self.make(columns)
        bad = self.png[:-1] + bytes([self.png[-1] ^ 1])
        report = copy.deepcopy(self.report)
        report["frames"][0]["sha256"] = hashlib.sha256(bad).hexdigest()
        with self.assertRaises(ValueError):
            make_sheet(report, lambda _: bad, 2)

    def test_maximum_inventory_and_empty_cells(self):
        report = copy.deepcopy(self.report)
        report["requested_frames"] = list(range(16))
        report["frames"] = []
        for index in range(16):
            row = copy.deepcopy(self.report["frames"][0])
            row["file"] = f"frame-{index+1:02}.png"
            row["native"]["frame"] = index
            report["frames"].append(row)
        image, layout = open_sheet(make_sheet(report, lambda _: self.png, 3))
        self.assertEqual((layout["columns"], layout["rows"], len(layout["tiles"])), (3, 6, 16))
        self.assertLess(image.width * image.height, 2_000_000)
        report["requested_frames"].append(16)
        report["frames"].append(copy.deepcopy(report["frames"][-1]))
        with self.assertRaises(ValueError):
            make_sheet(report, lambda _: self.png, 3)

    def test_cli_no_overwrite_and_input_refusals(self):
        script = Path(__file__).resolve().parents[1] / "tools" / "contact_sheet.py"
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            review = root / "review"
            review.mkdir()
            manifest = review / "manifest.json"
            manifest.write_text(json.dumps(self.report), encoding="utf-8")
            for row in self.report["frames"]:
                (review / row["file"]).write_bytes(self.png)
            originals = {path: path.read_bytes() for path in review.iterdir()}

            def run(source, output, ok):
                result = subprocess.run([sys.executable, str(script), str(source), "--output", str(output)],
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode == 0, ok, (result.stdout, result.stderr))
                if not ok:
                    self.assertFalse(result.stdout)
                return result

            output = root / "sheet.png"
            run(manifest, output, True)
            expected = output.read_bytes()
            run(manifest, output, False)
            self.assertEqual(output.read_bytes(), expected)
            missing = review / "frame-02.png"
            missing.unlink()
            refused = root / "missing.png"
            run(manifest, refused, False)
            self.assertFalse(refused.exists())
            missing.write_bytes(self.png)
            corrupted = root / "corrupt.png"
            missing.write_bytes(self.png[:-1])
            run(manifest, corrupted, False)
            self.assertFalse(corrupted.exists())
            missing.write_bytes(self.png)
            mismatched = root / "mismatched.png"
            invalid = copy.deepcopy(self.report)
            invalid["frames"][1]["native"]["width"] = 65
            manifest.write_text(json.dumps(invalid), encoding="utf-8")
            run(manifest, mismatched, False)
            self.assertFalse(mismatched.exists())
            manifest.write_bytes(originals[manifest])
            traversed = root / "traversal.png"
            run(review / ".." / "review" / "manifest.json", traversed, False)
            self.assertFalse(traversed.exists())
            self.assertEqual({path: path.read_bytes() for path in review.iterdir()}, originals)

    def test_cli_rejects_symlinks(self):
        script = Path(__file__).resolve().parents[1] / "tools" / "contact_sheet.py"
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            review = root / "review"
            review.mkdir()
            manifest = review / "manifest.json"
            manifest.write_text(json.dumps(self.report), encoding="utf-8")
            png = review / "frame-01.png"
            png.write_bytes(self.png)
            target = review / "frame-02.png"
            try:
                target.symlink_to(png)
                alias = root / "review-link"
                alias.symlink_to(review, target_is_directory=True)
            except (OSError, NotImplementedError):
                self.skipTest("symlink unavailable on test host")
            output = root / "refused.png"
            for source in (manifest, alias / "manifest.json"):
                result = subprocess.run([sys.executable, str(script), str(source), "--output", str(output)],
                                        capture_output=True, text=True, timeout=30)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(output.exists())
            target.unlink()
            target.write_bytes(self.png)
            result = subprocess.run([sys.executable, str(script), str(manifest), "--output", str(alias/"outside.png")],
                                    capture_output=True, text=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse((review/"outside.png").exists())
            output_link = root / "output.png"
            output_link.symlink_to(png)
            result = subprocess.run([sys.executable, str(script), str(manifest), "--output", str(output_link)],
                                    capture_output=True, text=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(png.read_bytes(), self.png)


if __name__ == "__main__":
    unittest.main()
