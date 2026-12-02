"""Live-memory helpers for the running PhysOpt game (ReadProcessMemory), incl. FName decoding."""
import ctypes
import ctypes.wintypes as wt
import re
import struct
import sys

sys.path.insert(0, __file__.rsplit("\\", 1)[0] if "\\" in __file__ else ".")
import threadprof as tp

LOG = r"F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64\HSPhysOpt.log"
k = ctypes.WinDLL("kernel32", use_last_error=True)
k.OpenProcess.restype = wt.HANDLE


class Proc:
	def __init__(self):
		log = open(LOG, encoding="utf-8", errors="replace").read()
		self.base = int(re.search(r"host module base ([0-9A-Fa-f]+)", log).group(1), 16)
		self.h = k.OpenProcess(0x0410, False, tp.find_pid("HalfSwordUE5-Win64-Shipping-PhysOpt"))
		self.pool = self.base + 0x8b1a940

	def read(self, addr, n):
		buf = ctypes.create_string_buffer(n)
		got = ctypes.c_size_t()
		if not k.ReadProcessMemory(self.h, ctypes.c_void_p(addr), buf, n, ctypes.byref(got)):
			return None
		return buf.raw

	def q(self, addr):
		b = self.read(addr, 8)
		return struct.unpack("<Q", b)[0] if b else None

	def d(self, addr):
		b = self.read(addr, 4)
		return struct.unpack("<I", b)[0] if b else None

	def fname(self, idx):
		block = self.q(self.pool + 0x10 + 8 * (idx >> 16))
		if not block:
			return None
		entry = block + (idx & 0xFFFF) * 2
		h = self.read(entry, 2)
		if not h:
			return None
		h = struct.unpack("<H", h)[0]
		wide, ln = h & 1, h >> 6
		if ln == 0 or ln > 1024:
			return None
		raw = self.read(entry + 2, ln * (2 if wide else 1))
		try:
			return raw.decode("utf-16-le" if wide else "latin-1")
		except Exception:
			return None
