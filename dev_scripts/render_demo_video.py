"""Load room + person sequence, play back, and encode a video demo with OpenCV."""
import sys, time, json, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rpc import rpc
import cv2

ROOM = "E:/GSData/lv2-right/point_cloud.ply"
SEQ  = "E:/Code/RTGaussianPC/demo_output/models"
OUT_DIR = "E:/Code/Splatshop/dev_scripts/demo_video"
FRAMES_DIR = os.path.join(OUT_DIR, "frames")
VIDEO_PATH = os.path.join(OUT_DIR, "demo.mp4")
os.makedirs(FRAMES_DIR, exist_ok=True)
for f in os.listdir(FRAMES_DIR):
    os.remove(os.path.join(FRAMES_DIR, f))

def log(m): print(f"[demo] {m}", flush=True)

# 1. Load room (z-up -> y-up: rotate -90 deg around X)
log("loading room...")
r = rpc("scene.splats.load_file", {"path": ROOM})
room_id = r["data"]["id"]
log(f"room node {room_id}, count={r['data']['count']}")
rpc("motion.set_transform", {"id": room_id, "rotation": [0.7071068, -0.7071068, 0, 0]})
log("room rotated to y-up")

# 2. Load person sequence
log("loading person sequence (async)...")
r = rpc("scene.splats_sequence.load", {"path": SEQ, "name": "person"})
seq_id = r["data"]["id"]
log(f"sequence node {seq_id}, frames={r['data']['frames']}")

# 3. Wait for first frame loaded
log("waiting for first sequence frame...")
deadline = time.time() + 40
while time.time() < deadline:
    st = rpc("scene.splats_sequence.status", {})
    if st["data"]["loadedFrame"] >= 0:
        log(f"first frame loaded: {st['data']['loadedFrame']}")
        break
    time.sleep(0.3)
else:
    raise RuntimeError("first frame never loaded")

# 4. Capture a static establishing shot of the room+person
time.sleep(1.0)  # let rendering settle
r = rpc("viewport.capture", {"path": os.path.join(OUT_DIR, "establishing.jpg")})
log(f"establishing shot: {r['ok']}")

# 5. Record video: play sequence at 15 fps, capture frames for ~20s
FPS = 15
DURATION = 20.0
rpc("scene.splats_sequence.stop")
rpc("scene.splats_sequence.play", {"loop": True, "fps": FPS})
log(f"recording {DURATION}s at {FPS} fps...")
time.sleep(0.5)

t0 = time.time()
n = 0
timestamps = []
while time.time() - t0 < DURATION:
    path = os.path.join(FRAMES_DIR, f"f{n:04d}.jpg")
    r = rpc("viewport.capture", {"path": path})
    if not r.get("ok"):
        log(f"capture failed at {n}: {r}")
        break
    timestamps.append(time.time() - t0)
    n += 1
elapsed = time.time() - t0
rpc("scene.splats_sequence.pause")
log(f"captured {n} frames in {elapsed:.2f}s -> effective {n/elapsed:.2f} fps")

json.dump(timestamps, open(os.path.join(FRAMES_DIR, "timestamps.json"), "w"))

# 6. Encode video with OpenCV
log("encoding video with OpenCV...")
first = cv2.imread(os.path.join(FRAMES_DIR, "f0000.jpg"))
h, w = first.shape[:2]
fourcc = cv2.VideoWriter_fourcc(*"mp4v")
vw = cv2.VideoWriter(VIDEO_PATH, fourcc, FPS, (w, h))
if not vw.isOpened():
    raise RuntimeError("VideoWriter failed to open")
for i in range(n):
    img = cv2.imread(os.path.join(FRAMES_DIR, f"f{i:04d}.jpg"))
    if img is None:
        log(f"missing frame {i}, skip")
        continue
    vw.write(img)
vw.release()
vsize = os.path.getsize(VIDEO_PATH)
log(f"video written: {VIDEO_PATH} ({w}x{h}, {n} frames, {vsize/1024/1024:.1f} MB)")

print(json.dumps({
    "room_id": room_id, "seq_id": seq_id,
    "frames_captured": n, "effective_fps": round(n/elapsed, 2),
    "video": VIDEO_PATH, "video_mb": round(vsize/1024/1024, 2),
}, ensure_ascii=False, indent=2))
