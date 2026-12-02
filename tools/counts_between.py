"""Sum COUNT lines logged while a bench label was running: python counts_between.py <label>"""
import re
import sys
from collections import defaultdict

LOG = r"F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64\HSPhysOpt.log"
label = sys.argv[1]
inside = False
calls = defaultdict(int)
ms = defaultdict(float)
for line in open(LOG, encoding="utf-8", errors="replace"):
	if f"bench: started '{label}'" in line:
		inside = True
	elif f"bench: stopped '{label}'" in line:
		inside = False
	elif inside:
		m = re.search(r"COUNT (\S+) calls=(\d+) frames=\d+ per_frame=\S+ ms_per_frame=(\S+)", line)
		f = re.search(r"FPS frames=(\d+)", line)
		if m:
			calls[m.group(1)] += int(m.group(2))
		if f:
			calls["_frames"] += int(f.group(1))
steps = calls.get("evo") or calls.get("step") or 0
for k, v in sorted(calls.items()):
	print(f"{k:18s} {v:10d}" + (f"   per step {v / steps:9.1f}" if steps and not k.startswith("_") else ""))
