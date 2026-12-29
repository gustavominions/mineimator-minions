set -euo pipefail

root="$RUNNER_TEMP/world-preview-benchmark"
mkdir -p "$root"
stage="$GITHUB_WORKSPACE"
baseline="$stage/baseline-source"
candidate="$stage/candidate-source"
test "$(git -C "$baseline" rev-parse HEAD)" = 2637420d30c8bc5c809e583231a0f3ffeddba776
test "$(git -C "$candidate" rev-parse HEAD)" = 8c9a950e2e44abf5fcfdbd555ba9c8dd372aaf9f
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
  if [ "$which" = candidate ]; then
    python3 - "$src/tests/world_lifecycle.cpp" <<'PY'
import sys
from pathlib import Path
p=Path(sys.argv[1])
s=p.read_text()
old="            chunks.append(QJsonObject"
assert s.count(old)==1
p.write_text(s.replace(old,"            sections += chunk->emptyPreviewSection != nullptr;\n"+old))
PY
  fi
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
  python3 - "$src/CppProject/Generated/Scripts50.cpp" <<'PY'
import sys
from pathlib import Path
p=Path(sys.argv[1])
s=p.read_text()
old='sBool(pack_cache_loaded) = file_exists_lib(cachefile) && res_load_pack_cache(Scope<obj_resource>(self), cachefile);'
assert s.count(old)==1
s=s.replace('#include "Scripts.hpp"','#include "Scripts.hpp"\n#include <cstdio>\n#include <QFileInfo>',1)
p.write_text(s.replace(old,old+'\n\t\t\t\t\t\tstd::fprintf(stderr, "WORLD_BENCH_CACHE_PATH %d %s\\n", int(sBool(pack_cache_loaded)), qPrintable(QFileInfo(cachefile.QStr()).absoluteFilePath()));'))
PY
  (cd "$src" && sh Setup.sh Sources)
  cmake -S "$src/CppProject" -B "$src/build-editor" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DDEV_DIR="$DEV_DIR" \
    -DCMAKE_CXX_COMPILER="$(command -v clang++)" -DMINEIMATOR_WORLD_LIFECYCLE_TEST=ON
  cmake --build "$src/build-editor" --parallel "$JOBS"
done
run_editor() {
  local which="$1" out="$2" fixture="$3" expected="$4" warm="$5"
  local src="$stage/$which-source" state="$root/startup-$which"
  mkdir -p "$out" "$state"/{home,cache,config,data,runtime}
  chmod 700 "$state/runtime"
  (
    export HOME="$state/home" XDG_CONFIG_HOME="$state/config"
    export XDG_CACHE_HOME="$state/cache" XDG_DATA_HOME="$state/data" XDG_RUNTIME_DIR="$state/runtime"
    export QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 ALSOFT_DRIVERS=null
    export MINEIMATOR_WORLD_BENCHMARK_FIXTURE="$fixture"
    export MINEIMATOR_WORLD_BENCHMARK_CHUNKS="$expected"
    export MINEIMATOR_WORLD_BENCHMARK_PREWARM="$warm"
    unset MINEIMATOR_MCP_TOKEN MINEIMATOR_WORLD_LIFECYCLE_FIXTURE MINEIMATOR_POINT_SHADOW_MULTIVIEW
    cd "$src/build-editor"
    timeout -k 10s 240s xvfb-run -a -e "$out/xvfb.log" -s "-screen 0 1280x720x24 -nolisten tcp +extension GLX" \
      ./Mine-imator --gfx gl > "$out/editor.log" 2>&1
  ) || { tail -160 "$out/editor.log"; return 1; }
  grep '^WORLD_BENCH_CACHE_PATH ' "$out/editor.log"
}
for width in 4 8; do
  fixture="$root/world-$width"
  python3 "$stage/tests/world_preview_benchmark_fixture.py" "$fixture" --width "$width" --compression zlib | tee "$root/fixture-$width.json"
done
for which in baseline candidate; do
  out="$root/prewarm-$which"
  run_editor "$which" "$out" "$root/world-4/region/r.0.0.mca" 16 1
  grep '^WORLD_BENCH_WARMUP 0$' "$out/editor.log"
  grep '^WORLD_BENCH_CACHE_PATH 0 ' "$out/editor.log" > "$out/cache-path.txt"
  test "$(wc -l < "$out/cache-path.txt")" = 1
  cache_path="$(cut -d' ' -f3- "$out/cache-path.txt")"
  test -s "$cache_path"
  sha256sum "$cache_path" | tee "$out/cache-sha.txt"
done
for width in 4 8; do
  fixture="$root/world-$width"
  for round in baseline-1 candidate-1 candidate-2 baseline-2; do
    which="${round%-*}"
    out="$root/$width-$round"
    run_editor "$which" "$out" "$fixture/region/r.0.0.mca" "$((width*width))" 0
    grep '^WORLD_BENCH_CACHE_PATH 1 ' "$out/editor.log" > "$out/cache-path.txt"
    test "$(wc -l < "$out/cache-path.txt")" = 1
    test "$(cut -d' ' -f3- "$out/cache-path.txt")" = "$(cut -d' ' -f3- "$root/prewarm-$which/cache-path.txt")"
    grep '^WORLD_BENCH ' "$out/editor.log" | tee "$out/samples.jsonl"
    test "$(wc -l < "$out/samples.jsonl")" = 3
  done
done
python3 "$stage/tests/world_preview_benchmark_report.py" "$root" | tee "$root/report.json"
