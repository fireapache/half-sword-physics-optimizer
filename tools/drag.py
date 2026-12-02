"""Drag in the game window: python drag.py x0 y x1   (coords in 1280x720 reference)"""
import ctypes, sys, time
import pydirectinput
ctypes.windll.user32.SetProcessDPIAware()
sx = ctypes.windll.user32.GetSystemMetrics(0) / 1280
x0, y, x1 = (float(v) for v in sys.argv[1:4])
pydirectinput.moveTo(int(x0 * sx), int(y * sx)); time.sleep(0.2)
pydirectinput.mouseDown(); time.sleep(0.15)
for k in range(1, 11):
	pydirectinput.moveTo(int((x0 + (x1 - x0) * k / 10) * sx), int(y * sx)); time.sleep(0.03)
time.sleep(0.1); pydirectinput.mouseUp(); time.sleep(0.3)
