"""End-to-end test for async splats sequence playback.

Loads a frame sequence, verifies the async pipeline states (parsing/uploading),
captures frames during playback to confirm frame switching, and reports timing.
"""
import sys, time, json, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rpc import rpc

SEQ_DIR = "E:/Code/RTGaussianPC/demo_output/models"
OUT_DIR = "E:/Code/Splatshop/dev_scripts/test_captures"

os.makedirs(OUT_DIR, exist_ok=True)

def log(msg):
    print(f"[test] {msg}", flush=True)

# 1. Load sequence (async: setFrames returns immediately, first frame loads in background)
t0 = time.time()
r = rpc("scene.splats_sequence.load", {"path": SEQ_DIR, "name": "person_async"})
t1 = time.time()
log(f"load call took {t1-t0:.3f}s -> {json.dumps(r, ensure_ascii=False)}")
seq_id = r["data"]["id"]
frame_count = r["data"]["frames"]
assert frame_count > 0, "no frames"

# 2. Poll status until first frame loaded (currentFrame >= 0)
log("waiting for first frame to load asynchronously...")
deadline = time.time() + 30
first_loaded = False
while time.time() < deadline:
    st = rpc("scene.splats_sequence.status", {})
    cf = st["data"]["loadedFrame"]
    pf = st["data"]["parsingFrame"]
    uf = st["data"]["uploadingFrame"]
    log(f"  status: loadedFrame={cf} parsingFrame={pf} uploadingFrame={uf} err={st['data']['lastError']!r}")
    if cf >= 0:
        first_loaded = True
        log(f"first frame loaded: {cf}")
        break
    time.sleep(0.3)
assert first_loaded, "first frame never loaded within 30s"

# 3. Capture the first frame
r = rpc("viewport.capture", {"path": f"{OUT_DIR}/frame_0.png"})
log(f"capture frame 0: {r['ok']}")

# 4. Seek to a few frames and capture each (verifying frame switching)
test_frames = [10, 50, 100, 150]
for f in test_frames:
    if f >= frame_count:
        continue
    r = rpc("scene.splats_sequence.seek", {"frame": f})
    log(f"seek -> {f}: {r['data']['frame']}")
    # Wait for loadedFrame to catch up (async)
    deadline = time.time() + 15
    while time.time() < deadline:
        st = rpc("scene.splats_sequence.status", {})
        if st["data"]["loadedFrame"] == f:
            break
        time.sleep(0.2)
    st = rpc("scene.splats_sequence.status", {})
    log(f"  after seek {f}: loadedFrame={st['data']['loadedFrame']}")
    rpc("viewport.capture", {"path": f"{OUT_DIR}/frame_{f}.png"})

# 5. Playback test: play at 10 FPS for ~3 seconds, capture timing
log("starting playback at 10 FPS...")
r = rpc("scene.splats_sequence.play", {"fps": 10.0, "loop": True})
log(f"play: {r['data']}")
play_start = time.time()
frames_seen = set()
samples = []
while time.time() - play_start < 3.0:
    st = rpc("scene.splats_sequence.status", {})
    cf = st["data"]["loadedFrame"]
    frames_seen.add(cf)
    samples.append((time.time() - play_start, cf, st["data"]["parsingFrame"], st["data"]["uploadingFrame"]))
    time.sleep(0.05)
rpc("scene.splats_sequence.pause", {})
play_dur = time.time() - play_start
log(f"playback {play_dur:.2f}s: {len(frames_seen)} distinct loadedFrames seen, "
    f"range [{min(frames_seen)},{max(frames_seen)}]")

# 6. Capture mid-playback frame
rpc("viewport.capture", {"path": f"{OUT_DIR}/playback_mid.png"})
log("captured playback_mid.png")

# 7. Report async activity evidence
parsing_active = sum(1 for _,_,p,_ in samples if p >= 0)
uploading_active = sum(1 for _,_,_,u in samples if u >= 0)
log(f"async evidence: parsing active in {parsing_active}/{len(samples)} samples, "
    f"uploading active in {uploading_active}/{len(samples)} samples")

# 8. Stop and verify reset
r = rpc("scene.splats_sequence.stop", {})
log(f"stop: {r['data']}")

print(json.dumps({
    "frame_count": frame_count,
    "first_loaded": first_loaded,
    "frames_seen_in_playback": len(frames_seen),
    "playback_duration_s": round(play_dur, 2),
    "parsing_active_samples": parsing_active,
    "uploading_active_samples": uploading_active,
    "captures": [f for f in os.listdir(OUT_DIR) if f.endswith('.png')],
}, ensure_ascii=False, indent=2))
