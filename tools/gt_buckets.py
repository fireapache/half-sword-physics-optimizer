"""Game-thread ms/frame per bucket from a profile stacks csv: python gt_buckets.py <stacks.csv> <frame_ms>"""
import csv
import sys
from collections import defaultdict

BUCKETS = {
	"blueprint_vm": "14a4950",
	"physics_scene_push": "1f85030",
	"component_moves": "3bd53c0",
	"tick_group_wait_root": "1138da0",
}
rows = list(csv.reader(open(sys.argv[1])))[1:]
frame_ms = float(sys.argv[2])
gt = [r for r in rows if r[1] == "GameThread"]
total = sum(int(r[0]) for r in gt)
busy = 0
acc = defaultdict(int)
for r in gt:
	n = int(r[0])
	frames = r[2].split(";")
	is_wait = frames[0].startswith(("ntdll", "KERNELBASE", "win32u"))
	if not is_wait:
		busy += n
	for name, rva in BUCKETS.items():
		if any(f == rva or f.lstrip("0") == rva for f in frames) and not is_wait:
			acc[name] += n
print(f"GT samples {total}, busy {100 * busy / total:.1f}% -> {frame_ms * busy / total:.1f} ms/frame busy of {frame_ms:.1f}")
for name in BUCKETS:
	print(f"  {name:22s} {frame_ms * acc[name] / total:6.2f} ms/frame")
