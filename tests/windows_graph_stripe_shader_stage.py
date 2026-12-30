import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time

parser = argparse.ArgumentParser()
parser.add_argument("--app", required=True, type=Path)
parser.add_argument("--repo", required=True, type=Path)
parser.add_argument("--mode", required=True, choices=("baseline", "regenerate", "release"))
parser.add_argument("--output", required=True, type=Path)
parser.add_argument("--reference", type=Path)
opts = parser.parse_args()
assert (opts.mode == "baseline") == (opts.reference is None)
repo = opts.repo.resolve(strict=True)
app = opts.app.resolve(strict=True)
out = opts.output.resolve()
out.mkdir(parents=True, exist_ok=True)
shaders = repo / "CppProject/Asset/Shaders"
compiled = shaders / "Compiled"
targets = [compiled / name for name in ['shader_color_fog.fsh.d3d','shader_color_fog_lights.fsh.d3d','shader_color_fog_lights_opaque.fsh.d3d','shader_color_fog_opaque.fsh.d3d','shader_high_auxiliary.fsh.d3d','shader_high_auxiliary_opaque.fsh.d3d','shader_high_auxiliary_standard.fsh.d3d','shader_high_auxiliary_standard_opaque.fsh.d3d','shader_high_gbuffers_color.fsh.d3d','shader_high_gbuffers_color_opaque.fsh.d3d','shader_high_gbuffers_sun.fsh.d3d','shader_high_gbuffers_sun_opaque.fsh.d3d','shader_high_light_point.fsh.d3d','shader_high_light_point_opaque.fsh.d3d','shader_high_light_point_shadowless.fsh.d3d','shader_high_light_spot.fsh.d3d','shader_high_light_spot_opaque.fsh.d3d','shader_high_light_sun.fsh.d3d','shader_high_light_sun_opaque.fsh.d3d','shader_replace_alpha.fsh.d3d','shader_replace_alpha_opaque.fsh.d3d']]
assert all(path.is_file() for path in targets)
commit = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True).strip()
assert commit == os.environ["GITHUB_SHA"]

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def rel(path):
    return path.relative_to(repo).as_posix()

source_paths = sorted(path for path in shaders.iterdir() if path.is_file() and (path.suffix in (".vsh", ".fsh") or path.name.endswith((".gsh.glsl", ".gsh.hlsl"))))
source_paths.extend(repo / path for path in (
    "CppProject/Asset/Shader.cpp", "CppProject/Asset/ShaderLoadD3D11.cpp",
    "CppProject/Asset/ShaderLoadPointD3D11.cpp", "CppProject/Asset/Shader.hpp",
    "CppProject/Generated/Scripts68.cpp", "CppProject/Generated/Scripts72.cpp",
    "CppProject/Generated/Scripts74.cpp", "CppProject/Generated/Scripts79.cpp",
    "CppProject/Generated/Scripts80.cpp", "CppProject/Generated/Scripts81.cpp",
    "CppProject/Generated/Scripts.hpp", "CppProject/CMakeLists.txt", "CppProject/Asset/index.qrc",
    "CppProject/Render/ColorTemperature.hpp", "CppProject/Generated/Scripts16.cpp",
    "CppProject/Render/MaterialGraph.hpp", "CppProject/Render/MaterialGraphGradient.hpp",
    "CppProject/Render/MaterialGraphJson.hpp", "CppProject/Render/MaterialGraphEditor.cpp",
    "CppProject/Mcp/McpServer.cpp", "CppProject/Render/MaterialMapInspector.hpp",
    "CppProject/Render/MaterialMapInspector.cpp", "CppProject/Generated/Scripts88.cpp",
))
source = {rel(path): digest(path) for path in source_paths}
if opts.mode != "baseline":
    assert "rampMode > 512" in (shaders / "common_material.fsh").read_text(encoding="utf-8")
before = {rel(path): digest(path) for path in compiled.glob("*.d3d")}
old_target = {rel(path): before[rel(path)] for path in targets}
other = {key: value for key, value in before.items() if key not in old_target}

def validate_dxbc(path):
    data = path.read_bytes()
    assert len(data) >= 32 and data[:4] == b"DXBC", path
    length, chunks = struct.unpack_from("<II", data, 24)
    assert length == len(data) and chunks > 0 and 32 + chunks * 4 <= length, path
    table_end = 32 + chunks * 4
    for chunk in range(chunks):
        offset, = struct.unpack_from("<I", data, 32 + chunk * 4)
        assert table_end <= offset <= length - 8, path
        size, = struct.unpack_from("<I", data, offset + 4)
        assert offset + 8 + size <= length, path
    return data

def native_check():
    env = os.environ.copy()
    env["MINEIMATOR_GRAPH_LEGACY_OUT"] = str(out / "legacy.json")
    if opts.reference:
        env["MINEIMATOR_GRAPH_LEGACY_REFERENCE"] = str(opts.reference.resolve(strict=True))
    command = [sys.executable, str(repo / "tests/native_editor_smoke.py"),
               "--disposable-editor", str(app), "--gfx", "d3d", "--extended-correctness"]
    subprocess.run(command, check=True, timeout=960, env=env)
    actual = out / "legacy.json"
    assert actual.is_file()
    if opts.reference:
        assert json.loads(actual.read_text(encoding="utf-8")) == json.loads(opts.reference.read_text(encoding="utf-8"))
    log = (app.parent / "logs/latest.log").read_text(encoding="utf-8", errors="replace")
    assert "Graphics API: D3D11" in log and "Resources loaded" in log
    assert "No cache found for shader" not in log and "Could not open shader cache" not in log
    assert "shader failed" not in log, log[-12000:]
    return log

if opts.mode == "regenerate":
    times = {}
    future = max(time.time_ns() + 7_200_000_000_000,
                 max(path.stat().st_mtime_ns for path in source_paths) + 2_000_000_000)
    try:
        for path in compiled.glob("*.d3d"):
            if path not in targets:
                info = path.stat()
                times[path] = (info.st_atime_ns, info.st_mtime_ns)
                os.utime(path, ns=(info.st_atime_ns, future))
        for path in targets:
            path.unlink()
            assert not path.exists()
        log = native_check()
        for name in {path.name.removesuffix(".fsh.d3d").removesuffix("_opaque") for path in targets}:
            count = sum(path.name.removesuffix(".fsh.d3d").removesuffix("_opaque") == name for path in targets)
            assert log.count(f"Compiling {name} (ps_4_0)") >= count, (name, log[-16000:])
    finally:
        for path, stamp in times.items():
            os.utime(path, ns=stamp)
else:
    for path in targets:
        validate_dxbc(path)
    with tempfile.TemporaryDirectory(prefix="minions-release-shaders-", dir=out) as tmp:
        hidden = Path(tmp) / "Shaders"
        shaders.rename(hidden)
        try:
            log = native_check()
            assert not shaders.exists(), "release wrote source shader directory"
            assert "Compiling shader_" not in log and "Debug mode enabled" not in log
        finally:
            hidden.rename(shaders)

assert source == {rel(path): digest(path) for path in source_paths}, "shader source changed"
after = {rel(path): digest(path) for path in compiled.glob("*.d3d")}
assert other == {key: value for key, value in after.items() if key not in old_target}, "non-target shader changed"
assert set(after) == set(before)
if opts.mode == "regenerate":
    for target in targets:
        assert after[rel(target)] != old_target[rel(target)], (target, "fragment did not change")
else:
    assert before == after, "release changed embedded inputs"

manifest = {"revision": commit, "mode": opts.mode, "sources": source, "binaries": {}}
for path in targets:
    data = validate_dxbc(path)
    blob = hashlib.sha1(("blob " + str(len(data)) + "\0").encode("ascii") + data).hexdigest()
    meta = {"path": rel(path), "bytes": len(data), "sha256": digest(path), "git_blob": blob,
            "previous_sha256": old_target[rel(path)]}
    manifest["binaries"][path.name] = meta
    print("SHADER_META " + json.dumps(meta, sort_keys=True), flush=True)
    if opts.mode == "regenerate":
        shutil.copyfile(path, out / path.name)
        encoded = base64.b64encode(data).decode("ascii")
        chunks = [encoded[i:i + 1024] for i in range(0, len(encoded), 1024)]
        for i, chunk in enumerate(chunks):
            print(f"SHADER_BYTES {path.name} {i + 1}/{len(chunks)} {chunk}", flush=True)
(out / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True), encoding="utf-8")
for path, sha in source.items():
    print(f"SHADER_SOURCE {sha} {path}", flush=True)
print(f"SHADER_REVISION {commit} {opts.mode}", flush=True)
print("native D3D UV stripe graph and target-only shader bytes verified")
