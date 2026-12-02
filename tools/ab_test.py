"""A/B test CVar sets inside one live benchmark fight (paired, alternating windows).

usage: python ab_test.py <label> --a "name=value;name=value" --b "name=value;..." [--pairs 5] [--window 4]
       [--setup] [--exit]
Precondition: game at the jester fight-setup screen (like bench_run.py). Each window: apply the set,
settle 1 s, then measure frames via 'bench start/stop'. Prints per-window fps and the paired mean diff.
"""
import argparse
import csv
import os
import statistics
import subprocess
import sys
import threading
import time

import pydirectinput

import screen_state
from bench_run import GAME, command, hold_back, run, shot


def apply(spec):
	for item in filter(None, (x.strip() for x in spec.split(";"))):
		name, value = item.split("=", 1)
		command(f"set {name.strip()} {value.strip()}")


def last_rows(n):
	with open(os.path.join(GAME, "HSPhysOpt_bench.csv")) as f:
		rows = list(csv.DictReader(f))
	return rows[-n:]


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("label")
	ap.add_argument("--a", required=True)
	ap.add_argument("--b", required=True)
	ap.add_argument("--pairs", type=int, default=5)
	ap.add_argument("--window", type=float, default=4)
	ap.add_argument("--setup", action="store_true")
	ap.add_argument("--foes", type=int, default=4)
	ap.add_argument("--exit", action="store_true")
	ap.add_argument("--maxfps", default="120")
	a = ap.parse_args()
	run("gamectl.py", "focus")
	if a.setup:
		run("drag.py", 848, 161, 848 + (a.foes - 1) * 26)
		run("drag.py", 855, 196, 1095)
		run("gamectl.py", "click", 880, 406)
		time.sleep(0.5)
	if screen_state.state() != "fight_setup":
		sys.exit("not at fight setup: " + screen_state.state())
	command(f"set t.MaxFPS {a.maxfps}")
	apply(a.a)
	run("gamectl.py", "click", 948, 557)
	time.sleep(4)
	t_end = time.time() + 60
	while time.time() < t_end and (screen_state.state() != "other" or screen_state.scores()["dark"] > 0.5):
		time.sleep(1)
	time.sleep(3)
	run("gamectl.py", "focus")
	stop = threading.Event()
	th = threading.Thread(target=hold_back, args=(4, stop))
	th.start()
	time.sleep(6)
	th.join()
	order = []
	valid = []
	for i in range(a.pairs):
		for tag, spec in (("A", a.a), ("B", a.b)) if i % 2 == 0 else (("B", a.b), ("A", a.a)):
			apply(spec)
			time.sleep(1.0)
			command(f"bench start {a.label}_{tag}{i}")
			time.sleep(a.window)
			command("bench stop")
			order.append(tag)
			st = screen_state.state()
			valid.append(st == "other")
			if st != "other":
				print(f"WARNING: window {tag}{i} ended on screen '{st}' -> excluded")
	shot(f"{a.label}_end.png")
	rows = last_rows(len(order))
	for r, t, ok in zip(rows, order, valid):
		print(f"  {t} {r['label']:24s} fps={float(r['avg_fps']):6.2f} avg_ms={float(r['avg_ms']):7.2f}{'' if ok else '  (excluded)'}")
	# pair windows by index (A_i with B_i), keep pairs where both windows are valid
	byname = {r["label"]: (float(r["avg_fps"]), ok) for r, ok in zip(rows, valid)}
	fa, fb = [], []
	for i in range(a.pairs):
		ra = byname.get(f"{a.label}_A{i}")
		rb = byname.get(f"{a.label}_B{i}")
		if ra and rb and ra[1] and rb[1]:
			fa.append(ra[0])
			fb.append(rb[0])
	if not fa:
		print("no valid pairs")
		return
	diffs = [b / x - 1.0 for x, b in zip(fa, fb)]
	print(f"A mean {statistics.mean(fa):.2f} fps   B mean {statistics.mean(fb):.2f} fps   "
		f"B vs A {100 * statistics.mean(diffs):+.1f}% (paired, sd {100 * (statistics.stdev(diffs) if len(diffs) > 1 else 0):.1f}%)")
	apply(a.a)
	if a.exit:
		run("gamectl.py", "focus")
		pydirectinput.press("esc")
		time.sleep(1.0)
		run("gamectl.py", "click", 640, 390)  # Quit
		time.sleep(1.0)
		run("gamectl.py", "click", 745, 494)  # "To Menu" (NOT "To Desktop" at 545,494)
		time.sleep(10)


if __name__ == "__main__":
	main()
