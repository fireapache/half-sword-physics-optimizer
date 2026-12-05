"""Hands-off reproduction test for the polearm freeze/fly glitch.
Launches the game off-screen, runs N polearm fights (Free Mode, 4 foes, weapons type Polearms), records every
weapon with the DLL's weapmon and counts glitches (see weapon_glitch.py).
usage: python polearm_test.py [--config physopt|stock] [--fights 3] [--seconds 90] [--label name] [--set Key=Value ...]
  stock   = AsyncInFlightSteps=0 and p.AsyncPhysicsBlockMode=0 (the game's own physics stepping)
  physopt = AsyncInFlightSteps=8 and p.AsyncPhysicsBlockMode=2
  --set   = extra [General] ini keys for this run"""
import argparse
import collections
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
import bg_launch
import bg_nav
import weapon_glitch

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "out", "weapons")
POLEARMS = 7  # GI_Settings_C "Free Mode Opponents Weapons Type": 5 one-handed, 6 two-handed, 7 polearms
CONFIGS = {
	"stock": [("General", "AsyncInFlightSteps", "0"), ("CVars", "p.AsyncPhysicsBlockMode", "0")],
	"physopt": [("General", "AsyncInFlightSteps", "8"), ("CVars", "p.AsyncPhysicsBlockMode", "2")],
}


def run(*args):
	subprocess.run([sys.executable, os.path.join(HERE, args[0]), *args[1:]], check=True)


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--config", choices=sorted(CONFIGS), default="physopt")
	ap.add_argument("--fights", type=int, default=3)
	ap.add_argument("--seconds", type=int, default=90)
	ap.add_argument("--label")
	ap.add_argument("--type", type=int, default=POLEARMS, help="opponents weapons type (0 random, 5 one-handed, 6 two-handed, 7 polearms)")
	ap.add_argument("--set", action="append", default=[])
	ap.add_argument("--keep-running", action="store_true")
	a = ap.parse_args()
	label = a.label or a.config
	os.makedirs(OUT, exist_ok=True)
	subprocess.run(["taskkill", "/IM", bg_launch.EXE, "/F"], capture_output=True)
	time.sleep(3)
	for section, key, value in CONFIGS[a.config]:
		bg_launch.set_ini(key, value, section)
	for item in a.set:
		key, value = item.split("=", 1)
		bg_launch.set_ini(key, value)
	total = collections.Counter()
	try:
		run("bg_launch.py")
		run("bg_nav.py", "setup")
		for i in range(a.fights):
			path = os.path.join(OUT, f"{label}_{i + 1}.csv")
			run("weapon_run.py", "--type", str(a.type), "--seconds", str(a.seconds), "--out", path, *(["--restart"] if i else []))
			total += weapon_glitch.analyze(path, True)
	finally:
		for section, key, value in CONFIGS["physopt"]:
			bg_launch.set_ini(key, value, section)
		if not a.keep_running:
			subprocess.run(["taskkill", "/IM", bg_launch.EXE, "/F"], capture_output=True)
			bg_launch.set_ini("ExtraCommandLine", "")
	print(f"TOTAL {label}: {a.fights} fights x {a.seconds} s: STUCK {total['STUCK']}, FREEZE {total['FREEZE']}, FLY {total['FLY']}")
	return 1 if sum(total.values()) else 0


if __name__ == "__main__":
	sys.exit(main())
