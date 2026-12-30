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
import xml.etree.ElementTree as ET

parser = argparse.ArgumentParser()
parser.add_argument("--app", required=True, type=Path)
parser.add_argument("--repo", required=True, type=Path)
parser.add_argument("--mode", required=True, choices=("regenerate", "release"))
parser.add_argument("--output", required=True, type=Path)
parser.add_argument("--qrc", required=True, type=Path)
opts = parser.parse_args()
repo = opts.repo.resolve(strict=True)
app = opts.app.resolve(strict=True)
out = opts.output.resolve()
out.mkdir(parents=True, exist_ok=True)
shaders = repo / "CppProject/Asset/Shaders"
compiled = shaders / "Compiled"
programs = (
    "shader_color_fog",
    "shader_color_fog_lights",
    "shader_high_gbuffers",
    "shader_high_gbuffers_sun",
    "shader_high_gbuffers_color",
    "shader_high_auxiliary",
    "shader_high_auxiliary_standard",
    "shader_high_light_sun",
    "shader_high_light_point",
    "shader_high_light_point_shadowless",
    "shader_high_light_spot",
    "shader_replace_alpha",
)
targets = []
for name in programs:
    targets.extend(compiled / (name + suffix) for suffix in (".vsh.d3d", ".fsh.d3d"))
    if name != "shader_high_light_point_shadowless":
        targets.append(compiled / (name + "_opaque.fsh.d3d"))
assert len(targets) == 35 and all(path.is_file() for path in targets)
assert not any((compiled / (name + ".gsh.d3d")).exists() for name in programs)
assert not (compiled / "shader_high_light_point_shadowless_opaque.fsh.d3d").exists()
qrc = opts.qrc.resolve(strict=True)
aliases = {}
for entry in ET.parse(qrc).getroot().iter("file"):
    alias = entry.attrib.get("alias")
    if alias:
        assert alias not in aliases, ("duplicate qrc alias", alias)
        aliases[alias] = (qrc.parent / entry.text).resolve(strict=True)
for path in targets:
    alias = path.relative_to(repo / "CppProject/Asset").as_posix()
    assert aliases.get(alias) == path.resolve(strict=True), (alias, aliases.get(alias), path)
for name in programs:
    for suffix in (".vsh", ".fsh"):
        path = shaders / (name + suffix)
        assert aliases.get("Shaders/" + path.name) == path.resolve(strict=True), path
for name in ("common_material.fsh", "common_gbuffers.fsh"):
    path = shaders / name
    assert aliases.get("Shaders/" + name) == path.resolve(strict=True), path
print("35 compiled shader aliases and native source aliases verified", flush=True)
commit = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True).strip()
assert commit == os.environ["GITHUB_SHA"]

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def rel(path):
    return path.relative_to(repo).as_posix()

source_paths = sorted(path for path in shaders.rglob("*") if path.is_file() and
                      (path.suffix in (".vsh", ".fsh") or path.name.endswith((".gsh.hlsl", ".gsh.glsl"))))
source_paths.extend(repo / path for path in (
    "CppProject/Asset/Shader.cpp", "CppProject/Asset/ShaderLoadD3D11.cpp",
    "CppProject/Asset/ShaderLoadPointD3D11.cpp", "CppProject/Asset/Shader.hpp",
    "CppProject/Generated/Scripts74.cpp", "CppProject/Generated/Scripts80.cpp", "CppProject/Generated/Scripts81.cpp",
    "CppProject/Generated/Scripts.hpp", "CppProject/CMakeLists.txt", "CppProject/Asset/index.qrc",
    "CppProject/Render/MaterialGraph.hpp", "CppProject/Render/MaterialGraphChecker.hpp",
    "CppProject/Render/MaterialGraphJson.hpp", "CppProject/Render/MaterialGraphScene.cpp",
    "CppProject/Render/MaterialGraphGradient.hpp",
    "CppProject/Render/MaterialGraphEditor.cpp", "CppProject/Mcp/McpServer.cpp",
    "tests/native_editor_smoke.py", "tests/mcp_shader_graph.py", "tests/mcp_shader_graph_spatial.py",
    "tests/mcp_shader_graph_gradient.py", "tests/material_graph_gradient.cpp",
    "tests/material_graph_ui.cpp",
))
source = {rel(path): digest(path) for path in source_paths}
common = (shaders / "common_material.fsh").read_text(encoding="utf-8")
assert "macro_begin MATERIAL_GRAPH_TINT_LIB" in common and "int rampMode = -uGraphCheckerCells;" in common
assert all(name in common for name in ("uGraphCheckerCells", "uGraphTintLow", "uGraphTintHigh"))
for name in programs:
    shader = (shaders / (name + ".fsh")).read_text(encoding="utf-8")
    if name.startswith("shader_high_gbuffers"):
        assert "common_gbuffers.GBUFFERS_LIB" in shader
    else:
        assert "common_material.MATERIAL_GRAPH_TINT_LIB" in shader
assert "common_material.MATERIAL_GRAPH_TINT_LIB" in (shaders / "common_gbuffers.fsh").read_text(encoding="utf-8")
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

def native_ui_check():
    with tempfile.TemporaryDirectory(prefix="minions-spatial-ui-") as tmp:
        profile = Path(tmp) / "profile"
        env = os.environ.copy()
        for name in ("MINEIMATOR_MCP_TOKEN", "MINEIMATOR_WORLD_ATLAS_TEST",
                     "MINEIMATOR_NATIVE_RESET_TEMPLATE_TEST", "MINEIMATOR_WORLD_LIFECYCLE_TEST"):
            env.pop(name, None)
        env["HOME"] = env["USERPROFILE"] = str(profile)
        env["APPDATA"] = str(profile / "AppData" / "Roaming")
        env["LOCALAPPDATA"] = str(profile / "AppData" / "Local")
        env["HOMEDRIVE"], env["HOMEPATH"] = os.path.splitdrive(str(profile))
        for name in ("HOME", "APPDATA", "LOCALAPPDATA"):
            Path(env[name]).mkdir(parents=True, exist_ok=True)
        env["ALSOFT_DRIVERS"] = "null"
        env["MINEIMATOR_NATIVE_SHADER_GRAPH_UI_TEST"] = "1"
        output_path = out / "native-shader-graph-ui.log"
        with output_path.open("wb") as output:
            result = subprocess.run([str(app), "--gfx", "d3d", "--no-mcp", "--verbose-logs"],
                                    cwd=app.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
                                    timeout=240)
        output = output_path.read_text(encoding="utf-8", errors="replace")
        log = (app.parent / "logs/latest.log").read_text(encoding="utf-8", errors="replace")
        print(output[-24000:], flush=True)
        assert result.returncode == 0 and "native shader graph UI checks passed" in output, output[-12000:]
        assert "Graphics API: D3D11" in log and "Resources loaded" in log
        assert "No cache found for shader" not in log and "Could not open shader cache" not in log
        assert "shader failed" not in log, log[-12000:]
        return log


def native_check():
    subprocess.run([sys.executable, str(repo / "tests/native_editor_smoke.py"),
                    "--disposable-editor", str(app), "--gfx", "d3d", "--shader-graph-spatial"],
                   check=True, timeout=1200)
    log = (app.parent / "logs/latest.log").read_text(encoding="utf-8", errors="replace")
    assert "Graphics API: D3D11" in log and "Resources loaded" in log
    assert "No cache found for shader" not in log and "Could not open shader cache" not in log
    assert "shader failed" not in log, log[-12000:]
    return log + "\n" + native_ui_check()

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
        for name in programs:
            assert f"Compiling {name} (vs_4_0)" in log, (name, log[-12000:])
            expected_ps = 1 if name == "shader_high_light_point_shadowless" else 2
            assert log.count(f"Compiling {name} (ps_4_0)") >= expected_ps, (name, expected_ps, log[-12000:])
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
    for name in programs:
        if name == "shader_high_gbuffers":
            continue
        path = rel(compiled / (name + ".fsh.d3d"))
        assert after[path] != old_target[path], ("active fragment did not change", path)
else:
    assert before == after, "release changed embedded inputs"

manifest = {"revision": commit, "mode": opts.mode, "sources": source, "binaries": {},
            "qrc_sha256": digest(qrc), "qrc_target_aliases": [path.relative_to(repo / "CppProject/Asset").as_posix() for path in targets]}
for path in targets:
    data = validate_dxbc(path)
    blob = hashlib.sha1(("blob " + str(len(data)) + "\0").encode("ascii") + data).hexdigest()
    meta = {"path": rel(path), "bytes": len(data), "sha256": digest(path), "git_blob": blob,
            "previous_sha256": old_target[rel(path)],
            "changed": digest(path) != old_target[rel(path)]}
    manifest["binaries"][path.name] = meta
    print("SHADER_META " + json.dumps(meta, sort_keys=True), flush=True)
    if opts.mode == "regenerate":
        shutil.copyfile(path, out / path.name)
        if meta["changed"]:
            encoded = base64.b64encode(data).decode("ascii")
            chunks = [encoded[i:i + 1024] for i in range(0, len(encoded), 1024)]
            for i, chunk in enumerate(chunks):
                print(f"SHADER_BYTES {path.name} {i + 1}/{len(chunks)} {chunk}", flush=True)
(out / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True), encoding="utf-8")
for path, sha in source.items():
    print(f"SHADER_SOURCE {sha} {path}", flush=True)
print(f"SHADER_REVISION {commit} {opts.mode}", flush=True)
print("native D3D spatial material graph and target-only shader bytes verified")
