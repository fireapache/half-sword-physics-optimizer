"""Hands-off monitored fight. Precondition: the game runs (bg_launch.py) at the jester setup (bg_nav.py setup),
or a fight is already running (then --restart).
usage: python weapon_run.py --type N [--foes 4] [--tier 6] [--seconds 60] [--restart] [--out file.csv]"""
import argparse
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
import bg_nav

CSV = os.path.join(bg_nav.GAME, "HSPhysOpt_weapons.csv")


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--type", type=int, required=True)
	ap.add_argument("--foes", type=int, default=4)
	ap.add_argument("--tier", type=int, default=6)
	ap.add_argument("--seconds", type=float, default=60)
	ap.add_argument("--restart", action="store_true")
	ap.add_argument("--out")
	a = ap.parse_args()
	bg_nav.configure(a.foes, a.tier, 1)
	bg_nav.cmd(f"setp GI_Settings_C b:{a.type} Free Mode Opponents Weapons Type", r"setp: ")
	if a.restart:
		bg_nav.cmd("exec RestartLevel", r"exec: ")
		time.sleep(8)
		ok = False
		t_end = time.time() + 120
		while time.time() < t_end and not ok:
			ok = bg_nav.instances("Willie_BP_C") >= a.foes + 1
			time.sleep(2)
	else:
		ok = bg_nav.start_fight(a.foes + 1)
	if not ok:
		sys.exit("fight did not start")
	bg_nav.cmd("weapmon start run", r"weapmon: started")
	time.sleep(a.seconds)
	bg_nav.cmd("weapmon stop", r"weapmon: stopped")
	if a.out:
		shutil.copy2(CSV, a.out)
	print("captured", os.path.getsize(CSV), "bytes")


if __name__ == "__main__":
	main()
