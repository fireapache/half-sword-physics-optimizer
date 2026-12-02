"""Find pointer paths from captured Chaos constraint pointers to owning UObject components (live memory)."""
import re
import sys
from collections import Counter

sys.path.insert(0, "tools")
from memprobe import Proc

p = Proc()
log = open(r"F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64\HSPhysOpt.log", encoding="utf-8", errors="replace").read()
vals = []
for line in log.splitlines():
	if "CAPTURE " in line:
		vals += [int(x, 16) for x in line.split("CAPTURE ", 1)[1].split()]
vals = vals[-512:]


def valid(ptr):
	return ptr is not None and 0x10000 < ptr < 0x7FFFFFFFFFFF and ptr % 8 == 0


cls_cache = {}


def uobject_class(ptr):
	"""Returns the class name if ptr looks like a UObject (class-of-class is 'Class'), else None."""
	cls = p.q(ptr + 0x10)
	if not valid(cls):
		return None
	if cls in cls_cache:
		return cls_cache[cls]
	name = None
	meta = p.q(cls + 0x10)
	if valid(meta):
		mi = p.d(meta + 0x18)
		ci = p.d(cls + 0x18)
		if mi is not None and ci is not None and mi < 0x4000000 and ci < 0x4000000 and p.fname(mi) == "Class":
			name = p.fname(ci)
	cls_cache[cls] = name
	return name


paths = Counter()
examples = {}
for c in vals[:60]:
	frontier = [((), c)]
	for depth in range(3):
		nxt = []
		for path, ptr in frontier:
			block = p.read(ptr, 0x200 if depth == 0 else 0x100)
			if not block:
				continue
			for off in range(0, len(block), 8):
				v = int.from_bytes(block[off:off + 8], "little")
				if not valid(v):
					continue
				np_ = path + (off,)
				cname = uobject_class(v)
				if cname and "Component" in cname:
					paths[np_] += 1
					examples.setdefault(np_, (cname, p.fname(p.d(v + 0x18))))
				elif depth < 2:
					nxt.append((np_, v))
		frontier = nxt[:4000]
for path, n in paths.most_common(12):
	print(n, "path", "->".join(hex(o) for o in path), examples[path])
