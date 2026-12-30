import argparse
import os
from pathlib import Path
import socket
import subprocess
import sys
import urllib.request

from native_editor_smoke import wait_ready


def main():
    parser = argparse.ArgumentParser(description="durable queue checks on a disposable native editor")
    parser.add_argument("--disposable-editor", required=True, type=Path)
    parser.add_argument("--fixture-root", required=True, type=Path)
    parser.add_argument("--gfx", required=True, choices=("d3d", "gl"))
    args = parser.parse_args()
    app = args.disposable_editor.resolve(strict=True)
    root = args.fixture_root.resolve()
    assert app.is_file()
    root.mkdir(parents=True, exist_ok=False)
    base_env = os.environ.copy()
    for key in ("MINEIMATOR_MCP_TOKEN", "MINEIMATOR_WORLD_ATLAS_TEST",
                "MINEIMATOR_NATIVE_RENDER_QUEUE_UI_TEST"):
        base_env.pop(key, None)
    base_env["NO_PROXY"] = base_env["no_proxy"] = "127.0.0.1,localhost"
    base_env["ALSOFT_DRIVERS"] = "null"
    tests = Path(__file__).resolve().parent
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def phase_environment(fixture):
        profile = fixture / "profile"
        env = base_env.copy()
        env["HOMEDRIVE"], env["HOMEPATH"] = os.path.splitdrive(str(profile))
        for key, path in {
            "HOME": profile, "USERPROFILE": profile,
            "APPDATA": profile / "AppData" / "Roaming",
            "LOCALAPPDATA": profile / "AppData" / "Local",
            "XDG_CONFIG_HOME": profile / "config",
            "XDG_DATA_HOME": profile / "data",
            "XDG_CACHE_HOME": profile / "cache",
            "TEMP": profile / "temp", "TMP": profile / "temp",
        }.items():
            path.mkdir(parents=True, exist_ok=True)
            env[key] = str(path)
        env["MINEIMATOR_RENDER_QUEUE_MANIFEST"] = str(fixture / "render-queue.json")
        return env

    def run_phase(phase, fixture, env):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        url = f"http://127.0.0.1:{port}"
        log = root / f"editor-{phase}.log"
        with log.open("wb") as output:
            proc = subprocess.Popen(
                [str(app), "--gfx", args.gfx, "--mcp-port", str(port), "--verbose-logs"],
                cwd=app.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
            )
            try:
                wait_ready(proc, opener, url, port)
                if phase == "session":
                    command = [sys.executable, str(tests / "mcp_render_queue.py"),
                               "--disposable-editor", str(port)]
                else:
                    command = [sys.executable, str(tests / "mcp_render_queue_restart.py"),
                               "--disposable-editor", str(port), "--fixture-root", str(fixture), "--phase", phase]
                subprocess.run(command, env=env, check=True, timeout=240)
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
                print(log.read_text(encoding="utf-8", errors="replace")[-24000:], flush=True)

    session = root / "session"
    run_phase("session", session, phase_environment(session))

    restart = root / "restart"
    env = phase_environment(restart)
    run_phase("prepare", restart, env)
    run_phase("verify", restart, env)

    corrupt = root / "corrupt"
    env = phase_environment(corrupt)
    (corrupt / "render-queue.json").write_bytes(b"{invalid queue manifest")
    run_phase("corrupt", corrupt, env)

    ui = root / "ui"
    env = phase_environment(ui)
    env["MINEIMATOR_NATIVE_RENDER_QUEUE_UI_TEST"] = "1"
    log = root / "editor-ui.log"
    with log.open("wb") as output:
        try:
            subprocess.run(
                [str(app), "--gfx", args.gfx, "--no-mcp", "--verbose-logs"],
                cwd=app.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
                check=True, timeout=180,
            )
        finally:
            output.flush()
            print(log.read_text(encoding="utf-8", errors="replace")[-24000:], flush=True)
    report = log.read_text(encoding="utf-8", errors="replace")
    assert "native pending queue controls reordered jobs and preserved selected id" in report
    assert "native render queue UI controls, shared autonomous state and files passed" in report
    print(f"native {args.gfx} durable render queue restart and UI verified", flush=True)


if __name__ == "__main__":
    main()
