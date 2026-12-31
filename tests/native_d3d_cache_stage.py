import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser(description="generate current-source D3D shader caches using the native editor")
parser.add_argument("--disposable-editor", required=True, type=Path)
parser.add_argument("--source-root", required=True, type=Path)
parser.add_argument("--manifest", required=True, type=Path)
parser.add_argument("--verify", action="store_true")
opts = parser.parse_args()
repo = opts.source_root.resolve(strict=True)
app = opts.disposable_editor.resolve(strict=True)
shaders = repo / "CppProject/Asset/Shaders"
cache = shaders / "Compiled"

def git(*args):
    return subprocess.check_output(["git", "-C", str(repo), *args])

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def source_manifest():
    paths = git("ls-files", "-z").decode().split("\0")
    extra = {
        "CppProject/AppHandler.cpp", "CppProject/Asset/Asset.hpp",
        "CppProject/Generated/Assets.cpp", "CppProject/Render/Vertex.hpp", "CppProject/CMakeLists.txt",
        "CppProject/World/Preview.cpp", "CppProject/World/World.cpp", "CppProject/Render/PrimitiveRenderer.cpp",
    }
    files = [p for p in paths if
        (p.startswith("CppProject/Asset/Shaders/") and not p.startswith("CppProject/Asset/Shaders/Compiled/")) or
        (p.startswith("CppProject/Asset/Shader") and p.endswith((".cpp", ".hpp"))) or p in extra]
    assert files, "shader inputs not found"
    return {p: digest(repo / p) for p in sorted(files)}

def source_integrity():
    changed = git("diff", "--name-only", "-z", "HEAD").decode().strip("\0").split("\0")
    untracked = git("ls-files", "--others", "--exclude-standard", "-z").decode().strip("\0").split("\0")
    assert all(not p or p.startswith("CppProject/Asset/Shaders/Compiled/") for p in changed + untracked), (changed, untracked)

def expected_stages():
    assets = (repo / "CppProject/Generated/Assets.cpp").read_text(encoding="utf-8")
    world_preview = (repo / "CppProject/World/Preview.cpp").read_text(encoding="utf-8")
    world_names = set(re.findall(r'new Shader\("([^"]+)"', world_preview))
    assert world_names == {"world_checker", "world_preview", "world_box", "world_box_resize", "world_player"}, world_names
    names = {"primitive", *world_names, *re.findall(r"AddShader\((\w+)\);", assets)}
    expected = set()
    for name in names:
        vs = (shaders / (name + ".vsh")).read_text(encoding="utf-8")
        fs = (shaders / (name + ".fsh")).read_text(encoding="utf-8")
        if "#pragma shady: skip_compilation" in vs or "#pragma shady: skip_compilation" in fs:
            continue
        expected.update((name+".vsh.d3d",name+".fsh.d3d"))
        if "#define CPP_POINT_MULTIVIEW" in vs:
            expected.add(name+".gsh.d3d")
    assert len(expected) > 100, len(expected)
    return expected

def cache_manifest():
    expected = expected_stages()
    files = {p.name: p for p in cache.glob("*.d3d")}
    assert expected <= files.keys(), ("missing current compiled stages", sorted(expected - files.keys()))
    result = {}
    for name, path in sorted(files.items()):
        data = path.read_bytes()
        assert len(data) >= 32 and data[:4] == b"DXBC" and int.from_bytes(data[24:28], "little") == len(data), name
        result[name] = hashlib.sha256(data).hexdigest()
    return result

def manifest():
    source_integrity()
    return {"revision": git("rev-parse","HEAD").decode().strip(), "editor": digest(app),
            "inputs": source_manifest(), "compiled": cache_manifest()}

if opts.verify:
    reference = json.loads(opts.manifest.read_text())
    current = {"revision": git("rev-parse","HEAD").decode().strip(), "editor": digest(app),
               "inputs": source_manifest(), "compiled": {f.name: digest(f) for f in cache.glob("*.d3d")}}
    changes = {key: [reference[key], current[key]] for key in ("revision", "editor") if reference[key] != current[key]}
    for key in ("inputs", "compiled"):
        old, now = reference[key], current[key]
        changes[key] = {"added": {n: now[n] for n in sorted(now.keys()-old.keys())},
                        "removed": {n: old[n] for n in sorted(old.keys()-now.keys())},
                        "changed": {n: [old[n],now[n]] for n in sorted(now.keys() & old.keys()) if old[n] != now[n]}}
    print("native d3d warm manifest diff " + json.dumps(changes,sort_keys=True),flush=True)
    assert current == reference, "warm runtime or source changed the verified cache"
    assert manifest() == reference, "warm shader validity or source provenance changed"
    print("native d3d current-source cache unchanged by warm runtime", flush=True)
else:
    assert os.name == "nt"
    source_integrity()
    before = source_manifest()
    editor_hash = digest(app)
    old = list(cache.glob("*.d3d"))
    with tempfile.TemporaryDirectory(prefix="minions-d3d-compile-") as tmp:
        root = Path(tmp)
        old_cache = root / "prior-cache"
        old_cache.mkdir()
        for path in old:
            shutil.move(str(path), old_cache / path.name)
        assert not list(cache.glob("*.d3d"))
        print(f"native d3d compile phase isolated {len(old)} prior shader blobs; editor {editor_hash}", flush=True)
        installed = root / "compiler-install"
        shutil.copytree(app.parent, installed)
        compiler_app = installed / app.name
        assert digest(compiler_app) == editor_hash
        log = installed / "logs/latest.log"
        if log.exists():
            log.rename(root / "prior.log")
        with socket.socket(socket.AF_INET,socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1",0))
            port = sock.getsockname()[1]
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        env = os.environ.copy()
        env.pop("MINEIMATOR_MCP_TOKEN", None)
        env["ALSOFT_DRIVERS"] = "null"
        profile = root / "profile"
        profile.mkdir()
        env["HOME"] = env["USERPROFILE"] = str(profile)
        env["HOMEDRIVE"], env["HOMEPATH"] = os.path.splitdrive(str(profile))
        for name, folder in (("APPDATA", profile/"AppData/Roaming"), ("LOCALAPPDATA", profile/"AppData/Local")):
            folder.mkdir(parents=True)
            env[name] = str(folder)
        capture = root / "compiler-output.log"
        with capture.open("wb") as output:
            proc = subprocess.Popen([str(compiler_app),"--gfx","d3d","--mcp-port",str(port),"--verbose-logs"],
                                    cwd=installed, env=env, stdout=output, stderr=subprocess.STDOUT)
            started = last_progress = time.monotonic()
            previous = 0
            try:
                while True:
                    if proc.poll() is not None:
                        raise RuntimeError(f"compiler editor exited with {proc.returncode}")
                    lines = log.read_text(errors="replace").splitlines() if log.exists() else []
                    stages = [line for line in lines if "[DEBUG] Compiling " in line]
                    if len(stages) > previous:
                        for line in stages[previous:]:
                            print(line, flush=True)
                        previous = len(stages)
                        last_progress = time.monotonic()
                    failed = [line for line in lines if "shader failed" in line or "No cache found for shader:" in line or "Could not open shader cache for" in line]
                    assert not failed, failed
                    if any("Resources loaded" in line for line in lines) and any("MCP server listening" in line for line in lines):
                        try:
                            with opener.open(f"http://127.0.0.1:{port}/health", timeout=2) as response:
                                health = json.load(response)
                        except (OSError, ValueError):
                            health = None
                        if health is not None:
                            assert health["ok"] is True and health["app"] == "Mine-imator"
                            assert health["port"] == port and health["protocol"] == "2025-03-26", health
                            if health["assets_ready"] is True and health["window_state"] == "":
                                assert any("Graphics API: D3D11" in line for line in lines), lines
                                assert any("Loaded assets successfully" in line for line in lines), lines
                                assert expected_stages() <= {f.name for f in cache.glob("*.d3d")}
                                print(next(line for line in lines if "Graphics device:" in line), flush=True)
                                print(f"native d3d shader compilation and complete scene readiness in {time.monotonic()-started:.3f}s ({previous} compiler stages)", flush=True)
                                break
                    if time.monotonic()-last_progress >= 120:
                        raise TimeoutError("native shader compiler made no stage progress for 120 seconds")
                    time.sleep(1)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=15)
                output.flush()
                for path in (log,capture):
                    if path.is_file():
                        with path.open("rb") as report:
                            report.seek(max(0,path.stat().st_size-24000))
                            print(report.read().decode("utf-8",errors="replace"),flush=True)
        current = manifest()
        assert current["inputs"] == before and current["editor"] == editor_hash
        opts.manifest.write_text(json.dumps(current,sort_keys=True,indent=2))
        print(json.dumps(current,sort_keys=True),flush=True)
        print(f"native d3d current-source shader cache generated and verified {len(current['compiled'])} blobs",flush=True)
