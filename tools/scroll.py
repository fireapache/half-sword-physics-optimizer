"""Mouse-wheel at a point: python scroll.py x y notches   (1280x720 ref; negative = down)"""
import ctypes, sys, time
import pydirectinput
u = ctypes.windll.user32
u.SetProcessDPIAware()
sx = u.GetSystemMetrics(0) / 1280
pydirectinput.moveTo(int(float(sys.argv[1]) * sx), int(float(sys.argv[2]) * sx))
time.sleep(0.1)
n = int(sys.argv[3])
for _ in range(abs(n)):
	u.mouse_event(0x0800, 0, 0, 120 if n > 0 else -120, 0)
	time.sleep(0.05)
