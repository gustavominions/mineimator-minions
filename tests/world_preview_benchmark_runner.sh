set -euo pipefail

root="$RUNNER_TEMP/world-preview-benchmark"
mkdir -p "$root"
stage="$GITHUB_WORKSPACE"
baseline="$stage/baseline-source"
candidate="$stage/candidate-source"
test "$(git -C "$baseline" rev-parse HEAD)" = fb798dd3a503f7dae221bbbe22ee9c0de2dd2417
test "$(git -C "$candidate" rev-parse HEAD)" = 2edaca5b2178fc1671491bd9030fdb517a6cc75d
for which in baseline candidate; do
  src="$stage/$which-source"
  git -C "$src" ls-tree -r HEAD -- Setup.sh Assets CppProject/External > "$root/$which-assets.txt"
done
cmp "$root/baseline-assets.txt" "$root/candidate-assets.txt"
clang++ --version | tee "$root/compiler.txt"
lscpu | tee "$root/cpu.txt"
export OMP_NUM_THREADS=4 OMP_DYNAMIC=FALSE QT_HASH_SEED=0
for which in baseline candidate; do
  src="$stage/$which-source"
  cp "$stage/tests/world_preview_benchmark_hook.cpp" "$src/tests/world_lifecycle.cpp"
  python3 - "$src/CppProject/World/Region.cpp" <<'PY'
import sys
from pathlib import Path
p=Path(sys.argv[1])
source=p.read_text()
hunks=(
    ("\tRegionLoader* Region::loader;", "\tRegionLoader* Region::loader;\n\tvoid WorldBenchmarkMark(int stage);"),
    ("\t\tQFile file(filename);", "\t\tWorldBenchmarkMark(0);\n\t\tQFile file(filename);"),
    ("\t\tnumChunks = records.size();", "\t\tWorldBenchmarkMark(1);\n\t\tnumChunks = records.size();"),
    ("\t\t\tGeneratePreview(FIRST);", "\t\t\tWorldBenchmarkMark(2);\n\t\t\tGeneratePreview(FIRST);\n\t\t\tWorldBenchmarkMark(3);"),
)
for old,new in hunks:
    assert source.count(old)==1,old
    source=source.replace(old,new)
p.write_text(source)
PY
  (cd "$src" && sh Setup.sh Sources)
  cmake -S "$src/CppProject" -B "$src/build-editor" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DDEV_DIR="$DEV_DIR" \
    -DCMAKE_CXX_COMPILER="$(command -v clang++)" -DMINEIMATOR_WORLD_LIFECYCLE_TEST=ON
  cmake --build "$src/build-editor" --parallel "$JOBS"
done
for width in 4 8; do
  fixture="$root/world-$width"
  python3 "$stage/tests/world_preview_benchmark_fixture.py" "$fixture" --width "$width" --compression zlib | tee "$root/fixture-$width.json"
  for round in baseline-1 candidate-1 candidate-2 baseline-2; do
    which="${round%-*}"
    src="$stage/$which-source"
    out="$root/$width-$round"
    mkdir -p "$out"/{home,cache,config,data,runtime}
    chmod 700 "$out/runtime"
    (
      export HOME="$out/home" XDG_CONFIG_HOME="$out/config"
      export XDG_CACHE_HOME="$out/cache" XDG_DATA_HOME="$out/data" XDG_RUNTIME_DIR="$out/runtime"
      export QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 ALSOFT_DRIVERS=null
      export MINEIMATOR_WORLD_BENCHMARK_FIXTURE="$fixture/region/r.0.0.mca"
      export MINEIMATOR_WORLD_BENCHMARK_CHUNKS=$((width*width))
      unset MINEIMATOR_MCP_TOKEN MINEIMATOR_WORLD_LIFECYCLE_FIXTURE MINEIMATOR_POINT_SHADOW_MULTIVIEW
      cd "$src/build-editor"
      timeout -k 10s 240s xvfb-run -a -e "$out/xvfb.log" -s "-screen 0 1280x720x24 -nolisten tcp +extension GLX" \
        ./Mine-imator --gfx gl > "$out/editor.log" 2>&1
    ) || { tail -160 "$out/editor.log"; exit 1; }
    grep '^WORLD_BENCH ' "$out/editor.log" | tee "$out/samples.jsonl"
    test "$(wc -l < "$out/samples.jsonl")" = 3
  done
done
python3 "$stage/tests/world_preview_benchmark_report.py" "$root" | tee "$root/report.json"
