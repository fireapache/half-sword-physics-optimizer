"""Hands-off launch: deploys the DLL, runs the game in a small off-screen window (no clicks, no focus),
waits for the DLL. usage: python bg_launch.py [--no-deploy] [--extra "<cmdline>"]"""
import argparse
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
from relaunch import GAME, HERE, wait_log

DEFAULT_EXTRA = "-windowed -ResX=1280 -ResY=720 -WinX=2700 -WinY=100"
EXE = "HalfSwordUE5-Win64-Shipping-PhysOpt.exe"


def set_ini(key, value, section="General"):
	path = os.path.join(GAME, "HSPhysOpt.ini")
	lines = open(path, encoding="utf-8").read().splitlines()
	cur = None
	found = False
	header = None
	for i, line in enumerate(lines):
		s = line.strip()
		if s.startswith("[") and s.endswith("]"):
			cur = s[1:-1]
			header = i if cur == section else header
		elif cur == section and s.split("=", 1)[0].strip() == key:
			lines[i] = f"{key}={value}"
			found = True
	if not found and header is not None:
		lines.insert(header + 1, f"{key}={value}")
	open(path, "w", encoding="utf-8").write("\n".join(lines) + "\n")


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--no-deploy", action="store_true")
	ap.add_argument("--extra", default=DEFAULT_EXTRA)
	a = ap.parse_args()
	subprocess.run(["taskkill", "/IM", EXE, "/F"], capture_output=True)
	time.sleep(3)
	if not a.no_deploy:
		shutil.copy2(os.path.join(HERE, "..", "build", "HSPhysOpt.dll"), os.path.join(GAME, "HSPhysOpt.dll"))
	set_ini("ExtraCommandLine", a.extra)
	for name in os.listdir(GAME):
		if name.startswith("HSPhysOpt") and name.endswith(".log"):
			os.remove(os.path.join(GAME, name))
	si = subprocess.STARTUPINFO()
	si.dwFlags = subprocess.STARTF_USESHOWWINDOW
	si.wShowWindow = 4  # SW_SHOWNOACTIVATE
	subprocess.Popen([os.path.join(GAME, EXE)], cwd=GAME, creationflags=0x00000008, startupinfo=si)
	if not wait_log("frametime: hook installed", 120):
		sys.exit("DLL did not report the Present hook within 120 s")
	print("running (background window)")


if __name__ == "__main__":
	main()
