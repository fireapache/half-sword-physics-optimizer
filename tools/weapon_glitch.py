"""Finds weapon physics glitches in a weapmon capture.
usage: python weapon_glitch.py <csv>...
Only weapons that a fighter held at some point are judged (props on tables and racks are ignored).
STUCK  : pose exactly constant for STUCK_SECONDS or more while the body reports a speed above STUCK_SPEED
         (the pose is not following the simulation).
FREEZE : not held, pose exactly constant for FREEZE_SECONDS or more, origin more than AIR_HEIGHT above the floor.
FLY    : speed above FLY_SPEED, a per-frame jump above JUMP while not held, or far from every fighter / high up."""
import collections
import math
import sys

from weapon_held import load

SETTLE = 3.0            # s after capture start that are ignored (spawn teleports)
FLY_SPEED = 4000.0      # cm/s
JUMP = 300.0            # cm between two frames
FAR = 2500.0            # cm from the nearest fighter
HIGH = 500.0            # cm above the floor
STUCK_SECONDS = 0.25
STUCK_SPEED = 150.0     # cm/s
FREEZE_SECONDS = 1.0
STATIC_POS = 0.02       # cm per frame
STATIC_ROT = 0.02       # degrees per frame
AIR_HEIGHT = 40.0       # cm: origin of a weapon lying on the floor is lower than this


def angle_delta(a, b):
	return abs((a - b + 180.0) % 360.0 - 180.0)


def analyze(path, verbose=False):
	rows = load(path)
	frames = collections.defaultdict(list)
	series = collections.defaultdict(list)
	for r in rows:
		f = int(r["frame"])
		rec = (f, float(r["ms"]), float(r["x"]), float(r["y"]), float(r["z"]), float(r["pitch"]), float(r["yaw"]), float(r["roll"]),
			float(r["vx"]), float(r["vy"]), float(r["vz"]), int(r["holder"]), int(r["simulating"]), float(r["length"]), r["class"])
		if r["class"] == "Willie_BP_C":
			frames[f].append(rec)
		else:
			series[r["id"]].append(rec)
	first = min(frames)
	floor_z = min(p[4] for p in frames[first]) - 95.0  # capsule centre of a standing fighter is ~90 cm up
	events = []
	for wid, s in series.items():
		length = s[-1][13]
		if length <= 0:
			continue  # fists
		name = f"{wid} {s[-1][14].replace('ModularWeaponBP_', '')} len {length:.0f}"
		static_start = None
		was_held = False
		for i in range(1, len(s)):
			a, b = s[i - 1], s[i]
			held = b[11] >= 0
			was_held = was_held or held
			if b[0] != a[0] + 1:
				static_start = None
				continue
			f, ms = b[0], b[1]
			if not was_held or ms < SETTLE * 1000.0:
				continue
			step = math.dist(a[2:5], b[2:5])
			speed = math.sqrt(b[8] ** 2 + b[9] ** 2 + b[10] ** 2)
			near = min((math.dist(b[2:5], p[2:5]) for p in frames.get(f, [])), default=0.0)
			height = b[4] - floor_z
			if speed > FLY_SPEED or (step > JUMP and not held) or near > FAR or height > HIGH:
				events.append(("FLY", ms, name, f"speed {speed:.0f} step {step:.0f} nearest {near:.0f} height {height:.0f} held {held}"))
			rot = max(angle_delta(a[5], b[5]), angle_delta(a[6], b[6]), angle_delta(a[7], b[7]))
			if not (step < STATIC_POS and rot < STATIC_ROT):
				static_start = None
				continue
			if static_start is None:
				static_start = i
				stuck_speed = 0.0
			stuck_speed = max(stuck_speed, speed) if speed > STUCK_SPEED else stuck_speed
			window = s[static_start + 1:i + 1]
			fast = sum(math.sqrt(q[8] ** 2 + q[9] ** 2 + q[10] ** 2) > STUCK_SPEED for q in window) >= 0.7 * len(window)
			duration = (ms - s[static_start][1]) / 1000.0
			if fast and duration >= STUCK_SECONDS:
				events.append(("STUCK", s[static_start][1], name, f"pose static {duration:.2f}s, speed up to {stuck_speed:.0f}, held {held}"))
			elif not held and duration >= FREEZE_SECONDS and height > AIR_HEIGHT:
				events.append(("FREEZE", s[static_start][1], name, f"static {duration:.1f}s height {height:.0f} pitch {b[5]:.0f} simulating {b[12]} speed {speed:.0f}"))
	# merge consecutive events of the same kind/weapon into episodes
	episodes = []
	for kind, ms, name, text in sorted(events, key=lambda e: (e[2], e[0], e[1])):
		if episodes and episodes[-1][0] == kind and episodes[-1][2] == name and ms - episodes[-1][4] < 1500:
			episodes[-1][4] = ms
			episodes[-1][3] = text
			episodes[-1][5] += 1
		else:
			episodes.append([kind, ms, name, text, ms, 1])
	seconds = float(rows[-1]["ms"]) / 1000.0
	counts = collections.Counter(e[0] for e in episodes)
	stuck_time = sum((e[4] - e[1]) / 1000.0 + STUCK_SECONDS for e in episodes if e[0] == "STUCK")
	print(f"{path}: {seconds:.0f} s, STUCK {counts['STUCK']} ({stuck_time:.1f} s), FREEZE {counts['FREEZE']}, FLY {counts['FLY']}")
	if verbose:
		for kind, ms, name, text, last, count in sorted(episodes, key=lambda e: e[1]):
			print(f"  {kind:6} t={ms / 1000:6.1f}s  {name}: {text}")
	return counts


if __name__ == "__main__":
	for path in [a for a in sys.argv[1:] if not a.startswith("--")]:
		analyze(path, "--verbose" in sys.argv)
