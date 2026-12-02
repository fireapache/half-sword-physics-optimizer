"""Label an HSPhysOpt profile CSV with the exe reference index.

usage: python analyze_profile.py <profile.csv> <index.json> [--group GameThread] [--top 40] [--by inclusive|exclusive]
"""
import argparse
import csv
import json
from collections import defaultdict


def label(refs, maxlen=110):
	if not refs:
		return ""
	cv = [r[1:] for r in refs if r.startswith("@")]
	st = [r for r in refs if not r.startswith("@")]
	parts = []
	if cv:
		parts.append("cvars:" + ",".join(cv[:4]))
	if st:
		parts.append("str:" + " | ".join(s[:40] for s in st[:3]))
	text = "  ".join(parts)
	return text[:maxlen]


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("profile")
	ap.add_argument("index")
	ap.add_argument("--group")
	ap.add_argument("--top", type=int, default=40)
	ap.add_argument("--by", default="exclusive")
	a = ap.parse_args()
	idx = json.load(open(a.index))
	refs = idx["func_refs"]
	rows = list(csv.DictReader(open(a.profile)))
	totals = defaultdict(int)
	for r in rows:
		totals[r["group"]] += int(r["exclusive"])
	groups = [a.group] if a.group else sorted(totals, key=lambda g: -totals[g])
	for g in groups:
		gr = [r for r in rows if r["group"] == g]
		if not gr:
			continue
		tot = max(1, totals[g])
		gr.sort(key=lambda r: -int(r[a.by]))
		print(f"=== {g}: {tot} samples (by {a.by})")
		for r in gr[:a.top]:
			rva = r["func_rva"].lower()
			if not rva.startswith("0x"):
				rva = hex(int(rva, 16))
			mod = r["module"]
			lab = label(refs.get(rva)) if mod.lower().startswith("halfsword") else ""
			print(f"  {100 * int(r['exclusive']) / tot:5.1f}% ex {100 * int(r['inclusive']) / tot:5.1f}% in  {mod[:22]:22s} {rva:>10s}  {lab}")


if __name__ == "__main__":
	main()
