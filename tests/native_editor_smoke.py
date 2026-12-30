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


def check_number_save_profile(log_path):
    import re
    import statistics
    schedule = ("legacy", "adaptive", "adaptive", "legacy", "adaptive", "legacy", "legacy", "adaptive") * 3
    records = {"tiny": {}, "large": {}}
    oracles = {}
    prefix = "native project save number benchmark"
    with open(log_path, encoding="utf-8", errors="replace") as log:
        for line in log:
            if prefix not in line:
                continue
            if "-oracle" in line:
                match = re.search(r'(oracle).*?(tiny|large)-oracle.*?calls\s+(\d+)\s+fractions\s+(\d+)', line)
                assert match, line
                _, size, calls, fractions = match.groups()
                calls, fractions = int(calls), int(fractions)
                assert size not in oracles and calls > 0 and 0 <= fractions <= calls, line
                if size == "large":
                    assert fractions >= 5000, line
                oracles[size] = (calls, fractions)
                print(line.rstrip())
                continue
            if "-timed-" not in line:
                continue
            match = re.search(r'(legacy|adaptive).*?(tiny|large)-timed-(\d+).*?wall_ns\s+(\d+)\s+process_cpu_ns\s+(\d+)\s+calls\s+(\d+)\s+fractions\s+(\d+)', line)
            assert match, line
            mode, size, index, wall, cpu, calls, fractions = match.groups()
            index, wall, cpu, calls, fractions = map(int, (index, wall, cpu, calls, fractions))
            assert 0 <= index < len(schedule) and index not in records[size] and schedule[index] == mode, line
            assert wall > 0 and cpu >= 0 and calls > 0 and fractions == 0, line
            records[size][index] = (mode, wall, cpu, calls, fractions)
            print(line.rstrip())
    for size, values in records.items():
        assert set(values) == set(range(len(schedule))), (size, sorted(values))
        assert size in oracles and {v[3] for v in values.values()} == {oracles[size][0]}, (size, oracles, values)
        assert len({v[3:] for v in values.values()}) == 1, (size, values)
        for metric, column in (("wall", 1), ("cpu", 2)):
            legacy = statistics.median(v[column] for v in values.values() if v[0] == "legacy")
            adaptive = statistics.median(v[column] for v in values.values() if v[0] == "adaptive")
            blocks = []
            for start in range(0, len(schedule), 4):
                block = [values[i] for i in range(start, start + 4)]
                old = statistics.median(v[column] for v in block if v[0] == "legacy")
                new = statistics.median(v[column] for v in block if v[0] == "adaptive")
                if old > 0:
                    blocks.append(100 * (old - new) / old)
            print(f"number save {size} {metric} legacy_ms {legacy/1e6:.3f} adaptive_ms {adaptive/1e6:.3f} paired_block_pct {blocks}")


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
        if opts.extended_correctness:
            control = root / "save-number-control"
            control.write_text("adaptive setup", encoding="ascii")
            env["MINEIMATOR_PROJECT_SAVE_NUMBER_CONTROL"] = str(control)
        log = root / "editor.log"
        with log.open("wb") as output:
            proc = subprocess.Popen(
                [str(app), "--gfx", opts.gfx, "--mcp-port", str(port), "--verbose-logs"],
                cwd=app.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
            )
            try:
                wait_ready(proc, opener, url, port, opts.startup_timeout)
                if opts.extended_correctness:
                    print("native editor check: mcp_pose.py", flush=True)
                    subprocess.run([sys.executable, str(tests / "mcp_pose.py"), "--disposable-editor", str(port)], env=env, check=True, timeout=240)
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
                    ])
                for filename, extra in checks:
                    print(f"native editor check: {filename}", flush=True)
                    subprocess.run(
                        [sys.executable, str(tests / filename), "--disposable-editor", str(port), *extra],
                        env=env, check=True, timeout=240,
                    )
                if opts.extended_correctness:
                    output.flush()
                    check_number_save_profile(log)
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
