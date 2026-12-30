import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request


def health(opener, url):
    with opener.open(url + "/health", timeout=2) as response:
        return json.load(response)


def create_project(opener, url, folder):
    request = urllib.request.Request(
        url + "/mcp",
        data=json.dumps({
            "jsonrpc": "2.0", "id": 1, "method": "tools/call",
            "params": {"name": "project_action", "arguments": {
                "action": "new", "name": "native-render-smoke", "folder": str(folder)
            }},
        }).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"},
    )
    with opener.open(request, timeout=30) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), result
    state = json.loads(result["content"][0]["text"])
    assert state["project_name"] == "native-render-smoke", state
    assert Path(state["project_folder"]).resolve() == folder.resolve(), state


def wait_ready(proc, opener, url, port, timeout=240):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(f"editor exited with code {proc.returncode}")
        try:
            state = health(opener, url)
        except (OSError, ValueError):
            time.sleep(1)
            continue
        assert state["ok"] is True and state["app"] == "Mine-imator", state
        assert state["port"] == port and state["protocol"] == "2025-03-26", state
        if state["assets_ready"] is True and state["window_state"] == "":
            return
        time.sleep(1)
    raise TimeoutError(f"native editor did not reach assets_ready within {timeout} seconds")


def main():
    parser = argparse.ArgumentParser(description="render checks on a disposable native editor")
    parser.add_argument("--disposable-editor", required=True, type=Path)
    parser.add_argument("--gfx", required=True, choices=("d3d", "gl"))
    parser.add_argument("--startup-timeout", type=int, default=240)
    parser.add_argument("--extended-correctness", action="store_true")
    opts = parser.parse_args()
    if opts.startup_timeout <= 0:
        parser.error("--startup-timeout must be positive")
    app = opts.disposable_editor.resolve(strict=True)
    assert app.is_file()
    tests = Path(__file__).resolve().parent

    with tempfile.TemporaryDirectory(prefix="minions-native-graphics-") as tmp:
        root = Path(tmp)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        url = f"http://127.0.0.1:{port}"
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        env = os.environ.copy()
        env.pop("MINEIMATOR_MCP_TOKEN", None)
        env["NO_PROXY"] = env["no_proxy"] = "127.0.0.1,localhost"
        env["ALSOFT_DRIVERS"] = "null"
        user_dirs = {var: root / var.lower() for var in (
            "HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA",
            "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME",
        )}
        if os.name == "nt":
            profile = user_dirs["USERPROFILE"]
            user_dirs["HOME"] = profile
            user_dirs["APPDATA"] = profile / "AppData" / "Roaming"
            user_dirs["LOCALAPPDATA"] = profile / "AppData" / "Local"
            env["HOMEDRIVE"], env["HOMEPATH"] = os.path.splitdrive(str(profile))
        for var, folder in user_dirs.items():
            folder.mkdir(parents=True, exist_ok=True)
            env[var] = str(folder)
        log = root / "editor.log"
        with log.open("wb") as output:
            proc = subprocess.Popen(
                [str(app), "--gfx", opts.gfx, "--mcp-port", str(port), "--verbose-logs"],
                cwd=app.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
            )
            try:
                wait_ready(proc, opener, url, port, opts.startup_timeout)
                if opts.extended_correctness:
                    for filename, markers in (
                        ("mcp_animation_layers.py", (
                            "native reusable animation layer clip file, source tempo, weighted repeats, exact baked render and history passed",
                            "native animation layer order and active set exact history and render passed")),
                        ("mcp_keyframe_curve.py", (
                            "native keyframe retiming, collision checks, exact curves, render and history passed",
                            "native keyframe curve controls, interpolation, history and persistence verified")),
                        ("mcp_channel_curves.py", (
                            "independent channel curves, native interpolation/history, version 38/39/40 persistence and malformed input verified",)),
                        ("mcp_pose.py", (
                            "native grouped pose existing keys, exact serial parity, selection, history and no-op passed",
                            "pose transfer, catalog history, combined persistence and save/reopen passed",
                            "native pose file canonical export/import, one undo, cross-project compatible rig and placement isolation passed")),
                        ("mcp_pose_mirror.py", (
                            "native human rotation mirror: rest geometry validation, involution, reflected native child basis transforms, catalog undo/redo and save/reopen passed",)),
                        ("mcp_animation_clip.py", (
                            "native file clip initial import and remapping verified before history",
                            "native file import undo and redo preserve destination, unrelated selection and exact clip curves",
                            "native animation clip save, load, remap, undo/redo and persistence passed")),
                        ("mcp_animation_repeat.py", (
                            "native finite animation cycles, exact renders, history and formats 38-43 passed",)),
                    ):
                        print(f"native editor check: {filename}", flush=True)
                        result=subprocess.run([sys.executable,str(tests / filename),"--disposable-editor",str(port)],
                            env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=300)
                        print(result.stdout,flush=True)
                        result.check_returncode()
                        assert all(marker in result.stdout for marker in markers),filename
                if opts.extended_correctness:
                    for filename, markers in (
                        ("mcp_smooth_keyframes.py", (
                            "native smooth keyframe authored values and independent curves verified",
                            "native smooth baseline observed",
                            "AssertionError: native smooth invalid transition not rejected without mutation")),
                        ("mcp_retarget_pose.py", (
                            "native retarget source pose and locked target authored before edit verified",
                            "native retarget baseline observed",
                            "AssertionError: native retarget locked rig not rejected without mutation")),
                    ):
                        print(f"native authoring baseline check: {filename}", flush=True)
                        result = subprocess.run(
                            [sys.executable, str(tests / filename), "--disposable-editor", str(port)],
                            env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            encoding="utf-8", errors="replace", timeout=300,
                        )
                        print(result.stdout, flush=True)
                        assert result.returncode == 1, (filename, result.returncode)
                        assert all(marker in result.stdout for marker in markers), filename
                    print("native authoring baseline failures reproduced", flush=True)
                create_project(opener, url, root / "scene")
                checks = [("mcp_scene.py", ()), ("mcp_save_preview.py", ())]
                if opts.extended_correctness:
                    checks.extend([
                        ("mcp_resource_persistence.py", ()),
                        ("mcp_pack_persistence.py", ("--packs-directory", str(app.parent / "Packs" if os.name == "nt" else Path(env["HOME"]) / "Mine-imator" / "Packs"))),
                        ("mcp_playback_tempo.py", ()),
                        ("mcp_keyframe_delete_redo.py", ()),
                        ("mcp_delete_keyframes_bulk.py", ()),
                        ("mcp_world_export.py", ()),
                        ("mcp_mode_visible.py", ()),
                        ("mcp_light_mode_visible.py", ()),
                        ("mcp_transport_backpressure.py", ()),
                        ("mcp_shader_graph.py", ()),
                        ("mcp_shader_graph_spatial.py", ()),
                        ("mcp_shader_graph_gradient.py", ()),
                        ("mcp_shader_graph_channels.py", ()),
                        ("mcp_shader_graph_reuse.py", ()),
                    ])
                for filename, extra in checks:
                    print(f"native editor check: {filename}", flush=True)
                    subprocess.run(
                        [sys.executable, str(tests / filename), "--disposable-editor", str(port), *extra],
                        env=env, check=True, timeout=240,
                    )
                assert proc.poll() is None, proc.returncode
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=15)
                output.flush()
                for path in (log, app.parent / "logs" / "latest.log"):
                    if path.is_file():
                        print(path, flush=True)
                        with path.open("rb") as report:
                            report.seek(max(0, path.stat().st_size - 24000))
                            print(report.read().decode("utf-8", errors="replace"), flush=True)
        print(f"native {opts.gfx} editor scene and previews verified")


if __name__ == "__main__":
    main()
