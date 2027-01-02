import copy
import json
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from inspect_detail import detail_region, inspect_detail
from test_compare_frames import three_frames


REGIONS = [("patch", "0", "0", "8", "2"), ("empty", "8", "8", "9", "9")]


def oracle(image):
    w, h = image.size
    pixels = list(image.getdata())
    data = {}

    for name, dx, dy in (("horizontal", 1, 0), ("vertical", 0, 1)):
        values = []
        for y in range(h-dy):
            for x in range(w-dx):
                a, b = pixels[y*w+x], pixels[(y+dy)*w+x+dx]
                if a[3] and b[3]:
                    code = lambda p: (2126*p[0] + 7152*p[1] + 722*p[2] + 5000)//10000
                    values.append(abs(code(a)-code(b)))
        data[name] = values

    data["combined"] = data["horizontal"] + data["vertical"]
    return {name: {"pairs": len(values), "sum_absolute_luma_code_delta": sum(values),
                   "sum_squared_luma_code_delta": sum(v*v for v in values),
                   "mean_absolute_luma_code_delta": sum(values)/len(values) if values else None,
                   "rms_luma_code_delta": math.sqrt(sum(v*v for v in values)/len(values)) if values else None}
            for name, values in data.items()}


class DetailTest(unittest.TestCase):
    def test_exact_direction_alpha_and_boundaries(self):
        image = Image.new("RGBA", (3, 2))
        image.putdata([(0,0,0,255), (100,100,100,128), (255,255,255,0),
                       (20,20,20,1), (30,30,30,255), (80,80,80,255)])
        result = detail_region(image)
        self.assertEqual(result, oracle(image))
        self.assertEqual((result["horizontal"]["pairs"], result["horizontal"]["sum_absolute_luma_code_delta"],
                          result["horizontal"]["sum_squared_luma_code_delta"]), (3,160,12600))
        self.assertEqual((result["vertical"]["pairs"], result["vertical"]["sum_absolute_luma_code_delta"],
                          result["vertical"]["sum_squared_luma_code_delta"]), (2,90,5300))
        self.assertEqual(result["combined"]["pairs"], 5)
        for size, counts in (((1,1), (0,0)), ((8,1), (7,0)), ((1,8), (0,7)), ((3,4), (8,9))):
            plain = Image.new("RGBA", size, (128,40,70,255))
            row = detail_region(plain)
            for name, count in zip(("horizontal","vertical"), counts):
                self.assertEqual(row[name]["pairs"], count)
                self.assertEqual(row[name]["rms_luma_code_delta"], 0 if count else None)
        transparent = Image.new("RGBA", (4,4), (255,255,255,0))
        self.assertEqual(detail_region(transparent), oracle(transparent))

    def test_random_pixel_oracle(self):
        rng = random.Random(17)
        for i in range(100):
            size = (rng.randrange(1,17), rng.randrange(1,17))
            image = Image.new("RGBA", size)
            image.putdata([tuple(rng.randrange(256) for _ in range(3))+(rng.choice((0,1,17,128,255)),)
                           for _ in range(size[0]*size[1])])
            self.assertEqual(detail_region(image), oracle(image))

    def test_manifest_repeat_and_validation(self):
        report, pngs = three_frames()
        before = copy.deepcopy(report)
        result = inspect_detail(report, pngs.__getitem__, REGIONS)
        self.assertEqual(report, before)
        self.assertEqual(result, inspect_detail(report, pngs.__getitem__, REGIONS))
        self.assertEqual([row["frame"] for row in result["frames"]], [0.0,.5,2])
        self.assertEqual(result["frames"][1]["regions"], result["frames"][2]["regions"])
        self.assertEqual(result["frames"][0]["regions"][1]["combined"]["pairs"], 0)
        self.assertIsNone(result["frames"][0]["regions"][1]["combined"]["mean_absolute_luma_code_delta"])
        for change in (
            lambda d:d["frames"][1]["native"].update(samples=2),
            lambda d:d["frames"][1]["native"].update(region=[0,0,1,1]),
            lambda d:d["frames"][2]["native"].update(camera_save_id="other"),
            lambda d:d["frames"][1].update(sha256="0"*64),
            lambda d:d["frames"][1].update(file="../frame-02.png"),
            lambda d:d.update(requested_frames=[0,0,2]),
        ):
            altered = copy.deepcopy(report)
            change(altered)
            with self.assertRaises(ValueError):
                inspect_detail(altered, pngs.__getitem__, REGIONS)
        for regions in ([], [("outside","0","0","65","1")], REGIONS+[REGIONS[0]]):
            with self.assertRaises(ValueError):
                inspect_detail(report, pngs.__getitem__, regions)

    def test_cli_read_only_and_failure(self):
        report, pngs = three_frames()
        script = Path(__file__).resolve().parents[1] / "tools" / "inspect_detail.py"
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps(report), encoding="utf-8")
            for name, data in pngs.items():
                (root/name).write_bytes(data)
            original = {path:path.read_bytes() for path in root.iterdir()}

            def run(path, ok):
                result = subprocess.run([sys.executable,str(script),str(path),"--region","patch","0","0","8","2"],
                                        capture_output=True,text=True,timeout=30)
                self.assertEqual(result.returncode==0,ok,(result.stdout,result.stderr))
                if not ok:
                    self.assertFalse(result.stdout)
                return result

            first = run(manifest, True)
            self.assertEqual(run(manifest, True).stdout, first.stdout)
            run(root/".."/root.name/"manifest.json", False)
            missing = root/"frame-02.png"
            missing.unlink()
            run(manifest, False)
            missing.write_bytes(pngs[missing.name][:-1])
            run(manifest, False)
            missing.write_bytes(pngs[missing.name])
            try:
                alias = root/"alias.json"
                alias.symlink_to(manifest)
            except (OSError, NotImplementedError):
                alias = None
            if alias is not None:
                run(alias, False)
                alias.unlink()
            self.assertEqual({p:p.read_bytes() for p in root.iterdir()}, original)


if __name__ == "__main__":
    unittest.main()
