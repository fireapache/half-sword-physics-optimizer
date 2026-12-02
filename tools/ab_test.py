"""A/B test CVar sets in live benchmark fights (paired, alternating windows), surviving player deaths.

usage: python ab_test.py <label> --a "name=value;..." --b "name=value;..." [--pairs 5] [--window 4]
       [--setup] [--foes 4] [--exit] [--max-fights 6]
Precondition: game at the jester fight-setup screen. Each window: apply the set, settle 1 s, measure with
'bench start/stop'. A pair is only kept if both windows stayed in gameplay. When the player dies, the
script dismisses the death screen, goes back to Battle Setup and starts a new fight (fresh physics solver).
Leaves the session on the B settings.
"""
import argparse
import csv
import os
import statistics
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


def bench_row(label):
	with open(os.path.join(GAME, "HSPhysOpt_bench.csv")) as f:
		for r in reversed(list(csv.DictReader(f))):
			if r["label"] == label:
				return r
	return None


def to_setup():
	"""From death / results / pause / gameplay back to the fight-setup screen."""
	for _ in range(12):
		st = screen_state.state()
		if st == "fight_setup":
			return True
		run("gamectl.py", "focus")
		if st == "death":
			run("gamectl.py", "click", 640, 612)  # "Perish"
		elif st == "results":
			run("gamectl.py", "click", 640, 358)  # "Battle Setup"
		elif st == "pause":
			run("gamectl.py", "click", 640, 276)  # "Continue"
		elif st == "other":
			# live gameplay (or tavern): pause menu -> Quit -> To Menu, then navigate back to the jester
			pydirectinput.press("esc")
			time.sleep(1.0)
			if screen_state.state() == "pause":
				run("gamectl.py", "click", 640, 390)  # Quit
				time.sleep(1.0)
				run("gamectl.py", "click", 745, 494)  # "To Menu" (NOT "To Desktop" at 545,494)
				time.sleep(8)
		elif st in ("main_menu", "splash"):
			import relaunch
			relaunch.navigate_to_setup()
		time.sleep(3)
	return screen_state.state() == "fight_setup"


def start_fight():
	run("gamectl.py", "focus")
	run("gamectl.py", "click", 948, 557)  # Random Battle
	time.sleep(4)
	t_end = time.time() + 60
	while time.time() < t_end and (screen_state.state() != "other" or screen_state.scores()["dark"] > 0.5):
		time.sleep(1)
	time.sleep(3)
	run("gamectl.py", "focus")
	th = threading.Thread(target=hold_back, args=(4, threading.Event()))
	th.start()
	time.sleep(6)
	th.join()
	return screen_state.state() == "other"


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
	ap.add_argument("--max-fights", type=int, default=6)
	a = ap.parse_args()
	run("gamectl.py", "focus")
	if a.setup:
		run("drag.py", 848, 161, 848 + (a.foes - 1) * 26)
		run("drag.py", 855, 196, 1095)
		run("gamectl.py", "click", 880, 406)
		time.sleep(0.5)
	if screen_state.state() != "fight_setup" and not to_setup():
		sys.exit("not at fight setup: " + screen_state.state())
	command(f"set t.MaxFPS {a.maxfps}")
	pairs = []
	window_index = 0
	fights = 0
	while len(pairs) < a.pairs and fights < a.max_fights:
		fights += 1
		apply(a.a)
		if not start_fight():
			print(f"fight {fights}: did not reach gameplay ({screen_state.state()})")
			to_setup()
			continue
		print(f"fight {fights} started")
		while len(pairs) < a.pairs:
			order = (("A", a.a), ("B", a.b)) if window_index % 2 == 0 else (("B", a.b), ("A", a.a))
			result = {}
			ok = True
			for tag, spec in order:
				apply(spec)
				time.sleep(1.0)
				label = f"{a.label}_{tag}{window_index}"
				command(f"bench start {label}")
				time.sleep(a.window)
				command("bench stop")
				st = screen_state.state()
				if st != "other":
					ok = False
					print(f"  window {label} ended on '{st}' -> pair dropped")
					break
				result[tag] = float(bench_row(label)["avg_fps"])
			window_index += 1
			if not ok:
				break
			pairs.append((result["A"], result["B"]))
			print(f"  pair {len(pairs)}: A {result['A']:6.2f} fps   B {result['B']:6.2f} fps")
		if len(pairs) < a.pairs:
			to_setup()
	shot(f"{a.label}_end.png")
	if not pairs:
		print("no valid pairs")
		return
	fa = [p[0] for p in pairs]
	fb = [p[1] for p in pairs]
	diffs = [b / x - 1.0 for x, b in pairs]
	print(f"{len(pairs)} pairs over {fights} fight(s): A mean {statistics.mean(fa):.2f} fps   B mean {statistics.mean(fb):.2f} fps   "
		f"B vs A {100 * statistics.mean(diffs):+.1f}% (paired, sd {100 * (statistics.stdev(diffs) if len(diffs) > 1 else 0):.1f}%)")
	apply(a.b)
	if a.exit:
		if screen_state.state() == "other":
			run("gamectl.py", "focus")
			pydirectinput.press("esc")
			time.sleep(1.0)
			run("gamectl.py", "click", 640, 390)  # Quit
			time.sleep(1.0)
			run("gamectl.py", "click", 745, 494)  # "To Menu" (NOT "To Desktop" at 545,494)
			time.sleep(10)
		else:
			to_setup()


if __name__ == "__main__":
	main()
