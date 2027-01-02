import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare_frames import compare_frames
from test_compare_shots import fixture


def three_frames():
    first, a = fixture([(10,20,30,255), (100,100,100,0), (30,0,0,128), (1,2,3,0)])
    second, b = fixture([(20,18,30,255), (100,100,100,255), (30,0,0,0), (8,9,10,0)])
    report = copy.deepcopy(first)
    report["requested_frames"] = [0.0, 0.5, 2]
    report["frames"] = []
    for i, (frame, source) in enumerate(zip(report["requested_frames"], (first,second,second))):
        row=copy.deepcopy(source["frames"][0])
        row["file"]=f"frame-{i+1:02}.png"
        row["native"]["frame"]=frame
        report["frames"].append(row)
    return report, {f"frame-{i+1:02}.png":png for i,png in enumerate((a,b,b))}


REGIONS=[("patch","0","0","8","1"),("empty","0","1","8","2")]


class CompareFramesTest(unittest.TestCase):
    def setUp(self):
        self.report, self.pngs = three_frames()

    def compare(self, threshold=None):
        return compare_frames(self.report,self.pngs.__getitem__,REGIONS,threshold)

    def test_explicit_pass_temporal_and_default_isolation(self):
        legacy = self.compare(.3)
        self.report["render_passes"] = {
            "requested": ["depth"], "method": "separate native renders at the same explicit camera id, frame and requested render settings",
            "encoding": "native display-encoded diagnostic pngs, not metric depth, linear lighting or simultaneous buffers",
            "frames": [{"frame": frame, "passes": [{"pass": "depth", "file": f"frame-{i+1:02}-depth.png",
                        "sha256": row["sha256"], "native": {**row["native"], "render_pass": "depth"}}]}
                       for i,(frame,row) in enumerate(zip(self.report["requested_frames"],self.report["frames"]))]}
        for i in range(1,4):
            self.pngs[f"frame-{i:02}-depth.png"]=self.pngs[f"frame-{i:02}.png"]
        before=copy.deepcopy(self.report)
        self.assertEqual(self.compare(.3),legacy)
        result=compare_frames(self.report,self.pngs.__getitem__,REGIONS,.3,("depth",))
        self.assertEqual({k:v for k,v in result.items() if k!="render_passes"},legacy)
        self.assertEqual(self.report,before)
        first,second=result["render_passes"]["intervals"]
        self.assertEqual((first["from_frame"],first["to_frame"],first["frame_delta"]),(0.0,.5,.5))
        self.assertEqual((second["from_frame"],second["to_frame"],second["frame_delta"]),(.5,2,1.5))
        patch,empty=first["passes"][0]["regions"]
        self.assertEqual(patch["changed_pixels"],4)
        self.assertEqual(patch["changed_bbox"],[0,0,4,1])
        self.assertEqual(patch["absolute_rgb_code_sum"],[17,9,7])
        self.assertEqual(patch["alpha_changed_pixels"],2)
        self.assertEqual(patch["normalized_mean_absolute_rgb_code_delta"],[v/(8*255) for v in [17,9,7]])
        self.assertNotIn("above_changed_fraction_limit",patch)
        self.assertEqual(empty["changed_pixels"],0)
        self.assertEqual(second["passes"][0]["regions"][0]["changed_pixels"],0)
        for change in (
            lambda d:d["render_passes"]["frames"][0]["passes"][0].update(sha256="0"*64),
            lambda d:d["render_passes"]["frames"][0]["passes"][0].update(file="../depth.png"),
            lambda d:d["render_passes"]["frames"][0]["passes"][0]["native"].update(render_pass="normal"),
            lambda d:d["render_passes"]["frames"][0]["passes"][0]["native"].update(samples=2),
            lambda d:d["render_passes"]["frames"][0]["passes"][0]["native"].update(region=[0,0,1,1]),
            lambda d:d.pop("render_passes"),
        ):
            bad=copy.deepcopy(before);change(bad)
            self.assertEqual(compare_frames(bad,self.pngs.__getitem__,REGIONS,.3),legacy)
            with self.assertRaises((KeyError,ValueError)):
                compare_frames(bad,self.pngs.__getitem__,REGIONS,.3,("depth",))
        with self.assertRaises(ValueError):
            compare_frames(self.report,self.pngs.__getitem__,REGIONS,.3,("normal",))
        with self.assertRaises(ValueError):
            compare_frames(self.report,self.pngs.__getitem__,REGIONS,.3,("depth","depth"))

    def test_requested_background_metadata(self):
        legacy=self.compare()
        self.report["render"]["remove_background"]=True
        actual=self.compare()
        self.assertTrue(actual["render"].pop("remove_background"))
        self.assertEqual(actual,legacy)
        self.report["render"]["remove_background"]="true"
        with self.assertRaises(ValueError):
            self.compare()

    def test_exact_temporal_rgb_alpha_and_labels(self):
        before=copy.deepcopy(self.report)
        result=self.compare(.3)
        self.assertEqual(self.report,before)
        self.assertEqual(result,self.compare(.3))
        self.assertEqual(result["requested_frames"],[0.0,.5,2])
        self.assertEqual([(i["from_label"],i["to_label"]) for i in result["intervals"]],
                         [("frame 0.0","frame 0.5"),("frame 0.5","frame 2")])
        first,second=result["intervals"]
        patch,empty=first["regions"]
        self.assertEqual((patch["rgba_changed_pixels"],patch["visible_union_changed_pixels"],patch["alpha_changed_pixels"]),(4,3,2))
        self.assertEqual(patch["co_visible_pixels"],1)
        self.assertEqual(patch["mean_absolute_rgb_code_delta_co_visible"],[10.0,2.0,0.0])
        self.assertEqual(patch["mean_absolute_alpha_code_delta"],383/8)
        self.assertEqual(patch["visible_union_changed_fraction"],3/8)
        self.assertTrue(patch["above_changed_fraction_limit"])
        self.assertEqual(empty["mean_absolute_rgb_code_delta_co_visible"],[None,None,None])
        self.assertEqual(empty["mean_absolute_alpha_code_delta"],0)
        self.assertFalse(empty["above_changed_fraction_limit"])
        self.assertFalse(second["regions"][0]["above_changed_fraction_limit"])
        self.assertEqual(second["regions"][0]["mean_absolute_rgb_code_delta_co_visible"],[0.0,0.0,0.0])
        self.assertFalse(self.compare(3/8)["intervals"][0]["regions"][0]["above_changed_fraction_limit"])

    def test_no_threshold_and_invalid_inputs(self):
        result=self.compare()
        self.assertNotIn("max_changed_fraction",result)
        self.assertNotIn("above_changed_fraction_limit",result["intervals"][0]["regions"][0])
        for threshold in (-1,1.1,float("nan"),True):
            with self.assertRaises(ValueError):
                self.compare(threshold)
        for regions in ([],[("x","0","0","65","1")],[("x","0","0","8","1"),("x","0","1","8","2")]):
            with self.assertRaises(ValueError):
                compare_frames(self.report,self.pngs.__getitem__,regions)

    def test_mixed_corrupt_and_invalid_manifest(self):
        for change in (
            lambda d:d["frames"][1]["native"].update(samples=2),
            lambda d:d["frames"][1]["native"].update(region=[0,0,1,1]),
            lambda d:d["frames"][2]["native"].update(camera_save_id="other"),
            lambda d:d["frames"][1]["native"].update(width=65),
            lambda d:d["frames"][1].update(sha256="0"*64),
            lambda d:d["frames"][1].update(file="../frame-02.png"),
            lambda d:d.update(requested_frames=[0,0,2]),
        ):
            report=copy.deepcopy(self.report)
            change(report)
            with self.assertRaises(ValueError):
                compare_frames(report,self.pngs.__getitem__,REGIONS)
        pngs=self.pngs.copy()
        pngs["frame-02.png"]=pngs["frame-02.png"][:-1]
        with self.assertRaises(ValueError):
            compare_frames(self.report,pngs.__getitem__,REGIONS)

    def test_maximum_inventory_and_region_bounds(self):
        report=copy.deepcopy(self.report)
        row=copy.deepcopy(report["frames"][0])
        report["requested_frames"]=list(range(16))
        report["frames"]=[]
        png=self.pngs["frame-01.png"]
        for i in range(16):
            item=copy.deepcopy(row)
            item["file"]=f"frame-{i+1:02}.png"
            item["native"]["frame"]=i
            report["frames"].append(item)
        regions=[(f"r{i}",str(i),"0",str(i+1),"1") for i in range(8)]
        result=compare_frames(report,lambda _:png,regions,0)
        self.assertEqual(len(result["intervals"]),15)
        self.assertTrue(all(len(i["regions"])==8 and all(not r["above_changed_fraction_limit"] for r in i["regions"])
                            for i in result["intervals"]))
        with self.assertRaises(ValueError):
            compare_frames(report,lambda _:png,regions+[("r8","8","0","9","1")])
        over_area=[("a","0","0","64","64"),("b","0","0","64","63"),("c","0","0","63","64"),
                   ("d","0","0","63","63"),("e","1","0","64","64")]
        with self.assertRaises(ValueError):
            compare_frames(report,lambda _:png,over_area)
        report["requested_frames"].append(16)
        report["frames"].append(copy.deepcopy(report["frames"][-1]))
        with self.assertRaises(ValueError):
            compare_frames(report,lambda _:png,regions)

    def test_cli_read_only_and_failure_no_stdout(self):
        script=Path(__file__).resolve().parents[1]/"tools"/"compare_frames.py"
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            review=root/"review"
            review.mkdir()
            manifest=review/"manifest.json"
            manifest.write_text(json.dumps(self.report),encoding="utf-8")
            for name,data in self.pngs.items():
                (review/name).write_bytes(data)
            original={path:path.read_bytes() for path in review.iterdir()}
            def run(path,ok,extra=()):
                result=subprocess.run([sys.executable,str(script),str(path),"--region","patch","0","0","8","1",
                                       "--max-changed-fraction","0.3",*extra],capture_output=True,text=True,timeout=30)
                self.assertEqual(result.returncode==0,ok,(result.stdout,result.stderr))
                if not ok:
                    self.assertFalse(result.stdout)
                return result
            actual=run(manifest,True)
            self.assertEqual(json.loads(actual.stdout)["intervals"][0]["regions"][0]["visible_union_changed_fraction"],3/8)
            self.assertEqual(run(manifest,True).stdout,actual.stdout)
            run(manifest,False,("--region","patch","0","1","8","2"))
            run(review/".."/"review"/"manifest.json",False)
            missing=review/"frame-03.png"
            missing.unlink()
            run(manifest,False)
            missing.write_bytes(self.pngs[missing.name][:-1])
            run(manifest,False)
            missing.write_bytes(self.pngs[missing.name])
            invalid=copy.deepcopy(self.report)
            invalid["frames"][1]["native"]["samples"]=2
            manifest.write_text(json.dumps(invalid),encoding="utf-8")
            run(manifest,False)
            manifest.write_bytes(original[manifest])
            try:
                alias=root/"manifest-link.json"
                alias.symlink_to(manifest)
            except (OSError,NotImplementedError):
                alias=None
            if alias is not None:
                run(alias,False)
            self.assertEqual({p:p.read_bytes() for p in review.iterdir()},original)
            pass_report=copy.deepcopy(self.report)
            pass_report["render_passes"]={
                "requested":["depth"],
                "method":"separate native renders at the same explicit camera id, frame and requested render settings",
                "encoding":"native display-encoded diagnostic pngs, not metric depth, linear lighting or simultaneous buffers",
                "frames":[{"frame":frame,"passes":[{"pass":"depth","file":f"frame-{i+1:02}-depth.png",
                          "sha256":row["sha256"],"native":{**row["native"],"render_pass":"depth"}}]}
                          for i,(frame,row) in enumerate(zip(pass_report["requested_frames"],pass_report["frames"]))]}
            manifest.write_text(json.dumps(pass_report),encoding="utf-8")
            for i in range(1,4):
                (review/f"frame-{i:02}-depth.png").write_bytes(self.pngs[f"frame-{i:02}.png"])
            pass_original={path:path.read_bytes() for path in review.iterdir()}
            enhanced=json.loads(run(manifest,True,("--render-pass","depth")).stdout)
            self.assertEqual({k:v for k,v in enhanced.items() if k!="render_passes"},json.loads(actual.stdout))
            self.assertEqual(enhanced["render_passes"]["intervals"][0]["passes"][0]["regions"][0]["changed_pixels"],4)
            self.assertEqual(run(manifest,True).stdout,actual.stdout)
            self.assertEqual({p:p.read_bytes() for p in review.iterdir()},pass_original)
            run(manifest,False,("--render-pass","depth","--render-pass","depth"))
            run(manifest,False,("--render-pass","combined"))
            depth=review/"frame-01-depth.png"
            depth.write_bytes(b"bad")
            run(manifest,False,("--render-pass","depth"))
            self.assertEqual(run(manifest,True).stdout,actual.stdout)
            depth.unlink()
            run(manifest,False,("--render-pass","depth"))
            self.assertEqual(run(manifest,True).stdout,actual.stdout)
            depth.write_bytes(pass_original[depth])
            self.assertEqual({p:p.read_bytes() for p in review.iterdir()},pass_original)


if __name__=="__main__":
    unittest.main()
