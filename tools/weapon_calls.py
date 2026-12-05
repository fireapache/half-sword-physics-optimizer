"""Blueprint calls on one weapon around a time window, and per-function totals inside vs outside stuck windows.
usage: python weapon_calls.py <csv> <weapon id> <t0> <t1>"""
import collections
import sys

from weapon_held import load_calls

path, wid, t0, t1 = sys.argv[1], sys.argv[2], float(sys.argv[3]) * 1000, float(sys.argv[4]) * 1000
calls = [c for c in load_calls(path) if c[2] == wid]
inside = collections.Counter((c[3], c[4]) for c in calls if t0 <= c[0] <= t1)
frames_in = len({c[1] for c in calls if t0 <= c[0] <= t1})
before = collections.Counter((c[3], c[4]) for c in calls if t0 - (t1 - t0) - 2000 <= c[0] < t0 - 2000)
print(f"weapon {wid}: {len(calls)} calls total; window {t0 / 1000:.1f}..{t1 / 1000:.1f}s has calls in {frames_in} frames")
for key in sorted(set(inside) | set(before), key=lambda k: -inside[k]):
	print(f"  {key[0]:38} {key[1][:28]:28} in window {inside[key]:5}   same-length window 2 s earlier {before[key]:5}")
