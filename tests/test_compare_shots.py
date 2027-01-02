import copy
import hashlib
import io
import json
from pathlib import Path
import tempfile
import subprocess
import unittest
from unittest.mock import patch
import sys

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare_shots import compare_manifests, read_bounded
from review_shot import meter_histogram, meter_statistics


def fixture(pixels):
    image = Image.new("RGBA", (64, 64))
    for x, value in enumerate(pixels):
        image.putpixel((x, 0), value)
    output = io.BytesIO()
    image.save(output, format="PNG")
    png = output.getvalue()
    full = meter_histogram(image)
    region = {"name": "patch", "rect": [0, 0, 8, 1]}
    hist = meter_histogram(image.crop(tuple(region["rect"])))
    native = {"camera_save_id": "camera", "frame": 0, "width": 64, "height": 64, "bytes": len(png),
              "samples": 1, "tone_histogram": full,
              "scopes": {"waveform": [{"visible_pixels": full["visible_pixels"] if i == 0 else 0} for i in range(32)],
                         "vectorscope": {"visible_pixels": full["visible_pixels"], "hue_sectors": [0]*12}}}
    rows = [{"file": f"frame-{i+1:02}.png", "sha256": hashlib.sha256(png).hexdigest(),
             "native": {**native, "frame": i}, "meter_regions": [{**region, "tone_histogram": hist, **meter_statistics(hist)}]}
            for i in range(2)]
    return {"version": 1, "camera_save_id": "camera", "requested_frames": [0, 1],
            "render": {"width": 64, "height": 64, "renderer": "standard", "samples": 1},
            "spot_meter": {"regions": [region]}, "frames": copy.deepcopy(rows)}, png


class CompareShotsTest(unittest.TestCase):
    def setUp(self):
        self.left, self.left_png = fixture([(255, 4, 3, 255), (20, 20, 20, 128), (255, 0, 0, 0), (1, 2, 3, 0)])
        self.right, self.right_png = fixture([(1, 4, 3, 255), (255, 20, 20, 128), (255, 0, 0, 128), (8, 2, 3, 0)])

    def compare(self):
        return compare_manifests(self.left, self.right, lambda _: self.left_png, lambda _: self.right_png, Image)

    def test_explicit_pass_default_isolation_and_integrity(self):
        def add_pass(report):
            report["render_passes"] = {
                "requested": ["depth"], "method": "separate native renders at the same explicit camera id, frame and requested render settings",
                "encoding": "native display-encoded diagnostic pngs, not metric depth, linear lighting or simultaneous buffers",
                "frames": [{"frame": i, "passes": [{"pass": "depth", "file": f"frame-{i+1:02}-depth.png",
                            "sha256": row["sha256"], "native": {**row["native"], "render_pass": "depth"}}]}
                           for i, row in enumerate(report["frames"])]}
        add_pass(self.left)
        add_pass(self.right)
        def read_beauty(png):
            def read(name):
                self.assertNotIn("depth", name)
                return png
            return read
        baseline = compare_manifests(self.left, self.right, read_beauty(self.left_png), read_beauty(self.right_png), Image)
        actual = compare_manifests(self.left, self.right, lambda _: self.left_png, lambda _: self.right_png, Image, ("depth",))
        self.assertEqual({k:v for k,v in actual.items() if k!="render_passes"}, baseline)
        row = actual["render_passes"]["frames"][0]["passes"][0]
        self.assertEqual(row["full"]["changed_pixels"], 4)
        self.assertEqual(row["full"]["changed_bbox"], [0,0,4,1])
        self.assertEqual(row["full"]["alpha_changed_pixels"], 1)
        self.assertEqual(row["full"]["absolute_rgb_code_sum"], [496,0,0])
        self.assertEqual(row["meter_regions"][0]["rect"], [0,0,8,1])
        self.right["render_passes"]["frames"][0]["passes"][0]["file"]="../unsafe.png"
        with self.assertRaises(ValueError):
            compare_manifests(self.left, self.right, lambda _: self.left_png, lambda _: self.right_png, Image, ("depth",))

    def test_requested_background_compatibility(self):
        legacy=self.compare()
        self.left["render"]["remove_background"]=True
        def no_read(_):
            self.fail("background mismatch must fail before image reads")
        with self.assertRaises(ValueError):
            compare_manifests(self.left,self.right,no_read,no_read,Image)
        self.right["render"]["remove_background"]=True
        actual=self.compare()
        self.assertTrue(actual["render"].pop("remove_background"))
        self.assertEqual(actual,legacy)
        self.right["render"]["remove_background"]="true"
        with self.assertRaises(ValueError):
            compare_manifests(self.left,self.right,no_read,no_read,Image)
        self.right["render"]["remove_background"]=True
        self.right["render_passes"]={}
        with self.assertRaises(ValueError):
            compare_manifests(self.left,self.right,no_read,no_read,Image)

    def test_alpha_and_spatial_clipping(self):
        result = self.compare()["frames"][0]
        full, roi = result["full"], result["meter_regions"][0]
        for row in (full, roi):
            self.assertEqual(row["rgba_changed_pixels"], 4)
            self.assertEqual(row["visible_union_changed_pixels"], 3)
            self.assertEqual(row["alpha_changed_pixels"], 1)
            self.assertEqual(row["new_any_channel_255_pixels"], 2)
            self.assertEqual(row["new_any_channel_255_bbox"], [1, 0, 3, 1])
            self.assertEqual(row["newly_visible_any_channel_255_pixels"], 1)
            self.assertEqual(row["no_longer_any_channel_255_pixels"], 1)
            self.assertEqual(row["before"]["visible_pixels"], 2)
            self.assertEqual(row["after"]["visible_pixels"], 3)
            self.assertEqual(row["delta_mean_luma_rec709_code"], row["after"]["mean_luma_rec709_code"]-row["before"]["mean_luma_rec709_code"])
        self.assertEqual(roi["rect"], [0, 0, 8, 1])

    def test_identical_and_unmetered(self):
        self.right = copy.deepcopy(self.left)
        self.right_png = self.left_png
        for report in (self.left, self.right):
            del report["spot_meter"]
            for row in report["frames"]:
                del row["meter_regions"]
        result = self.compare()
        for frame in result["frames"]:
            self.assertEqual(frame["meter_regions"], [])
            self.assertEqual(frame["full"]["rgba_changed_pixels"], 0)
            self.assertEqual(frame["full"]["new_any_channel_255_pixels"], 0)

    def test_empty_visible_delta(self):
        self.left, self.left_png = fixture([])
        row = self.compare()["frames"][0]["meter_regions"][0]
        self.assertIsNone(row["delta_mean_luma_rec709_code"])
        self.assertEqual(row["delta_mean_rgb_code"], [None, None, None])

    def test_mismatch_before_read(self):
        for change in (lambda d: d.update(camera_save_id="other"),
                       lambda d: d.update(requested_frames=[0, 2]),
                       lambda d: d["render"].update(width=65),
                       lambda d: d["render"].update(renderer="quick"),
                       lambda d: d["spot_meter"]["regions"][0].update(rect=[1, 0, 8, 1]),
                       lambda d: d["spot_meter"]["regions"][0].update(name="different")):
            malformed = copy.deepcopy(self.right)
            change(malformed)
            def unread(_):
                self.fail("mismatched manifest triggered frame read")
            with self.assertRaises(ValueError):
                compare_manifests(self.left, malformed, unread, unread, Image)

    def test_frame_integrity(self):
        for change in (lambda d: d["frames"][0].update(file="../secret.png"),
                       lambda d: d["frames"][0].update(sha256="0"*64),
                       lambda d: d["frames"][0]["native"].update(frame=4),
                       lambda d: d["frames"][0]["native"].update(samples=2),
                       lambda d: d["frames"][0]["meter_regions"][0].update(mean_luma_rec709_code=999),
                       lambda d: d["frames"][0]["native"]["tone_histogram"].update(any_channel_255_pixels=999)):
            malformed = copy.deepcopy(self.right)
            change(malformed)
            with self.assertRaises(ValueError):
                compare_manifests(self.left, malformed, lambda _: self.left_png, lambda _: self.right_png, Image)

    def test_cli_file_failures(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            before, after = root/"before", root/"after"
            for folder, report, png in ((before, self.left, self.left_png), (after, self.right, self.right_png)):
                folder.mkdir()
                (folder/"manifest.json").write_text(json.dumps(report), encoding="utf-8")
                for row in report["frames"]:
                    (folder/row["file"]).write_bytes(png)
            cli = Path(__file__).resolve().parents[1]/"tools"/"compare_shots.py"
            baseline = {p:p.read_bytes() for p in before.iterdir()}
            def invoke(right, ok):
                result = subprocess.run([sys.executable, str(cli), str(before/"manifest.json"), str(right)],
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode==0, ok, result.stderr)
                if ok:
                    self.assertEqual(json.loads(result.stdout)["frames"][0]["full"]["new_any_channel_255_pixels"], 2)
                else:
                    self.assertFalse(result.stdout)
                self.assertEqual({p:p.read_bytes() for p in before.iterdir()}, baseline)
            invoke(after/"manifest.json", True)
            invoke(after/"missing.json", False)
            manifest = after/"manifest.json"
            malformed = copy.deepcopy(self.right)
            malformed["frames"][0]["file"] = "../before/frame-01.png"
            manifest.write_text(json.dumps(malformed), encoding="utf-8")
            invoke(manifest, False)
            manifest.write_text(json.dumps(self.right), encoding="utf-8")
            png = after/"frame-01.png"
            png.unlink()
            invoke(manifest, False)
            png.write_bytes(b"broken")
            invoke(manifest, False)
            png.unlink()
            try:
                png.symlink_to(before/"frame-01.png")
            except OSError:
                return
            invoke(manifest, False)

    def test_bounded_regular_files(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.png"
            path.write_bytes(b"1234")
            self.assertEqual(read_bounded(path), b"1234")
            with patch("compare_shots.MAX_REPLY", 3):
                with self.assertRaises(ValueError):
                    read_bounded(path)
            link = Path(directory) / "link"
            try:
                link.symlink_to(path)
            except OSError:
                return
            with self.assertRaises(ValueError):
                read_bounded(link)


if __name__ == "__main__":
    unittest.main()
