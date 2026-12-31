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


def wait_ready(proc, opener, url, port, timeout=240, phase="startup"):
    started = time.monotonic()
    deadline = started + timeout
    attempts = 0
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(f"editor exited with code {proc.returncode}")
        attempts += 1
        try:
            state = health(opener, url)
        except (OSError, ValueError):
            time.sleep(1)
            continue
        assert state["ok"] is True and state["app"] == "Mine-imator", state
        assert state["port"] == port and state["protocol"] == "2025-03-26", state
        if state["assets_ready"] is True and state["window_state"] == "":
            print(f"native editor ready {phase} after {time.monotonic()-started:.3f}s ({attempts} health probes)", flush=True)
            return
        time.sleep(1)
    raise TimeoutError(f"native editor did not reach assets_ready in {phase} within {timeout} seconds")


def main():
    parser = argparse.ArgumentParser(description="render checks on a disposable native editor")
    parser.add_argument("--disposable-editor", required=True, type=Path)
    parser.add_argument("--gfx", required=True, choices=("d3d", "gl"))
    parser.add_argument("--startup-timeout", type=int, default=240)
    parser.add_argument("--extended-correctness", action="store_true")
    parser.add_argument("--sdk", action="store_true")
    parser.add_argument("--limited-render-probe", action="store_true")
    parser.add_argument("--production-check", choices=("autonomous_short", "volumetric_audit", "production_matrix", "signal_chamber", "cinematic_look", "two_shot_movement"))
    parser.add_argument("--signal-chamber-output", type=Path)
    parser.add_argument("--cinematic-look-output", type=Path)
    parser.add_argument("--two-shot-output", type=Path)
    opts = parser.parse_args()
    if opts.limited_render_probe and (opts.sdk or opts.extended_correctness or opts.production_check):
        parser.error("limited render probe is independent from full native suites")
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
                started = time.monotonic()
                create_project(opener, url, root / "scene")
                print(f"native project creation returned in {time.monotonic()-started:.3f}s", flush=True)
                if opts.sdk or opts.limited_render_probe:
                    wait_ready(proc, opener, url, port, opts.startup_timeout, phase="after project creation")
                    output.flush()
                    for path in (log, app.parent / "logs" / "latest.log"):
                        if path.is_file():
                            for line in path.read_text(errors="replace").splitlines():
                                if "GL_RENDERER:" in line or "GL_VENDOR:" in line:
                                    print(line, flush=True)
                checks = [("mcp_scene.py", ()), ("mcp_save_preview.py", ())]
                if opts.limited_render_probe:
                    checks = [("mcp_arm64_render_probe.py", ())]
                elif opts.production_check is not None:
                    extra = ()
                    if opts.production_check == "signal_chamber":
                        assert opts.signal_chamber_output is not None
                        extra = ("--output-directory", str(opts.signal_chamber_output.resolve()))
                    elif opts.production_check == "cinematic_look":
                        assert opts.cinematic_look_output is not None
                        extra = ("--output-directory", str(opts.cinematic_look_output.resolve()))
                    elif opts.production_check == "two_shot_movement":
                        assert opts.two_shot_output is not None
                        extra = ("--output-directory", str(opts.two_shot_output.resolve()))
                    checks = [(f"mcp_{opts.production_check}.py", extra)]
                elif opts.extended_correctness:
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
                    ])
                for filename, extra in checks:
                    print(f"native editor check: {filename}", flush=True)
                    subprocess.run(
                        [sys.executable, str(tests / filename), "--disposable-editor", str(port), *extra],
                        env=env, check=True, timeout=240,
                    )
                if opts.sdk:
                    print("native direct scene save and preview checks verified", flush=True)
                    wait_ready(proc, opener, url, port, opts.startup_timeout, phase="before sdk project")
                    started = time.monotonic()
                    create_project(opener, url, root / "sdk-scene")
                    print(f"native sdk project creation returned in {time.monotonic()-started:.3f}s", flush=True)
                    wait_ready(proc, opener, url, port, opts.startup_timeout, phase="after sdk project creation")
                    subprocess.run([sys.executable, str(tests / "mcp_sdk.py"),
                                    "--port", str(port), "--executable", str(app), "--disposable-editor"],
                                   env=env, check=True, timeout=120)
                    print("native editor SDK scene and live protocol verified", flush=True)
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
        if opts.limited_render_probe:
            print(f"native {opts.gfx} limited render probe verified; full native suite and sdk not covered")
        elif opts.production_check:
            print(f"native {opts.gfx} production check {opts.production_check} verified")
        else:
            print(f"native {opts.gfx} editor scene and previews verified")


if __name__ == "__main__":
    main()
