"""Run one benchmark fight. Precondition: the game shows the jester fight-setup screen with
default (freshly started) or previously used values.

usage: python bench_run.py <label> [--setup] [--warmup 8] [--seconds 25] [--profile 10] [--maxfps 120]
  --setup     drag sliders to 5 foes / Knight and tick Carnage (use after a game restart)
Afterwards it opens the pause menu and quits to the tavern? No: it waits for the window, then presses
Esc and clicks Quit only if --exit is given. Results: HSPhysOpt_bench.csv / profile csv in the game dir.
"""
import argparse
import os
import subprocess
import sys
import threading
import time

import pydirectinput
from PIL import ImageGrab

import screen_state

HERE = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
GAME = r"F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64"
SHOTS = os.environ.get("BENCH_SHOTS", os.path.join(HERE, "..", "out", "shots"))


def run(*args):
	subprocess.run([PY, os.path.join(HERE, args[0]), *map(str, args[1:])], check=True, capture_output=True)


def command(text):
	path = os.path.join(GAME, "HSPhysOpt.cmd")
	while os.path.exists(path):
		time.sleep(0.05)
	with open(path, "w") as f:
		f.write(text + "\n")
	while os.path.exists(path):
		time.sleep(0.05)


def shot(name, box=None):
	os.makedirs(SHOTS, exist_ok=True)
	img = ImageGrab.grab()
	if box:
		img = img.crop(box)
	img.resize((img.width // 3, img.height // 3)).save(os.path.join(SHOTS, name))


def hold_back(seconds, stop):
	"""Keep the player backing away; small strafes so he does not stick to a wall corner."""
	t_end = time.time() + seconds
	pydirectinput.keyDown("s")
	try:
		while time.time() < t_end and not stop.is_set():
			time.sleep(0.25)
	finally:
		pydirectinput.keyUp("s")


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("label")
	ap.add_argument("--setup", action="store_true")
	ap.add_argument("--foes", type=int, default=4)
	ap.add_argument("--warmup", type=float, default=8)
	ap.add_argument("--seconds", type=float, default=25)
	ap.add_argument("--profile", type=float, default=0)
	ap.add_argument("--maxfps", default="120")
	ap.add_argument("--exit", action="store_true")
	a = ap.parse_args()
	run("gamectl.py", "focus")
	if a.setup:
		run("drag.py", 848, 161, 848 + (a.foes - 1) * 26)  # N foes
		run("drag.py", 855, 196, 1095)  # Knight
		run("gamectl.py", "click", 880, 406)  # Carnage
		time.sleep(0.5)
	shot(f"{a.label}_setup.png", (2200, 330, 3500, 1550))
	command(f"set t.MaxFPS {a.maxfps}")
	if screen_state.state() != "fight_setup":
		sys.exit("not at fight setup: " + screen_state.state())
	run("gamectl.py", "click", 948, 557)  # Random Battle
	time.sleep(4)
	t_end = time.time() + 60
	while time.time() < t_end and (screen_state.state() != "other" or screen_state.scores()["dark"] > 0.5):
		time.sleep(1)
	time.sleep(3)
	if screen_state.state() != "other":
		sys.exit("arena did not load: " + screen_state.state())
	run("gamectl.py", "focus")
	stop = threading.Event()
	th = threading.Thread(target=hold_back, args=(4, stop))
	th.start()
	time.sleep(a.warmup)
	th.join()
	command(f"bench start {a.label}")
	if a.profile:
		command(f"profile start {int(a.profile)}")
	states = []
	t_end = time.time() + a.seconds
	while time.time() < t_end:
		time.sleep(min(2.0, max(0.0, t_end - time.time())))
		states.append(screen_state.state())
	shot(f"{a.label}_mid.png")
	command("bench stop")
	bad = [x for x in states if x != "other"]
	if bad:
		print(f"WARNING {a.label}: non-gameplay screens during bench: {bad} -> result INVALID")
	shot(f"{a.label}_end.png")
	if a.exit:
		run("gamectl.py", "focus")
		pydirectinput.press("esc")
		time.sleep(1.0)
		run("gamectl.py", "click", 640, 390)  # Quit
		time.sleep(1.0)
		run("gamectl.py", "click", 745, 494)  # "To Menu" (NOT "To Desktop" at 545,494)
		time.sleep(10)
	print("done", a.label)


if __name__ == "__main__":
	main()
