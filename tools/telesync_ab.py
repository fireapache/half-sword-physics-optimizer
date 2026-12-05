"""In-fight frame-rate A/B of the teleport sync (hands-off; needs a running polearm fight, no weapmon).
Alternates `telesync on` / `telesync off` windows and, with --stock, a stock window (p.AsyncPhysicsBlockMode 0).
usage: python telesync_ab.py [--rounds 4] [--seconds 10] [--stock]"""
import argparse
import statistics
import sys
import time

sys.path.insert(0, "tools")
import bg_nav as n

ap = argparse.ArgumentParser()
ap.add_argument("--rounds", type=int, default=4)
ap.add_argument("--seconds", type=float, default=10)
ap.add_argument("--stock", action="store_true")
a = ap.parse_args()


def window(label):
	time.sleep(1.5)
	n.cmd(f"bench start {label}")
	time.sleep(a.seconds)
	m = n.cmd("bench stop", r"bench: stopped[^\r\n]*avg ([0-9.]+) fps[^\r\n]*", timeout=15)
	return float(m.group(1)) if m else None


n.cmd("set t.MaxFPS 300", r"t\.MaxFPS")
n.cmd("set r.VSync 0")
results = {"on": [], "off": [], "stock": []}
for r in range(a.rounds):
	for mode in ("on", "off") + (("stock",) if a.stock else ()):
		if mode == "stock":
			n.cmd("telesync off", r"telesync: ")
			n.cmd("set p.AsyncPhysicsBlockMode 0", r"AsyncPhysicsBlockMode")
		else:
			n.cmd("set p.AsyncPhysicsBlockMode 2", r"AsyncPhysicsBlockMode")
			n.cmd(f"telesync {mode}", r"telesync: ")
		fps = window(f"ts_{mode}_{r}")
		results[mode].append(fps)
		print(f"round {r} {mode:5}: {fps} fps, fighters {n.instances('Willie_BP_C')}", flush=True)
n.cmd("set p.AsyncPhysicsBlockMode 2", r"AsyncPhysicsBlockMode")
n.cmd("telesync on", r"telesync: ")
for mode, values in results.items():
	values = [v for v in values if v]
	if values:
		print(f"{mode:5}: mean {statistics.mean(values):.1f} fps over {len(values)} windows")
