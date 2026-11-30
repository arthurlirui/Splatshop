"""Load room + human sequence and set up transforms. Prints node ids."""
import sys, time, json
from rpc import rpc

# 1. room (z-up -> y-up: rotate -90 deg around X)
r = rpc("scene.splats.load_file", {"path": "E:/GSData/lv2-right/point_cloud.ply"})
room_id = r["data"]["id"]
print("room node:", room_id, "count:", r["data"]["count"])
r = rpc("motion.set_transform", {"id": room_id, "rotation": [0.7071068, -0.7071068, 0, 0]})
print("room rotate:", r["ok"])

# 2. human sequence
r = rpc("scene.splats_sequence.load", {"path": "E:/Code/RTGaussianPC/demo_output/models", "name": "person"})
seq_id = r["data"]["id"]
print("sequence node:", seq_id, "frames:", r["data"]["frames"])

json.dump({"room": room_id, "seq": seq_id}, open("node_ids.json", "w"))
print("saved node_ids.json")
