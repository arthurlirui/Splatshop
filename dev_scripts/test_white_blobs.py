"""Verify the SH fix: play the person sequence and check rendered frames
for white-opaque-blob artifacts (near-255 pixels covering large areas).

The reported symptom: many white opaque gaussian spheres when rendering the
sequence. Detection: fraction of pixels that are near-white (r,g,b all > 240)
at high alpha (fully rendered). A clean human+scene render has very few;
garbage color_resolved / corrupted uploads produce large white blobs.
"""
import sys, time, json, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rpc import rpc
import cv2
import numpy as np

SEQ = "E:/Code/RTGaussianPC/demo_output/models"
OUT = "E:/Code/Splatshop/dev_scripts/sh_fix_check"
os.makedirs(OUT, exist_ok=True)

def log(m): print(f"[check] {m}", flush=True)

def white_stats(img):
    """Return (near_white_frac, max_blob_area_frac) for a BGR frame."""
    b, g, r = img[:, :, 0].astype(int), img[:, :, 1].astype(int), img[:, :, 2].astype(int)
    near_white = (r > 240) & (g > 240) & (b > 240)
    frac = near_white.mean()
    # connected components to find the largest white blob
    n, labels, stats, _ = cv2.connectedComponentsWithStats(near_white.astype(np.uint8), connectivity=8)
    max_blob = 0
    if n > 1:
        max_blob = stats[1:, cv2.CC_STAT_AREA].max()
    return frac, max_blob / near_white.size

# 1. load the sequence (person only, no room — blobs are most visible against dark bg)
log("loading sequence...")
r = rpc("scene.splats_sequence.load", {"path": SEQ, "name": "person_fixcheck"})
log(f"frames={r['data']['frames']}")
deadline = time.time() + 40
while time.time() < deadline:
    st = rpc("scene.splats_sequence.status", {})
    if st["data"]["loadedFrame"] >= 0:
        break
    time.sleep(0.3)
log(f"first frame loaded: {rpc('scene.splats_sequence.status', {})['data']['loadedFrame']}")

# 2. capture several frames spread across the sequence (seek + play)
frames_checked = []
targets = [0, 40, 80, 120]
for t in targets:
    rpc("scene.splats_sequence.seek", {"frame": t})
    deadline = time.time() + 15
    while time.time() < deadline:
        st = rpc("scene.splats_sequence.status", {})
        if st["data"]["loadedFrame"] == t:
            break
        time.sleep(0.1)
    time.sleep(0.4)  # let a couple render frames pass (full resolve now per-frame)
    p = os.path.join(OUT, f"seek_{t}.png")
    rpc("viewport.capture", {"path": p})
    img = cv2.imread(p)
    frac, blob = white_stats(img)
    frames_checked.append({"frame": t, "white_frac": round(frac, 5), "max_blob_frac": round(blob, 5)})
    log(f"seek {t}: near_white={frac*100:.3f}%  max_blob={blob*100:.3f}%")

# 3. continuous playback captures (the case where async race showed up)
log("playing at 15fps and capturing mid-playback frames...")
rpc("scene.splats_sequence.play", {"fps": 15.0, "loop": True})
time.sleep(1.0)
for i in range(6):
    p = os.path.join(OUT, f"play_{i}.png")
    rpc("viewport.capture", {"path": p})
    img = cv2.imread(p)
    frac, blob = white_stats(img)
    frames_checked.append({"frame": f"play{i}", "white_frac": round(frac, 5), "max_blob_frac": round(blob, 5)})
    log(f"play {i}: near_white={frac*100:.3f}%  max_blob={blob*100:.3f}%")
    time.sleep(0.7)
rpc("scene.splats_sequence.pause")

rpc("scene.splats_sequence.stop")
print(json.dumps({"frames": frames_checked}, indent=2))
