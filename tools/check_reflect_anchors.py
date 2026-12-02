"""Offline check of the reflect.cpp anchor recipes against the game exe (read-only).

usage: python check_reflect_anchors.py [exe]
Mirrors reflect.cpp: Pe_FindFunctionByString (first rip-relative lea of the UTF-16 string, primary
.pdata entry), E8 callers scan, last `48 8D 0D` lea before the call.
"""
import struct
import sys

import numpy as np
import pefile

EXE = r"F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe"
EXPECT = {"GUObjectArray": 0x8BFD230, "FNamePool": 0x8B1A940}


class Image:
	def __init__(self, path):
		self.pe = pefile.PE(path, fast_load=True)
		self.data = open(path, "rb").read()
		self.sections = list(self.pe.sections)
		pd = self.pe.OPTIONAL_HEADER.DATA_DIRECTORY[3]
		raw = self.pe.get_data(pd.VirtualAddress, pd.Size)
		self.pdata = np.frombuffer(raw, dtype=np.uint32).reshape(-1, 3)

	def sec_bytes(self, s):
		return self.data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]

	def exec_sections(self):
		return [s for s in self.sections if s.Characteristics & 0x20000000 and not s.Characteristics & 0x02000000]

	def read(self, rva, n):
		for s in self.sections:
			if s.VirtualAddress <= rva < s.VirtualAddress + s.SizeOfRawData:
				o = s.PointerToRawData + rva - s.VirtualAddress
				return self.data[o:o + n]
		return b""

	def find_string(self, text, wide=True):
		needle = text.encode("utf-16-le") if wide else text.encode()
		nul = b"\0\0" if wide else b"\0"
		step = 2 if wide else 1
		for s in self.sections:
			if s.Characteristics & 0x02000000 or not s.Characteristics & 0x40000000:
				continue
			raw = self.sec_bytes(s)
			i = raw.find(needle, step)
			while i != -1:
				if i % step == 0 and raw[i - step:i] == nul and raw[i + len(needle):i + len(needle) + step] == nul:
					return s.VirtualAddress + i
				i = raw.find(needle, i + 1)
		return 0

	def riprel_leas(self, target):
		"""RVAs of `lea r64,[rip+x]` (48/4C 8D modrm&C7==05) whose target == target, address order per section."""
		out = []
		for s in self.exec_sections():
			raw = np.frombuffer(self.sec_bytes(s), dtype=np.uint8)
			n = len(raw) - 7
			cand = np.nonzero(((raw[:n] == 0x48) | (raw[:n] == 0x4C)) & (raw[1:n + 1] == 0x8D) & ((raw[2:n + 2] & 0xC7) == 0x05))[0]
			for i in cand:
				d = struct.unpack_from("<i", raw, int(i) + 3)[0]
				if s.VirtualAddress + int(i) + 7 + d == target:
					out.append(s.VirtualAddress + int(i))
		return out

	def function_at(self, rva):
		idx = np.searchsorted(self.pdata[:, 0], rva, side="right") - 1
		if idx < 0 or rva >= self.pdata[idx, 1]:
			return None
		return idx

	def primary_function(self, rva):
		idx = self.function_at(rva)
		for _ in range(16):
			if idx is None:
				return 0
			unwind = self.pe.get_data(int(self.pdata[idx, 2]), 4)
			if not (unwind[0] >> 3) & 4:
				return int(self.pdata[idx, 0])
			codes = unwind[2]
			chain = self.pe.get_data(int(self.pdata[idx, 2]) + 4 + ((codes + 1) & ~1) * 2, 12)
			begin = struct.unpack("<I", chain[:4])[0]
			idx = self.function_at(begin)
		return 0

	def function_by_string(self, text, wide=True):
		s = self.find_string(text, wide)
		if not s:
			return 0
		for lea in self.riprel_leas(s):
			f = self.primary_function(lea)
			if f:
				return f
		return 0

	def callers(self, fn):
		"""RVAs of `E8 rel32` instructions targeting fn."""
		out = []
		for s in self.exec_sections():
			raw = np.frombuffer(self.sec_bytes(s), dtype=np.uint8)
			n = len(raw) - 5
			idx = np.nonzero(raw[:n] == 0xE8)[0]
			if len(idx) == 0:
				continue
			rel = (raw[idx + 1].astype(np.int64) | (raw[idx + 2].astype(np.int64) << 8)
				| (raw[idx + 3].astype(np.int64) << 16) | (raw[idx + 4].astype(np.int64) << 24))
			rel = np.where(rel >= 2**31, rel - 2**32, rel)
			hit = np.nonzero(s.VirtualAddress + idx + 5 + rel == fn)[0]
			out.extend(int(s.VirtualAddress + idx[h]) for h in hit)
		return out

	def lea_before(self, call_rva, window, last=True):
		code = self.read(call_rva - window, window)
		found = [i for i in range(len(code) - 6) if code[i:i + 3] == b"\x48\x8d\x0d"]
		if not found:
			return 0
		i = found[-1] if last else found[0]
		d = struct.unpack_from("<i", code, i + 3)[0]
		return call_rva - window + i + 7 + d


def main():
	img = Image(sys.argv[1] if len(sys.argv) > 1 else EXE)
	results = {}

	fn = img.function_by_string("Max UObject count is invalid. It must be a number that is greater than 0.")
	callers = img.callers(fn)
	print(f"AllocateObjectPool fn=0x{fn:x} callers={[hex(c) for c in callers]}")
	if len(callers) == 1:
		results["GUObjectArray"] = img.lea_before(callers[0], 0x20, last=True)

	fn = img.function_by_string("ByteProperty", wide=False)
	callers = img.callers(fn)
	print(f"FNamePool ctor fn=0x{fn:x} callers={len(callers)}")
	targets = set()
	for c in callers:
		t = img.lea_before(c, 0x10, last=True)
		if t:
			targets.add(t)
	print("  lea targets:", [hex(t) for t in sorted(targets)])
	if len(targets) == 1:
		results["FNamePool"] = next(iter(targets))

	ok = True
	for name, want in EXPECT.items():
		got = results.get(name, 0)
		print(f"{name}: 0x{got:x} (expected 0x{want:x}) {'OK' if got == want else 'MISMATCH'}")
		ok = ok and got == want
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
