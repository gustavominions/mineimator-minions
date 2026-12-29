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


def health(opener, url, timeout=2):
    with opener.open(url + "/health", timeout=timeout) as response:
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


def wait_ready(proc, opener, url, port, timeout=240, health_timeout=2):
    start = time.monotonic()
    deadline = start + timeout
    last_state = None
    last_response = None
    last_error = None
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(f"editor exited with code {proc.returncode}")
        try:
            state = health(opener, url, min(health_timeout, deadline - time.monotonic()))
        except (OSError, ValueError) as exc:
            last_error = f"{type(exc).__name__}: {exc}"
            time.sleep(1)
            continue
        assert state["ok"] is True and state["app"] == "Mine-imator", state
        assert state["port"] == port and state["protocol"] == "2025-03-26", state
        last_response = round(time.monotonic() - start, 1)
        if state != last_state:
            print(f"native editor health at {last_response}s: {state}", flush=True)
            last_state = state
        if state["assets_ready"] is True and state["window_state"] == "":
            return
        time.sleep(1)
    raise TimeoutError(
        f"native editor did not reach assets_ready within {timeout} seconds; "
        f"last valid health at {last_response}s: {last_state}; last request error: {last_error}"
    )


def sample_macos_editor(proc, root):
    if sys.platform != "darwin" or proc.poll() is not None:
        return
    try:
        stats = subprocess.run(["/bin/ps", "-p", str(proc.pid), "-o", "pid,state,%cpu,time"],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=5, text=True)
        print(stats.stdout, flush=True)
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"native editor process stats unavailable: {exc}", flush=True)
    path = root / "editor-sample.txt"
    try:
        subprocess.run(
            ["/usr/bin/sample", str(proc.pid), "5", "1", "-file", str(path)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15, check=True,
        )
        print(path.read_text(errors="replace")[:24000], flush=True)
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"native editor sample unavailable: {exc}", flush=True)


def main():
    parser = argparse.ArgumentParser(description="render checks on a disposable native editor")
    parser.add_argument("--disposable-editor", required=True, type=Path)
    parser.add_argument("--gfx", required=True, choices=("d3d", "gl"))
    parser.add_argument("--startup-timeout", type=int, default=240)
    parser.add_argument("--health-timeout", type=int, default=2)
    opts = parser.parse_args()
    if opts.startup_timeout <= 0 or opts.health_timeout <= 0:
        parser.error("timeouts must be positive")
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
        if sys.platform == "darwin":
            env["MINEIMATOR_NATIVE_TRACE"] = "1"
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
                wait_ready(proc, opener, url, port, opts.startup_timeout, opts.health_timeout)
                print("native editor create project", flush=True)
                create_project(opener, url, root / "scene")
                for filename in ("mcp_scene.py", "mcp_save_preview.py"):
                    start = time.monotonic()
                    print(f"native editor {filename} begin", flush=True)
                    subprocess.run(
                        [sys.executable, str(tests / filename), "--disposable-editor", str(port)],
                        env=env, check=True, timeout=240,
                    )
                    print(f"native editor {filename} passed in {time.monotonic() - start:.3f}s", flush=True)
                assert proc.poll() is None, proc.returncode
            except Exception:
                sample_macos_editor(proc, root)
                raise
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
