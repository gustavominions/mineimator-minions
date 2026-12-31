import json
import math
from pathlib import Path
import statistics
import sys

bench = json.loads(Path(sys.argv[1]).read_text())
rows = []
fields = ("prepare_submit", "image_alloc", "color_total", "gl_copy", "gl_read", "gl_flip", "lower_total")
for line in Path(sys.argv[2]).read_text(errors="replace").splitlines():
    if not line.startswith("READBACK_SPLIT "):
        continue
    serial, width, height, fmt, *values = line.split()[1:]
    assert int(serial) == len(rows) + 1 and (int(width), int(height)) == (1920, 1080), line
    row = dict(zip(fields, map(float, values)))
    assert len(values) == len(fields) and all(math.isfinite(v) and v >= 0 for v in row.values()), line
    assert row["gl_read"] + row["gl_flip"] <= row["gl_copy"] + 0.01, line
    assert row["gl_copy"] <= row["color_total"] + 0.01, line
    assert math.isclose(row["prepare_submit"] + row["image_alloc"] + row["color_total"], row["lower_total"], abs_tol=0.01), line
    row["format"] = int(fmt)
    rows.append(row)
span = bench["warmup"] + bench["repeats"]
assert len(rows) == span * len(bench["results"]), (len(rows), span, len(bench["results"]))
for i, result in enumerate(bench["results"]):
    assert result["width"] == 1920 and result["height"] == 1080
    assert len(set(result["png_sha256"])) == 1, result["png_sha256"]
    selected = rows[i*span+bench["warmup"]:(i+1)*span]
    assert len(selected) == len(result["stage_times_ms"])
    for lower, handler in zip(selected, result["stage_times_ms"]):
        lower["handler_readback_encode"] = handler["readback_encode"]
        # Includes QBuffer setup, QImage PNG save/compression, threshold checks and log overhead.
        lower["png_plus_unattributed_tail"] = handler["readback_encode"] - lower["lower_total"]
        assert lower["png_plus_unattributed_tail"] >= -0.01, (lower, handler)
        lower["color_exclusive_gl_copy"] = lower["color_total"] - lower["gl_copy"]
        lower["gl_copy_exclusive_read_flip"] = lower["gl_copy"] - lower["gl_read"] - lower["gl_flip"]
    medians = {k: statistics.median(row[k] for row in selected) for k in selected[0] if k != "format"}
    print("native readback split", result["renderer"], json.dumps({"format": selected[0]["format"], "medians_ms": medians,
          "samples_ms": selected, "png_sha256": result["png_sha256"][0]}), flush=True)
print("native 1080p readback split matched all preview requests and exact PNG hashes", flush=True)
