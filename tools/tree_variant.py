"""Fresh-fight test of construction-time AABB-tree CVars: set CVars, start a new fight, measure tree-update
ms/frame (needs 'count 1cf80a0 tree' + 'count 1d07fe0 elem' hooked) and fps.
usage: python tree_variant.py "<label>=<name=value;name=value>" ...   (one fight per variant)"""
import re
import sys
import time

sys.path.insert(0, "tools")
import screen_state
from ab_test import apply, start_fight, to_setup
from bench_run import GAME, command

LOG = GAME + r"\HSPhysOpt.log"


def window_counts(label):
	text = open(LOG, encoding="utf-8", errors="replace").read()
	m = re.search(rf"bench: started '{re.escape(label)}'(.*?)bench: stopped '{re.escape(label)}'[^\n]*avg ([0-9.]+) fps", text, re.S)
	if not m:
		return None
	body, fps = m.group(1), float(m.group(2))
	tree = [float(x) for x in re.findall(r"COUNT tree calls=\d+ frames=\d+ per_frame=\S+ ms_per_frame=([0-9.]+)", body)]
	elem = [float(x) for x in re.findall(r"COUNT elem calls=\d+ frames=\d+ per_frame=([0-9.]+)", body)]
	return fps, (sum(tree) / len(tree) if tree else None), (sum(elem) / len(elem) if elem else None)


command("count 1cf80a0 tree")
command("count 1d07fe0 elem")
for spec in sys.argv[1:]:
	label, settings = spec.split("=", 1)
	to_setup()
	apply(settings)
	if not start_fight():
		print(label, "fight did not start:", screen_state.state())
		continue
	command(f"bench start tv_{label}")
	time.sleep(21)
	command("bench stop")
	time.sleep(0.5)
	r = window_counts(f"tv_{label}")
	print(f"{label:14s} {settings:70s} fps={r[0]:6.2f} tree_ms/frame={r[1]} elem/frame={r[2]} state={screen_state.state()}" if r else f"{label} no data")
