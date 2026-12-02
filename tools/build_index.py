"""Build a reference index of an exe: every rip-relative code reference to a string or to a CVar
backing global, so profiler hot spots can be labelled without symbols.

usage: python build_index.py <exe> <out.json>
Output: {"strings": {rva: text}, "cvar_globals": {rva: name}, "func_refs": {func_rva: [labels...]}}
"""
import json
import re
import sys

import numpy as np

import pe_xref as px

NAME_RE = re.compile(rb"(?:[\x20-\x7e]\x00){6,200}\x00\x00")
ASCII_RE = re.compile(rb"[\x20-\x7e]{8,200}\x00")


def collect_strings(pe, data):
	out = {}
	for s in pe.sections:
		if s.Name.rstrip(b"\0") not in (b".rdata", b".data"):
			continue
		raw = data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
		for m in NAME_RE.finditer(raw):
			if m.start() % 2 == 0:
				out[s.VirtualAddress + m.start()] = m.group()[:-2].decode("utf-16-le")
		for m in ASCII_RE.finditer(raw):
			out.setdefault(s.VirtualAddress + m.start(), m.group()[:-1].decode("ascii"))
	return out


def all_riprel(pe, data, targets_sorted):
	"""Yield (disp_field_rva, target_rva) for every 4-byte window whose rip+4 target is in targets."""
	s, raw = px.text_section(pe, data)
	chunk = 1 << 24
	n = len(raw) - 4
	for start in range(0, n, chunk):
		end = min(n, start + chunk)
		b = raw[start:end + 4].astype(np.int64)
		m = end - start
		disp = b[:m] | (b[1:m + 1] << 8) | (b[2:m + 2] << 16) | (b[3:m + 3] << 24)
		disp = np.where(disp >= 2**31, disp - 2**32, disp)
		pos = np.arange(start, end, dtype=np.int64) + s.VirtualAddress
		tgt = pos + 4 + disp
		hit = np.isin(tgt, targets_sorted, assume_unique=False)
		for k in np.nonzero(hit)[0]:
			yield int(pos[k]), int(tgt[k])


def main():
	pe, data = px.load(sys.argv[1])
	strings = collect_strings(pe, data)
	print("strings", len(strings))
	srvas = np.array(sorted(strings), dtype=np.int64)
	refs = list(all_riprel(pe, data, srvas))
	print("string refs", len(refs))
	func_refs = {}
	cvar_globals = {}
	md_cache = {}
	for disp_rva, tgt in refs:
		fn = px.function_start(pe, disp_rva)
		if not fn:
			continue
		func_refs.setdefault(fn[0], set()).add(strings[tgt])
		name = strings[tgt]
		# CVar registration: lea rdx,[name] then call [rax+0x38..0x60]; ref global in lea r8 just before
		if (name.startswith(("p.", "r.", "t.", "a.", "fx.", "s.")) and name.count(".") >= 1 and " " not in name
				and fn[1] - fn[0] < 0x200):
			key = fn[0]
			if key not in md_cache:
				md_cache[key] = px.disasm(pe, data, fn[0], fn[1] - fn[0])
			base = pe.OPTIONAL_HEADER.ImageBase
			for ins in md_cache[key]:
				if ins.mnemonic == "lea" and ins.op_str.startswith("r8, [rip"):
					for op in ins.operands:
						if op.type == 3 and op.mem.disp:
							g = ins.address - base + ins.size + op.mem.disp
							sec = px.section_of_rva(pe, g)
							if sec and sec.Name.rstrip(b"\0") in (b".data",):
								cvar_globals[g] = name
	print("cvar globals", len(cvar_globals))
	# second pass: functions referencing cvar globals
	grvas = np.array(sorted(cvar_globals), dtype=np.int64)
	for disp_rva, tgt in all_riprel(pe, data, grvas):
		fn = px.function_start(pe, disp_rva)
		if fn:
			func_refs.setdefault(fn[0], set()).add("@" + cvar_globals[tgt])
	out = {
		"strings": {hex(k): v for k, v in strings.items()},
		"cvar_globals": {hex(k): v for k, v in cvar_globals.items()},
		"func_refs": {hex(k): sorted(v)[:40] for k, v in func_refs.items()},
	}
	json.dump(out, open(sys.argv[2], "w"))
	print("functions labelled", len(func_refs))


if __name__ == "__main__":
	main()
