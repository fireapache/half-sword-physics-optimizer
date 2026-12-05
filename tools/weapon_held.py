"""Prints the weapons held during a weapmon capture (class, length). usage: python weapon_held.py <csv>"""
import csv
import sys


def load(path):
	enc = "utf-16" if open(path, "rb").read(2) in (b"\xff\xfe", b"\xfe\xff") else "utf-8"
	return [r for r in csv.DictReader(open(path, encoding=enc, errors="replace")) if r["class"] != "CALL"]


def load_calls(path):
	"""(ms, frame, weapon id, function, component) rows written by the call tracing."""
	out = []
	for line in open(path, encoding="utf-8", errors="replace"):
		parts = line.rstrip("\n").split(",")
		if len(parts) == 6 and parts[3] == "CALL":
			out.append((float(parts[0]), int(parts[1]), parts[2], parts[4], parts[5]))
	return out


if __name__ == "__main__":
	rows = load(sys.argv[1])
	held = {}
	for r in rows:
		if r["class"] != "Willie_BP_C" and r["holder"] != "-1":
			held[r["id"]] = (r["class"].replace("ModularWeaponBP_", ""), float(r["length"]))
	print(len(rows), "rows,", rows[-1]["frame"], "frames,", round(float(rows[-1]["ms"]) / 1000, 1), "s; held:", sorted(held.values(), key=lambda v: -v[1]))
