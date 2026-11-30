import os, glob, json
import numpy as np
import cv2

frames_dir = "E:/Code/Splatshop/dev_scripts/frames"
ts = json.load(open(f"{frames_dir}/timestamps.json"))
n = len(ts)
duration = ts[-1]
fps = n / duration
print(f"{n} frames, {duration:.2f}s -> {fps:.2f} fps")

files = sorted(glob.glob(f"{frames_dir}/f*.jpg"))
img0 = cv2.imread(files[0])
H, W = img0.shape[:2]
print("frame size:", W, "x", H)

out_path = "E:/Code/Splatshop/person_in_room.mp4"
fourcc = cv2.VideoWriter_fourcc(*"mp4v")
vw = cv2.VideoWriter(out_path, fourcc, fps, (W, H))
gamma = 0.625  # brighten the dim room render
lut = (255.0 * (np.arange(256) / 255.0) ** gamma).astype(np.uint8)
for i, f in enumerate(files):
    img = cv2.imread(f)
    img = cv2.LUT(img, lut)
    vw.write(img)
vw.release()
print("written:", out_path, os.path.getsize(out_path) // 1024, "KB")
