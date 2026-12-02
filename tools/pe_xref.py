"""Find RIP-relative code references to strings in a PE and disassemble around them.

usage: python pe_xref.py <exe> <string> [--ascii] [--before N] [--after N] [--max M]
"""
import argparse
import sys

import capstone
import numpy as np
import pefile


def load(path):
	pe = pefile.PE(path, fast_load=True)
	data = open(path, "rb").read()
	return pe, data


def section_of_rva(pe, rva):
	for s in pe.sections:
		if s.VirtualAddress <= rva < s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData):
			return s
	return None


def find_string_rvas(pe, data, text, wide=True):
	needle = (text.encode("utf-16-le") + b"\0\0") if wide else (text.encode() + b"\0")
	out = []
	for s in pe.sections:
		raw = data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
		i = raw.find(needle)
		while i != -1:
			# require preceding terminator so we match whole strings
			ok = i == 0 or (raw[i - 2:i] == b"\0\0" if wide else raw[i - 1:i] == b"\0")
			if ok:
				out.append(s.VirtualAddress + i)
			i = raw.find(needle, i + 1)
	return out


_text_cache = {}


def text_section(pe, data):
	if "t" not in _text_cache:
		s = [s for s in pe.sections if s.Name.rstrip(b"\0") == b".text"][0]
		raw = np.frombuffer(data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData], dtype=np.uint8)
		_text_cache["t"] = (s, raw)
	return _text_cache["t"]


def find_riprel_refs(pe, data, target_rva):
	"""Return RVAs of the disp32 fields whose rip-relative target == target_rva (disp at i, next ip = i+4+k)."""
	s, raw = text_section(pe, data)
	n = len(raw) - 4
	disp = raw[:n].astype(np.int64) | (raw[1:n + 1].astype(np.int64) << 8) | (raw[2:n + 2].astype(np.int64) << 16) | (raw[3:n + 3].astype(np.int64) << 24)
	disp = np.where(disp >= 2**31, disp - 2**32, disp)
	pos = np.arange(n, dtype=np.int64) + s.VirtualAddress
	hits = []
	for tail in (4, 5, 8):  # bytes after disp field start to end of instr (disp32 then 0/1/4-byte imm)
		m = np.nonzero(pos + tail + disp == target_rva)[0]
		hits.extend(int(pos[k]) for k in m if tail == 4)
		if tail != 4:
			hits.extend(int(pos[k]) for k in m)
	return sorted(set(hits))


def disasm(pe, data, start_rva, size):
	s = section_of_rva(pe, start_rva)
	off = s.PointerToRawData + (start_rva - s.VirtualAddress)
	md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
	md.detail = True
	base = pe.OPTIONAL_HEADER.ImageBase
	return list(md.disasm(data[off:off + size], base + start_rva))


def function_start(pe, rva):
	"""Use .pdata (RUNTIME_FUNCTION) to find the function containing rva."""
	if "pdata" not in _text_cache:
		d = pe.OPTIONAL_HEADER.DATA_DIRECTORY[3]
		s = section_of_rva(pe, d.VirtualAddress)
		raw = pe.__data__[s.PointerToRawData + d.VirtualAddress - s.VirtualAddress:][:d.Size]
		arr = np.frombuffer(bytes(raw), dtype=np.uint32).reshape(-1, 3)
		_text_cache["pdata"] = arr
	arr = _text_cache["pdata"]
	k = np.searchsorted(arr[:, 0], rva, side="right") - 1
	if k >= 0 and arr[k, 0] <= rva < arr[k, 1]:
		return int(arr[k, 0]), int(arr[k, 1])
	return None


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("exe")
	ap.add_argument("string")
	ap.add_argument("--ascii", action="store_true")
	ap.add_argument("--before", type=int, default=48)
	ap.add_argument("--after", type=int, default=96)
	ap.add_argument("--max", type=int, default=4)
	a = ap.parse_args()
	pe, data = load(a.exe)
	base = pe.OPTIONAL_HEADER.ImageBase
	srvas = find_string_rvas(pe, data, a.string, wide=not a.ascii)
	print(f"string {a.string!r} at RVAs {[hex(r) for r in srvas]}")
	for sr in srvas:
		refs = find_riprel_refs(pe, data, sr)
		print(f"  {len(refs)} code refs")
		for r in refs[:a.max]:
			fn = function_start(pe, r)
			print(f"  ref disp@{hex(r)} func={tuple(hex(x) for x in fn) if fn else None}")
			st = max(fn[0], r - a.before) if fn else r - a.before
			# resync: disassemble from function start if close, else from st (may misalign)
			if fn and r - fn[0] < 4096:
				ins = disasm(pe, data, fn[0], (r - fn[0]) + a.after)
				ins = [i for i in ins if i.address >= base + r - a.before]
			else:
				ins = disasm(pe, data, st, a.before + a.after)
			for i in ins:
				mark = " <==" if i.address <= base + r < i.address + i.size else ""
				print(f"    {i.address - base:#010x}: {i.mnemonic} {i.op_str}{mark}")


if __name__ == "__main__":
	main()


def primary_function(pe, rva):
	"""Function containing rva, following UNW_FLAG_CHAININFO to the primary (hookable) function entry."""
	fn = function_start(pe, rva)
	if not fn:
		return None
	begin, end = fn
	arr = _text_cache["pdata"]
	for _ in range(16):
		k = int(np.searchsorted(arr[:, 0], begin, side="right") - 1)
		unwind = int(arr[k, 2])
		s = section_of_rva(pe, unwind)
		off = s.PointerToRawData + unwind - s.VirtualAddress
		raw = pe.__data__
		flags = raw[off] >> 3
		count = raw[off + 2]
		if not flags & 0x4:
			return begin, end
		chain = off + 4 + ((count + 1) & ~1) * 2
		begin = int.from_bytes(raw[chain:chain + 4], "little")
		end = int.from_bytes(raw[chain + 4:chain + 8], "little")
	return begin, end
