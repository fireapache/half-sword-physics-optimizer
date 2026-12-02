"""Contact attribution by elimination: in a fresh fight, measure manifolds, make a component group ignore all
channels (collresp), measure again. usage: python elim_test.py <substring> [<substring> ...]  (one fight each)"""
import subprocess
import sys
import time

sys.path.insert(0, "tools")
import screen_state
from ab_test import start_fight, to_setup
from bench_run import command

PY = sys.executable
for group in sys.argv[1:]:
	to_setup()
	if not start_fight():
		print(group, "fight did not start", screen_state.state())
		continue
	command(f"bench start el_{group}_before")
	time.sleep(12)
	command("bench stop")
	for ch in range(32):
		command(f"collresp {group} {ch} 0")
	time.sleep(1)
	command(f"bench start el_{group}_after")
	time.sleep(12)
	command("bench stop")
	res = []
	for tag in ("before", "after"):
		out = subprocess.run([PY, "tools/counts_between.py", f"el_{group}_{tag}"], capture_output=True, text=True).stdout
		line = [l for l in out.splitlines() if l.startswith("convex")]
		res.append(line[0].split()[-1] if line else "?")
	print(f"{group:22s} manifolds/step before {res[0]:>8s}  after {res[1]:>8s}   state {screen_state.state()}")
