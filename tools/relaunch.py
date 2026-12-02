"""Kill the PhysOpt game, deploy build/HSPhysOpt.dll, relaunch, and navigate to the jester fight setup.

usage: python relaunch.py [--no-deploy] [--exe HalfSwordUE5-Win64-Shipping-PhysOpt.exe]
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

import screen_state

HERE = os.path.dirname(os.path.abspath(__file__))
GAME = r"F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64"
PY = sys.executable


def ctl(*args):
	subprocess.run([PY, os.path.join(HERE, "gamectl.py"), *map(str, args)], check=True, capture_output=True)


def wait_log(text, timeout):
	log = os.path.join(GAME, "HSPhysOpt.log")
	t_end = time.time() + timeout
	while time.time() < t_end:
		try:
			if text in open(log, encoding="utf-8", errors="replace").read():
				return True
		except OSError:
			pass
		time.sleep(0.5)
	return False


def wait_state(want, timeout, poll=1.0):
	t_end = time.time() + timeout
	while time.time() < t_end:
		st = screen_state.state()
		if st in want:
			return st
		time.sleep(poll)
	return None


def navigate_to_setup():
	"""From splash / main menu / tavern to the jester fight setup, waiting for each screen."""
	t_end = time.time() + 90
	while True:
		try:
			ctl("focus")
			break
		except subprocess.CalledProcessError:
			if time.time() > t_end:
				raise
			time.sleep(2)
	st = wait_state({"splash", "main_menu", "fight_setup"}, 180)
	for _ in range(6):
		if st != "splash":
			break
		time.sleep(1)
		ctl("focus")
		ctl("click", 640, 595)  # "I understand"
		st = wait_state({"main_menu"}, 6) or "splash"
	if st == "main_menu":
		time.sleep(1)
		ctl("click", 648, 213)  # Play Free Mode
		time.sleep(5)
		# tavern: wait for the level to fade in (not mostly dark), then click the jester
		t_end = time.time() + 90
		while time.time() < t_end and screen_state.scores()["dark"] > 0.5:
			time.sleep(1)
		time.sleep(3)
		for _ in range(5):
			ctl("focus")
			ctl("click", 815, 290)
			if wait_state({"fight_setup"}, 6):
				break
	if wait_state({"fight_setup"}, 5) is None:
		sys.exit("could not reach fight setup (state=%s)" % screen_state.state())


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--no-deploy", action="store_true")
	ap.add_argument("--navigate-only", action="store_true")
	ap.add_argument("--exe", default="HalfSwordUE5-Win64-Shipping-PhysOpt.exe")
	a = ap.parse_args()
	if a.navigate_only:
		navigate_to_setup()
		print("at fight setup")
		return
	subprocess.run(["taskkill", "/IM", a.exe, "/F"], capture_output=True)
	time.sleep(3)
	if not a.no_deploy:
		shutil.copy2(os.path.join(HERE, "..", "build", "HSPhysOpt.dll"), os.path.join(GAME, "HSPhysOpt.dll"))
	for name in os.listdir(GAME):
		if name.startswith("HSPhysOpt") and name.endswith(".log"):
			os.remove(os.path.join(GAME, name))
	subprocess.Popen([os.path.join(GAME, a.exe)], cwd=GAME, creationflags=0x00000008)  # DETACHED_PROCESS
	if not wait_log("frametime: hook installed", 120):
		sys.exit("DLL did not report the Present hook within 120 s")
	navigate_to_setup()
	print("at fight setup")


if __name__ == "__main__":
	main()
