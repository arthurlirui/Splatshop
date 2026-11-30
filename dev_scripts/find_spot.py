import numpy as np

# Read room PLY (positions only)
path = "E:/GSData/lv2-right/point_cloud.ply"
with open(path, 'rb') as f:
    header = b""
    while b"end_header" not in header:
        header += f.readline()
    props, num = [], 0
    for line in header.decode(errors='ignore').replace('\r','').split('\n'):
        t = line.split()
        if len(t) >= 3 and t[0] == 'element' and t[1] == 'vertex': num = int(t[2])
        if len(t) >= 3 and t[0] == 'property' and t[1] == 'float': props.append(t[2])
    dt = np.dtype([(p, '<f4') for p in props])
    data = np.frombuffer(f.read(num * dt.itemsize), dtype=dt, count=num)

x, y, z = data['x'].astype(np.float64), data['y'].astype(np.float64), data['z'].astype(np.float64)
# z-up -> y-up (same rotation as the app: Rx(-90): (x,y,z) -> (x, z, -y))
wx, wy, wz = x, z, -y
print("world bounds: x[%.1f,%.1f] y[%.1f,%.1f] z[%.1f,%.1f]" %
      (wx.min(), wx.max(), wy.min(), wy.max(), wz.min(), wz.max()))

# Floor: dominant height cluster in lower half
hist, edges = np.histogram(wy, bins=60)
lower = hist[:30]
floor_guess = edges[:30][np.argmax(lower)]
print("floor height (dominant low cluster): %.2f" % floor_guess)

# Grid xz at 0.5m; find cells with complete floor + headroom
cell = 0.5
mask_floor = (wy > floor_guess - 0.4) & (wy < floor_guess + 0.4)
ix = ((wx - wx.min()) / cell).astype(int)
iz = ((wz - wz.min()) / cell).astype(int)
gx, gz = int((wx.max()-wx.min())/cell), int((wz.max()-wz.min())/cell)

floor_count = np.zeros((gx+1, gz+1))
head_count = np.zeros((gx+1, gz+1))
fi = ix[mask_floor]; fj = iz[mask_floor]
np.add.at(floor_count, (fi, fj), 1)
mask_head = (wy > floor_guess + 0.5) & (wy < floor_guess + 2.2)
hi, hj = ix[mask_head], iz[mask_head]
np.add.at(head_count, (hi, hj), 1)

# candidate: strong floor, minimal headroom clutter
score = floor_count.copy()
score[head_count > 5] = 0
score[floor_count < 50] = 0
best = np.unravel_index(np.argmax(score), score.shape)
px = wx.min() + (best[0] + 0.5) * cell
pz = wz.min() + (best[1] + 0.5) * cell
print("standing spot (world): x=%.2f z=%.2f floorY=%.2f" % (px, pz, floor_guess))
print("floor_count=%d head_count=%d" % (floor_count[best], head_count[best]))

# also find the overall densest region center for context
print("room center approx: x=%.1f z=%.1f" % (wx.mean(), wz.mean()))
