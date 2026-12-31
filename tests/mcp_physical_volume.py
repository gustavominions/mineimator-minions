import argparse
import json
import math
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--expect-legacy", action="store_true")
opts = parser.parse_args()

url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(**args):
    global rid
    rid += 1
    req = urllib.request.Request(
        url,
        json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                    "params": {"name": "evaluate_physical_lighting", "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=20) as resp:
        reply = json.load(resp)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), result
    return json.loads(result["content"][0]["text"])["volume"]


def query(steps, start=(0, 0, 0), ray=(0, 0, 1), distance=120, sigma_a=0.2, sigma_s=0.8):
    return call(
        radiance=2.0, surface_pos=[0, 0, 0], surface_normal=[0, 0, 1],
        ray_origin=list(start), ray_dir=list(ray), ray_distance=distance,
        volume_box={"min": [-1, -1, 40.1], "max": [1, 1, 40.2],
                    "sigma_a": sigma_a, "sigma_s": sigma_s, "anisotropy_g": 0.0, "steps": steps})


def check(vol, length):
    expected_t = math.exp(-length)
    expected_s = 1.6 / (4.0 * math.pi) * -math.expm1(-length)
    assert abs(vol["transmittance"] - expected_t) < 1e-12, vol
    assert all(abs(c - expected_s) < 1e-12 for c in vol["in_scattered"]), vol


if opts.expect_legacy:
    vol = query(4)
    assert vol["transmittance"] == 1.0 and vol["in_scattered"] == [0, 0, 0] and vol["steps_taken"] == 4, vol
    print("native thin local volume midpoint miss reproduced")
else:
    for steps in (4, 64, 256):
        check(query(steps), 0.1)
    check(query(4, start=(0, 0, 100), ray=(0, 0, -1)), 0.1)
    check(query(4, start=(0, 0, 40.15), distance=0.1), 0.05)
    miss = query(4, start=(2, 0, 0))
    empty = query(4, sigma_a=0, sigma_s=0)
    for vol in (miss, empty):
        assert vol["transmittance"] == 1 and vol["in_scattered"] == [0, 0, 0], vol
    print("native thin local volume clipped analytic transmittance and scattering passed")
