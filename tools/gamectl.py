"""Drive the game window: focus, click, keys, screenshots.

python gamectl.py focus
python gamectl.py shot <out.png>                 (game window must be focused; saves full-res + prints size)
python gamectl.py click <x> <y> [--ref WxH]      (coords in a reference resolution, default 1280x720)
python gamectl.py key <name> [count]
python gamectl.py move <x> <y> [--ref WxH]
"""
import ctypes
import ctypes.wintypes as wt
import sys
import time

import pydirectinput
from PIL import ImageGrab

pydirectinput.PAUSE = 0.05
u32 = ctypes.WinDLL("user32", use_last_error=True)
u32.SetProcessDPIAware()


def find_window():
	found = []

	@ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
	def cb(hwnd, _):
		buf = ctypes.create_unicode_buffer(256)
		u32.GetClassNameW(hwnd, buf, 256)
		if buf.value == "UnrealWindow" and u32.IsWindowVisible(hwnd):
			found.append(hwnd)
		return True

	u32.EnumWindows(cb, 0)
	return found[0] if found else None


def focus():
	hwnd = find_window()
	if not hwnd:
		sys.exit("game window not found")
	u32.ShowWindow(hwnd, 9)
	# Alt tap lets SetForegroundWindow succeed from a background process
	u32.keybd_event(0x12, 0, 0, 0)
	u32.SetForegroundWindow(hwnd)
	u32.keybd_event(0x12, 0, 2, 0)
	time.sleep(0.5)
	return hwnd


def screen_size():
	return u32.GetSystemMetrics(0), u32.GetSystemMetrics(1)


def scale(x, y, ref):
	rw, rh = ref
	sw, sh = screen_size()
	return int(x * sw / rw), int(y * sh / rh)


def main():
	cmd = sys.argv[1]
	ref = (1280, 720)
	if "--ref" in sys.argv:
		i = sys.argv.index("--ref")
		ref = tuple(int(v) for v in sys.argv[i + 1].split("x"))
		del sys.argv[i:i + 2]
	if cmd == "focus":
		print("hwnd", focus(), "screen", screen_size())
	elif cmd == "shot":
		img = ImageGrab.grab(all_screens=False)
		img.resize((1280, int(img.height * 1280 / img.width))).save(sys.argv[2])
		print("saved", sys.argv[2], "screen", img.size)
	elif cmd in ("click", "move"):
		x, y = scale(int(sys.argv[2]), int(sys.argv[3]), ref)
		pydirectinput.moveTo(x, y)
		time.sleep(0.15)
		if cmd == "click":
			pydirectinput.click()
		print(cmd, x, y)
	elif cmd == "key":
		n = int(sys.argv[3]) if len(sys.argv) > 3 else 1
		for _ in range(n):
			pydirectinput.press(sys.argv[2])
			time.sleep(0.15)
		print("key", sys.argv[2], n)


if __name__ == "__main__":
	main()
