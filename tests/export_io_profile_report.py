import argparse
import json
from pathlib import Path
import re
import statistics

parser = argparse.ArgumentParser()
parser.add_argument("log", type=Path)
parser.add_argument("jobs", type=Path)
args = parser.parse_args()
jobs = json.loads(args.jobs.read_text(encoding="utf-8"))
assert len(jobs) == 8 and len({job["id"] for job in jobs}) == 8
fields = ("reads", "bytes", "alloc", "transfer", "rows", "cleanup", "phase1", "phase2", "phase3", "phase4", "tail")
pattern = re.compile(r"export io profile (png|video|sequence) job (\d+) frame (\d+) size (\d+) (\d+)" +
                     "".join(r" " + field + r" (\d+)" for field in fields))
records = {}
wanted = {job["id"] for job in jobs}
for line in args.log.read_text(encoding="utf-8", errors="replace").splitlines():
    if "export io profile" not in line:
        continue
    match = pattern.search(line)
    assert match, line
    kind = match[1]
    jid, frame, width, height = map(int, match.groups()[1:5])
    if jid not in wanted:
        continue
    group = records.setdefault((jid, kind), {})
    assert frame not in group, (jid, kind, frame)
    group[frame] = (width, height, dict(zip(fields, map(int, match.groups()[5:]))))

for job in jobs:
    jid, kind, count = job["id"], job["kind"], job["frames"]
    groups = (kind, "sequence") if kind == "png" else (kind,)
    for group_kind in groups:
        group = records[jid, group_kind]
        assert set(group) == set(range(count)), (jid, group_kind, sorted(group))
        for width, height, timings in group.values():
            if group_kind == "sequence":
                assert (width, height) == (0, 0) and timings["reads"] == 0
            else:
                assert (width, height) == (job["width"], job["height"])
                assert timings["reads"] == 1 and timings["bytes"] >= width * height, timings
        phases = {"png": ("submit_open", "readback", "png_encode", "commit"),
                  "video": ("readback", "scale", "codec", "audio"),
                  "sequence": ("destination_check", "reserve_directory", "save_image", "publish_rename")}[group_kind]
        values = {label: round(statistics.median(t[2][field] for t in group.values()) / 1e6, 4)
                  for label, field in zip(phases, ("phase1", "phase2", "phase3", "phase4"))}
        values.update({field: round(statistics.median(t[2][field] for t in group.values()) / 1e6, 4)
                       for field in ("alloc", "transfer", "rows", "cleanup", "tail")})
        print("export io native median ms", group_kind, job["width"], job["height"], jid, values, flush=True)
    print("export io client wall ms", kind, job["width"], job["height"], jid, job["wall_ms"], flush=True)
