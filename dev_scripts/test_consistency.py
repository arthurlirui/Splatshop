"""Pixel-exact consistency stress test for the sequence pipeline.

If any async race / data corruption exists, re-visiting the same sequence
frame produces different renders. Correct pipeline => byte-identical PNGs.

Test 1: seek A -> seek B -> back to A: capture(A) must equal capture(A').
Test 2: rapid seek sweep (stress the parse thread + upload swap).
Test 3: same frame captured twice in a row must be identical.
"""
import sys, time, json, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rpc import rpc

SEQ = "E:/Code/RTGaussianPC/demo_output/models"
OUT = "E:/Code/Splatshop/dev_scripts/consistency_check"
os.makedirs(OUT, exist_ok=True)
for f in os.listdir(OUT):
    os.remove(os.path.join(OUT, f))

def log(m): print(f"[consist] {m}", flush=True)

def seek_and_wait(frame, timeout=15):
    rpc("scene.splats_sequence.seek", {"frame": frame})
    t0 = time.time()
    while time.time() - t0 < timeout:
        st = rpc("scene.splats_sequence.status", {})
        if st["data"]["loadedFrame"] == frame and st["data"]["uploadingFrame"] < 0:
            return True
        time.sleep(0.05)
    return False

def capture(path):
    rpc("viewport.capture", {"path": path})
    with open(path, "rb") as f:
        return f.read()

r = rpc("scene.splats_sequence.load", {"path": SEQ, "name": "consist"})
log(f"frames={r['data']['frames']}")
t0 = time.time()
while time.time() - t0 < 40:
    if rpc("scene.splats_sequence.status", {})["data"]["loadedFrame"] >= 0:
        break
    time.sleep(0.3)

results = []

# Test 1: A -> B -> A determinism
for a, b in [(20, 120), (0, 283), (150, 5)]:
    seek_and_wait(a); time.sleep(0.3)
    d1 = capture(f"{OUT}/a{a}_1.png")
    seek_and_wait(b); time.sleep(0.3)
    capture(f"{OUT}/b{b}.png")
    seek_and_wait(a); time.sleep(0.3)
    d2 = capture(f"{OUT}/a{a}_2.png")
    same = d1 == d2
    results.append(("A-B-A", a, b, same))
    log(f"A={a} B={b}: revisit identical = {same}")

# Test 2: rapid seek sweep (stress parse thread + double-buffer swap)
sweep = list(range(0, 284, 40)) + [283, 0, 100, 100]
for f in sweep:
    rpc("scene.splats_sequence.seek", {"frame": f})
    time.sleep(0.15)  # deliberately faster than load can settle
# settle then verify determinism after the storm
seek_and_wait(100); time.sleep(0.4)
d1 = capture(f"{OUT}/storm_1.png")
seek_and_wait(60); time.sleep(0.4)
seek_and_wait(100); time.sleep(0.4)
d2 = capture(f"{OUT}/storm_2.png")
same = d1 == d2
results.append(("post-storm", 100, None, same))
log(f"post-storm revisit identical = {same}")

# Test 3: same frame, two consecutive captures
d1 = capture(f"{OUT}/consec_1.png")
d2 = capture(f"{OUT}/consec_2.png")
same = d1 == d2
results.append(("consecutive", None, None, same))
log(f"consecutive captures identical = {same}")

rpc("scene.splats_sequence.stop")
ok = all(r[3] for r in results)
print(json.dumps({"all_identical": ok, "results": results}, indent=2))
