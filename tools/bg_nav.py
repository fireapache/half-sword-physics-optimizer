"""Hands-off navigation through reflection commands (no input, no focus). Used with bg_launch.py.
usage: python bg_nav.py splash|menu_button <name>|instances <Class>"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
from relaunch import GAME


def command(text):
	"""Hands the DLL one command through HSPhysOpt.cmd (the DLL deletes the file once it has read it)."""
	path = os.path.join(GAME, "HSPhysOpt.cmd")
	while os.path.exists(path):
		time.sleep(0.05)
	with open(path, "w") as f:
		f.write(text + chr(10))
	while os.path.exists(path):
		time.sleep(0.05)

LOG = os.path.join(GAME, "HSPhysOpt.log")


def log_size():
	return os.path.getsize(LOG)


def cmd(text, pattern=None, timeout=10.0):
	"""Sends a DLL command; with pattern, waits for a new log line matching it and returns the match."""
	start = log_size()
	command(text)
	if pattern is None:
		return None
	t_end = time.time() + timeout
	while time.time() < t_end:
		with open(LOG, "rb") as f:
			f.seek(start)
			m = re.search(pattern, f.read().decode("utf-8", "replace"))
		if m:
			return m
		time.sleep(0.3)
	return None


def instances(cls):
	m = cmd(f"instances {cls}", rf"INSTANCES {re.escape(cls)} (\d+)")
	return int(m.group(1)) if m else -1


def call(cls, fn):
	m = cmd(f"call {cls} {fn}", r"call: ([^\r\n]*)")
	return bool(m) and m.group(1).endswith("done")


def wait_instance(cls, timeout=90.0):
	t_end = time.time() + timeout
	while time.time() < t_end:
		if instances(cls) > 0:
			return True
		time.sleep(2)
	return False


def splash():
	"""Splash screens -> main menu."""
	wait_instance("UI_StartUpScreen_1_C", 120)
	# Skip each page as soon as it exists (any-key event), until the page with the "I understand" button.
	t_end = time.time() + 60
	page = 1
	while page <= 5 and time.time() < t_end:
		if instances(f"UI_StartUpScreen_{page + 1}_C") > 0:
			page += 1
			continue
		call(f"UI_StartUpScreen_{page}_C", "InpActEvt_AnyKey_K2Node_InputKeyEvent_0")
		time.sleep(0.4)
	for _ in range(10):
		if call("UI_StartUpScreen_6_C", "BndEvt__UI_StartUpScreen_6_Button_0_K2Node_ComponentBoundEvent_1_OnButtonClickedEvent__DelegateSignature"):
			break
		time.sleep(2)
	return wait_instance("UI_Startup_Menu_C", 60)


FREE_MODE = "BndEvt__UI_Startup_Menu_Button_4_K2Node_ComponentBoundEvent_11_OnButtonClickedEvent__DelegateSignature"  # Play Free Mode (Button_3 = Quit)
JESTER = "BndEvt__UI_Hub_Tavern_Button_Jester_K2Node_ComponentBoundEvent_2_OnButtonClickedEvent__DelegateSignature"
START = "BndEvt__UI_Jester_FreeMode_Button_1_K2Node_ComponentBoundEvent_6_OnButtonClickedEvent__DelegateSignature"  # Button = close


def free_setup():
	"""Main menu -> free mode tavern -> jester fight setup open."""
	call("UI_Startup_Menu_C", FREE_MODE)
	if not wait_instance("UI_Hub_Tavern_C", 90):
		return False
	time.sleep(3)
	call("UI_Hub_Tavern_C", JESTER)
	return wait_instance("UI_Jester_FreeMode_C", 15)


def configure(foes=4, tier=6, carnage=1):
	for spec, prop in ((f"i:{foes}", "Free Mode Foes Amount"), (f"b:{tier}", "Free Mode Tier"), (f"b:{carnage}", "Free Mode Carnage")):
		cmd(f"setp GI_Settings_C {spec} {prop}", r"setp: ")


def start_fight(fighters, timeout=90.0):
	call("UI_Jester_FreeMode_C", START)
	t_end = time.time() + timeout
	while time.time() < t_end:
		if instances("Willie_BP_C") >= fighters:
			return True
		time.sleep(2)
	return False


if __name__ == "__main__":
	what = sys.argv[1]
	if what == "splash":
		print("main menu" if splash() else "FAILED to reach main menu")
	elif what == "setup":
		print("setup open" if splash() and free_setup() else "FAILED")
	elif what == "fight":
		configure(int(sys.argv[2]) - 1)
		print("fight" if start_fight(int(sys.argv[2])) else "FAILED")
	elif what == "instances":
		print(instances(sys.argv[2]))
	elif what == "call":
		print(call(sys.argv[2], " ".join(sys.argv[3:])))
