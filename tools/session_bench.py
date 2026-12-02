"""Benchmark one configuration over several fresh fights (one window per fight).

usage: python session_bench.py <label> [--fights 3] [--seconds 15] [--foes 4] [--setup]
Precondition: game at the jester fight-setup screen. Prints fps per fight and the mean.
"""
import argparse
import statistics
import sys
import time

import screen_state
from ab_test import bench_row, start_fight, to_setup
from bench_run import command, run


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("label")
	ap.add_argument("--fights", type=int, default=3)
	ap.add_argument("--seconds", type=float, default=15)
	ap.add_argument("--foes", type=int, default=4)
	ap.add_argument("--setup", action="store_true")
	ap.add_argument("--tier", choices=["knight", "beggar"], default="knight")
	ap.add_argument("--max-attempts", type=int, default=8)
	a = ap.parse_args()
	run("gamectl.py", "focus")
	if a.setup:
		run("drag.py", 848, 161, 848 + (a.foes - 1) * 26)
		if a.tier == "knight":
			run("drag.py", 855, 196, 1095)
		else:
			run("gamectl.py", "click", 852, 196)  # track click moves the knob to Beggar
		run("gamectl.py", "click", 880, 406)
		time.sleep(0.5)
	if screen_state.state() != "fight_setup" and not to_setup():
		sys.exit("not at fight setup: " + screen_state.state())
	command("set t.MaxFPS 120")
	results = []
	attempts = 0
	while len(results) < a.fights and attempts < a.max_attempts:
		attempts += 1
		if not start_fight():
			to_setup()
			continue
		label = f"{a.label}_f{len(results)}"
		command(f"bench start {label}")
		time.sleep(a.seconds)
		command("bench stop")
		st = screen_state.state()
		row = bench_row(label)
		if st == "other":
			results.append((float(row["avg_fps"]), float(row["p99_ms"]), float(row["low1pct_fps"])))
			print(f"  fight {len(results)}: {results[-1][0]:6.2f} fps  p99 {results[-1][1]:6.1f} ms  1% low {results[-1][2]:5.1f} fps")
		else:
			print(f"  attempt {attempts}: ended on '{st}' -> dropped")
		to_setup()
	if results:
		print(f"{a.label}: {len(results)} fights, mean {statistics.mean(r[0] for r in results):.2f} fps, "
			f"mean p99 {statistics.mean(r[1] for r in results):.1f} ms, mean 1% low {statistics.mean(r[2] for r in results):.1f} fps")


if __name__ == "__main__":
	main()
