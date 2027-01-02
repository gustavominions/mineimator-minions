import copy
import hashlib
import io
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from alpha_coverage import coverage,review_coverage
from review_shot import meter_histogram


def fixture():
    images=[Image.new("RGBA",(64,64)),Image.new("RGBA",(64,64))]
    for x,y,a in ((0,0,255),(63,63,128),(63,0,1),(0,63,64),(10,10,255),(20,20,127)):
        images[0].putpixel((x,y),(21,42,63,a))
    rows=[]
    pngs={}
    for i,image in enumerate(images):
        stream=io.BytesIO()
        image.save(stream,format="PNG")
        png=stream.getvalue()
        name=f"frame-{i+1:02}.png"
        pngs[name]=png
        hist=meter_histogram(image)
        visible=hist["visible_pixels"]
        native={"camera_save_id":"camera","frame":i,"width":64,"height":64,"bytes":len(png),"samples":1,
                "tone_histogram":hist,"scopes":{"waveform":[{"visible_pixels":visible if j==0 else 0} for j in range(32)],
                "vectorscope":{"visible_pixels":visible,"hue_sectors":[0]*12}}}
        rows.append({"file":name,"sha256":hashlib.sha256(png).hexdigest(),"native":native})
    return {"version":1,"camera_save_id":"camera","requested_frames":[0,1],
            "render":{"width":64,"height":64,"renderer":"standard","samples":1,"remove_background":True},
            "frames":rows},pngs


class AlphaCoverageTest(unittest.TestCase):
    def setUp(self):
        self.report,self.pngs=fixture()

    def test_threshold_frame_edges_and_safe_area(self):
        original=copy.deepcopy(self.report)
        result=review_coverage(self.report,self.pngs.__getitem__,[255,1,128],[8,8,32,32])
        self.assertEqual(self.report,original)
        self.assertEqual(result["thresholds"],[255,1,128])
        self.assertEqual(result["safe_area"],[8,8,32,32])
        a,b,c=result["frames"][0]["coverage"]
        self.assertEqual((a["covered_pixels"],b["covered_pixels"],c["covered_pixels"]),(2,6,3))
        self.assertEqual((a["bbox"],b["bbox"],c["bbox"]),([0,0,11,11],[0,0,64,64],[0,0,64,64]))
        self.assertEqual(a["edge_pixels"],{"top":1,"bottom":0,"left":1,"right":0,"unique":1})
        self.assertEqual(b["edge_pixels"],{"top":2,"bottom":2,"left":2,"right":2,"unique":4})
        self.assertEqual(c["edge_pixels"],{"top":1,"bottom":1,"left":1,"right":1,"unique":2})
        self.assertEqual(b["safe_area"],{"inside_pixels":2,"outside_pixels":4,"outside_fraction_of_covered":4/6})
        for row in result["frames"][1]["coverage"]:
            self.assertEqual(row["covered_pixels"],0)
            self.assertIsNone(row["bbox"])
            self.assertEqual(row["edge_pixels"]["unique"],0)
            self.assertIsNone(row["safe_area"]["outside_fraction_of_covered"])
        no_area=review_coverage(self.report,self.pngs.__getitem__,[1])
        self.assertNotIn("safe_area",no_area)
        self.assertNotIn("safe_area",no_area["frames"][0]["coverage"][0])

    def test_every_threshold_against_independent_scan(self):
        rng=random.Random(42)
        image=Image.new("RGBA",(37,23))
        pixels=[(0,0,0,rng.randrange(256)) for _ in range(37*23)]
        image.putdata(pixels)
        thresholds=list(range(1,256))
        rng.shuffle(thresholds)
        safe=[3,4,30,20]
        for row in coverage(image,thresholds,safe):
            matched=[(i%37,i//37) for i,p in enumerate(pixels) if p[3]>=row["threshold"]]
            self.assertEqual(row["covered_pixels"],len(matched))
            self.assertEqual(row["covered_fraction"],len(matched)/(37*23))
            self.assertEqual(row["bbox"],[min(x for x,y in matched),min(y for x,y in matched),max(x for x,y in matched)+1,max(y for x,y in matched)+1] if matched else None)
            self.assertEqual(row["edge_pixels"],{"top":sum(y==0 for x,y in matched),"bottom":sum(y==22 for x,y in matched),
                "left":sum(x==0 for x,y in matched),"right":sum(x==36 for x,y in matched),
                "unique":sum(x in (0,36) or y in (0,22) for x,y in matched)})
            outside=sum(not (3<=x<30 and 4<=y<20) for x,y in matched)
            self.assertEqual(row["safe_area"]["outside_pixels"],outside)

    def test_invalid_manifest_thresholds_and_pixels(self):
        def no_read(_):self.fail("invalid request must fail before reading images")
        for thresholds in ([],[0],[256],[True],[1,1],[1.5]):
            with self.assertRaises(ValueError):
                review_coverage(self.report,no_read,thresholds)
        for safe in ([1,0,1,10],[-1,0,4,4],[0,0,65,64],[0,0,False,4]):
            with self.assertRaises(ValueError):
                review_coverage(self.report,no_read,[1],safe)
        for change in (
            lambda d:d["render"].pop("remove_background"),
            lambda d:d["render"].update(remove_background="true"),
            lambda d:d.update(render_passes={}),
            lambda d:d["render"].update(renderer="quick"),
        ):
            bad=copy.deepcopy(self.report);change(bad)
            with self.assertRaises(ValueError):
                review_coverage(bad,no_read,[1])
        for change in (
            lambda d:d["frames"][0].update(file="../frame-01.png"),
            lambda d:d["frames"][0].update(sha256="0"*64),
            lambda d:d["frames"][0]["native"].update(camera_save_id="other"),
            lambda d:d["frames"][1]["native"].update(samples=2),
            lambda d:d["frames"][0]["native"].update(region=[0,0,1,1]),
        ):
            bad=copy.deepcopy(self.report);change(bad)
            with self.assertRaises(ValueError):
                review_coverage(bad,self.pngs.__getitem__,[1])

    def test_cli_read_only_and_refusals(self):
        script=Path(__file__).resolve().parents[1]/"tools"/"alpha_coverage.py"
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            manifest=root/"manifest.json"
            manifest.write_text(json.dumps(self.report),encoding="utf-8")
            for name,png in self.pngs.items():
                (root/name).write_bytes(png)
            original={p:p.read_bytes() for p in root.iterdir()}
            def run(path,ok,extra=()):
                result=subprocess.run([sys.executable,str(script),str(path),"--threshold","1",*extra],capture_output=True,text=True,timeout=30)
                self.assertEqual(result.returncode==0,ok,result.stderr)
                if not ok:self.assertFalse(result.stdout)
                return result
            good=run(manifest,True,("--threshold","255","--safe-area","8","8","32","32"))
            self.assertEqual(json.loads(good.stdout),review_coverage(self.report,self.pngs.__getitem__,[1,255],[8,8,32,32]))
            run(manifest,False,("--threshold","1"))
            run(root/".."/root.name/"manifest.json",False)
            png=root/"frame-01.png"
            png.write_bytes(b"broken")
            run(manifest,False)
            png.unlink()
            run(manifest,False)
            try:
                png.symlink_to(root/"frame-02.png")
            except (OSError,NotImplementedError):
                pass
            else:
                run(manifest,False)
                png.unlink()
            png.write_bytes(original[png])
            self.assertEqual({p:p.read_bytes() for p in root.iterdir()},original)


if __name__=="__main__":
    unittest.main()
