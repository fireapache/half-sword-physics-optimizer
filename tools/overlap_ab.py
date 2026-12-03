"""In-fight A/B of GenerateOverlapEvents on matching components (hands-off; needs a running fight).
usage: python overlap_ab.py [match=CM_Armor_] [rounds=2] [seconds=10]"""
import re
import sys
import time

sys.path.insert(0, "tools")
import bg_nav as n

match = sys.argv[1] if len(sys.argv) > 1 else "CM_Armor_"
rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 2
secs = float(sys.argv[3]) if len(sys.argv) > 3 else 10


def window(label, mode):
	n.cmd(f"overlaps {match} {mode}", r"overlaps: [^\r\n]*")
	time.sleep(2)
	start = n.log_size()
	n.cmd(f"bench start {label}")
	time.sleep(secs)
	m = n.cmd("bench stop", r"bench: stopped[^\r\n]*avg ([0-9.]+) fps[^\r\n]*", timeout=15)
	time.sleep(0.5)
	with open(n.LOG, "rb") as f:
		f.seek(start)
		body = f.read().decode("utf-8", "replace")
	sq = re.findall(r"COUNT sq calls=\d+ frames=\d+ per_frame=([0-9.]+) ms_per_frame=([0-9.]+)", body)
	return float(m.group(1)) if m else None, sq


n.cmd("set t.MaxFPS 300", r"t\.MaxFPS")
n.cmd("set r.VSync 0")
n.cmd("count 1cf3720 sq", r"count: ")
print(n.cmd(f"overlaps {match} count", r"overlaps: [^\r\n]*").group(0))
print(n.cmd("overlaps _ count", r"overlaps: [^\r\n]*").group(0))
for r in range(rounds):
	for mode in ("on", "off"):
		fps, sq = window(f"ov_{mode}_{r}", mode)
		print(f"round {r} overlaps {mode:3s}: fps={fps} sq(per_frame, ms)={sq} fighters={n.instances('Willie_BP_C')}", flush=True)
n.cmd(f"overlaps {match} on", r"overlaps: ")
