import os, time, json
from rpc import rpc

outdir = "E:/Code/Splatshop/dev_scripts/frames"
os.makedirs(outdir, exist_ok=True)
for f in os.listdir(outdir):
    os.remove(os.path.join(outdir, f))

# restart playback from frame 0, loop at 15 fps
rpc("scene.splats_sequence.stop")
rpc("scene.splats_sequence.play", {"loop": True, "fps": 15})
time.sleep(0.5)

duration = 19.5
t0 = time.time()
n = 0
timestamps = []
while time.time() - t0 < duration:
    path = f"{outdir}/f{n:04d}.jpg"
    r = rpc("viewport.capture", {"path": path})
    if not r.get("ok"):
        print("capture failed:", r)
        break
    timestamps.append(time.time() - t0)
    n += 1
elapsed = time.time() - t0
print(f"captured {n} frames in {elapsed:.2f}s -> effective {n/elapsed:.2f} fps")
json.dump(timestamps, open(f"{outdir}/timestamps.json", "w"))
