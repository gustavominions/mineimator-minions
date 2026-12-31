import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request


def main():
    parser = argparse.ArgumentParser(description="check per-renderer point-light visibility in camera previews")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    opts = parser.parse_args()
    assert 1 <= opts.disposable_editor <= 65535
    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    rid = 0

    def request(calls, batch=False):
        nonlocal rid
        payload = []
        for name, args in calls:
            rid += 1
            payload.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                            "params": {"name": name, "arguments": args}})

        def send(body):
            req = urllib.request.Request(url, json.dumps(body).encode(), headers={
                "Content-Type": "application/json", "Accept": "application/json"})
            with opener.open(req, timeout=180) as response:
                return json.load(response)

        replies = send(payload) if batch else [send(entry) for entry in payload]
        by_id = {r["id"]: r for r in replies}
        assert len(by_id) == len(payload) == len(replies)
        results = []
        for entry in payload:
            reply = by_id[entry["id"]]
            assert "error" not in reply, reply
            result = reply["result"]
            assert not result.get("isError", False), result
            results.append(result)
        return results

    def call(name, /, **args):
        return json.loads(request([(name, args)])[0]["content"][0]["text"])

    def digest(result):
        meta = json.loads(result["content"][0]["text"])
        assert meta["frame"] == 0
        image = base64.b64decode(result["content"][1]["data"], validate=True)
        assert image[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", image[16:24]) == (320, 180)
        return (hashlib.sha256(image).hexdigest(), meta.get("point_shadow_passes", 0),
                meta.get("point_multiview_passes", 0))

    assert call("get_app_state")["assets_ready"]
    renderers = ("quick", "standard", "realistic")
    with tempfile.TemporaryDirectory(prefix="minions-light-visible-") as tmp:
        root = Path(tmp)
        call("project_action", action="new", name="light-visible", folder=str(root))
        camera = call("create_object", type="camera", name="camera")["save_id"]
        cube = call("create_object", type="cube", name="cube", values={
            "POS_Z": 8, "SCA_X": 3, "SCA_Y": 3, "SCA_Z": 3, "RGB_MUL": "#E03020",
        })["save_id"]
        call("camera_look_at", save_id=camera, pos=[-100, 0, 50], target=[0, 0, 10])
        light = call("create_object", type="point_light", name="point", values={
            "POS_X": -50, "POS_Y": -20, "POS_Z": 80, "LIGHT_RANGE": 240,
            "LIGHT_STRENGTH": 3, "LIGHT_COLOR": "#FFFFFF",
        })["save_id"]
        call("set_environment", sky_time=45, twilight=False, sky_clouds_show=False,
             ground_show=False, fog_show=False, sunlight_strength=0,
             sunlight_color="#000000", ambient_color="#202020")
        call("set_render_settings", shadows=True, samples=2)
        call("set_playback", marker=0, playing=False)
        saved = call("project_action", action="save")
        original = Path(saved["path"]).read_text(encoding="utf-8")

        def test_mask(label, mask, *, shadowless=False, physically_hidden=False):
            document = json.loads(original)
            entry = next(tl for tl in document["timelines"] if tl["id"] == light)
            entry["mode_visible"] = mask
            if shadowless:
                entry["shadows"] = False
            if physically_hidden:
                entry["hide"] = True
            path = root / f"{label}.miproject"
            path.write_text(json.dumps(document), encoding="utf-8")
            assert call("project_action", action="open", path=str(path))["loaded"]
            assert call("project_action", action="save")["saved"]
            roundtrip = json.loads(path.read_text(encoding="utf-8"))
            entry = next(tl for tl in roundtrip["timelines"] if tl["id"] == light)
            assert [bool(x) for x in entry["mode_visible"]] == [bool(x) for x in mask], entry
            if shadowless:
                assert entry["shadows"] is False, entry
            if physically_hidden:
                assert entry["hide"] is True, entry
            before = call("get_app_state")
            timelines = [call("get_timeline", save_id=sid) for sid in (camera, cube, light)]
            calls = [("render_camera_frame", dict(camera_save_id=camera, renderer=renderer,
                      width=320, height=180, samples=2, frame=0, remove_background=True, profile=True))
                     for renderer in renderers]
            single = list(map(digest, request(calls)))
            assert call("get_app_state") == before
            assert [call("get_timeline", save_id=sid) for sid in (camera, cube, light)] == timelines
            batch = list(map(digest, request(calls, batch=True)))
            assert call("get_app_state") == before
            assert [call("get_timeline", save_id=sid) for sid in (camera, cube, light)] == timelines
            assert single == batch, (label, single, batch)
            return dict(zip(renderers, single))

        shown = test_mask("shown", [1, 1, 1])
        hidden = test_mask("hidden", [0, 0, 0])
        assert all(shown[r][0] != hidden[r][0] for r in renderers), (shown, hidden)
        assert shown["quick"][1:] == hidden["quick"][1:] == (0, 0)
        assert shown["standard"][1:] in ((6, 0), (1, 1))
        assert shown["realistic"][1:] in ((12, 0), (2, 2))
        assert hidden["standard"][1:] == hidden["realistic"][1:] == (0, 0)
        selective = {}
        for index, renderer in enumerate(renderers):
            mask = [int(i == index) for i in range(3)]
            actual = test_mask(renderer, mask)
            expected = {r: shown[r] if r == renderer else hidden[r] for r in renderers}
            assert actual == expected, (renderer, actual, expected)
            selective[renderer] = actual
        print(json.dumps({"shown": shown, "hidden": hidden, "selective": selective}, indent=2))
        assert call("project_action",action="open",path=str(root/"shown.miproject"))["loaded"]
        def render_current():
            calls=[("render_camera_frame",dict(camera_save_id=camera,renderer=r,width=320,height=180,
                    samples=2,frame=0,remove_background=True,profile=True)) for r in renderers]
            return dict(zip(renderers,map(digest,request(calls))))
        call("select_timelines",save_ids=[cube])
        call("project_action",action="save")
        before=call("get_app_state")
        applied=call("set_renderer_visibility",renderer="standard",targets=[{"save_id":light,"visible":False}])
        assert applied["changed"]==1
        mask=call("get_timeline",save_id=light)["renderer_visibility"]
        assert mask=={"quick":True,"standard":False,"realistic":True}
        assert call("get_app_state")["selected_save_ids"]==before["selected_save_ids"]
        assert render_current()==dict(shown,standard=hidden["standard"])
        call("history_action",action="undo")
        assert render_current()==shown
        call("history_action",action="redo")
        assert render_current()==dict(shown,standard=hidden["standard"])
        print("native renderer visibility light masks preserve exact images and shadow pass counts",flush=True)

        shadowless_on = test_mask("shadowless-shown", [1,1,1], shadowless=True)
        shadowless_off = test_mask("shadowless-off", [1,1,1], shadowless=True, physically_hidden=True)
        shadowless_hidden = test_mask("shadowless-hidden", [0,0,0], shadowless=True)
        print(json.dumps({"shadowless_on": shadowless_on, "shadowless_off": shadowless_off,
                          "shadowless_hidden": shadowless_hidden, "casting_hidden": hidden}, indent=2), flush=True)
        assert shadowless_off == hidden == shadowless_hidden, (shadowless_off, hidden, shadowless_hidden)
        assert all(shadowless_on[r][0] != shadowless_off[r][0] for r in renderers), (shadowless_on, shadowless_off)
        assert all(actual[1:] == (0,0) for actual in shadowless_on.values())
        for index, renderer in enumerate(renderers):
            mask = [int(i == index) for i in range(3)]
            actual = test_mask("shadowless-" + renderer, mask, shadowless=True)
            expected = {r: shadowless_on[r] if r == renderer else shadowless_off[r] for r in renderers}
            assert actual == expected, (renderer, actual, expected)
        assert call("project_action",action="open",path=str(root/"shadowless-shown.miproject"))["loaded"]
        call("select_timelines",save_ids=[cube])
        assert call("project_action",action="save")["saved"]
        before = call("get_app_state")
        assert call("set_renderer_visibility",renderer="standard",targets=[{"save_id":light,"visible":False}])["changed"] == 1
        expected = dict(shadowless_on,standard=shadowless_off["standard"])
        assert render_current() == expected
        assert call("get_app_state")["selected_save_ids"] == before["selected_save_ids"]
        call("history_action",action="undo")
        assert render_current() == shadowless_on
        call("history_action",action="redo")
        assert render_current() == expected
        saved = call("project_action",action="save")
        assert saved["saved"]
        savedlight = next(tl for tl in json.loads(Path(saved["path"]).read_bytes())["timelines"] if tl["id"] == light)
        assert savedlight["shadows"] is False and list(map(bool,savedlight["mode_visible"])) == [True,False,True]
        assert call("project_action",action="open",path=saved["path"])["loaded"]
        assert render_current() == expected
        print("native shadowless point light renderer masks match physically hidden pixels, undo, redo and reopen",flush=True)



if __name__ == "__main__":
    main()
