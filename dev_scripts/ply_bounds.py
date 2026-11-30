import numpy as np, sys

def read_gs_ply(path):
    with open(path, 'rb') as f:
        header = b""
        while b"end_header" not in header:
            header += f.readline()
        props = []
        num = 0
        for line in header.decode(errors='ignore').replace('\r','').split('\n'):
            t = line.split()
            if len(t) >= 3 and t[0] == 'element' and t[1] == 'vertex':
                num = int(t[2])
            if len(t) >= 3 and t[0] == 'property' and t[1] == 'float':
                props.append(t[2])
        dt = np.dtype([(p, '<f4') for p in props])
        data = np.frombuffer(f.read(num * dt.itemsize), dtype=dt, count=num)
        return data

d = read_gs_ply(sys.argv[1])
pos = np.stack([d['x'], d['y'], d['z']], axis=1)
print(f"{sys.argv[1].split('/')[-1]}: n={len(d)}")
print(f"  min: {pos.min(axis=0).round(3)}")
print(f"  max: {pos.max(axis=0).round(3)}")
print(f"  extent: {(pos.max(axis=0)-pos.min(axis=0)).round(3)}")
