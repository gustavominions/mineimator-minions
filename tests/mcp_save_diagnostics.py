import json
from pathlib import Path
import tempfile


def first_json_difference(before, after, path="$"):
    if type(before) is not type(after):
        return {"path": path, "kind": "type", "before": type(before).__name__, "after": type(after).__name__}
    if isinstance(before, dict):
        for key in sorted(before.keys() | after.keys()):
            child = path + "[" + json.dumps(key) + "]"
            if key not in before or key not in after:
                return {"path": child, "kind": "added" if key not in before else "removed"}
            diff = first_json_difference(before[key], after[key], child)
            if diff is not None:
                return diff
        if list(before) != list(after):
            return {"path": path, "kind": "key order", "before": list(before), "after": list(after)}
    elif isinstance(before, list):
        for i, (a, b) in enumerate(zip(before, after)):
            diff = first_json_difference(a, b, f"{path}[{i}]")
            if diff is not None:
                return diff
        if len(before) != len(after):
            return {"path": path, "kind": "length", "before": len(before), "after": len(after)}
    elif before != after:
        return {"path": path, "kind": "value", "before": repr(before)[:240], "after": repr(after)[:240]}
    return None


def report_save_failure(result, before, after, read_error=None, *, evidence_root=None, prefix, label):
    import hashlib

    report = {"result": result, "read_error": read_error, "before_size": len(before),
              "before_sha256": hashlib.sha256(before).hexdigest()}
    if after is not None:
        report.update(after_size=len(after), after_sha256=hashlib.sha256(after).hexdigest())
        if before != after:
            offset = next((i for i, (a, b) in enumerate(zip(before, after)) if a != b),
                          min(len(before), len(after)))
            report.update(first_byte=offset, before_bytes=repr(before[max(0, offset-40):offset+40]),
                          after_bytes=repr(after[max(0, offset-40):offset+40]))
        try:
            report["json_diff"] = first_json_difference(json.loads(before), json.loads(after))
        except (ValueError, UnicodeError) as exc:
            report["json_error"] = str(exc)
    if evidence_root is not None:
        try:
            evidence = Path(tempfile.mkdtemp(prefix=prefix, dir=evidence_root))
            (evidence / "before.miproject").write_bytes(before)
            if after is not None:
                (evidence / "after.miproject").write_bytes(after)
            report["evidence"] = str(evidence)
            (evidence / "diagnostic.json").write_text(json.dumps(report, sort_keys=True), encoding="utf-8")
        except OSError as exc:
            report["evidence_error"] = str(exc)
    print(label + " " + json.dumps(report, sort_keys=True), flush=True)


