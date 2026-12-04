#!/usr/bin/env python3
"""Create HalfSwordUE5-Win64-Shipping-PhysOpt.exe: a copy of the game exe with
one extra import descriptor (HSPhysOpt.dll!HSPhysOpt_Anchor) in a new .hsimp section.

Manual PE patching (pefile for parsing/verification only). The source is never modified.
"""
import argparse
import datetime
import hashlib
import json
import os
import shutil
import struct
import sys
import tempfile
from array import array

import pefile

VERSION = "1.0"
DLL_NAME = b"HSPhysOpt.dll"
SYMBOL = b"HSPhysOpt_Anchor"
SECTION_NAME = b".hsimp"
SECTION_CHARS = 0xC0000040  # INITIALIZED_DATA | MEM_READ | MEM_WRITE
HDR_SIZE = 40
DESC_SIZE = 20
DIR_IMPORT, DIR_SECURITY, DIR_BOUND = 1, 4, 11
FORCE_INTEGRITY = 0x0080
DEFAULT_EXE = r"HalfswordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe"


class PatchError(Exception):
	pass


def align(value, alignment):
	return (value + alignment - 1) // alignment * alignment


def sha256_of(path_or_bytes):
	h = hashlib.sha256()
	if isinstance(path_or_bytes, (bytes, bytearray, memoryview)):
		h.update(path_or_bytes)
	else:
		with open(path_or_bytes, "rb") as f:
			while chunk := f.read(8 << 20):
				h.update(chunk)
	return h.hexdigest()


class Layout:
	"""Offsets inside the PE headers (all file offsets)."""

	def __init__(self, data):
		if data[:2] != b"MZ":
			raise PatchError("not a PE file (no MZ)")
		self.lfanew = struct.unpack_from("<I", data, 0x3C)[0]
		if data[self.lfanew:self.lfanew + 4] != b"PE\0\0":
			raise PatchError("PE signature missing")
		self.fh = self.lfanew + 4
		self.nsec, = struct.unpack_from("<H", data, self.fh + 2)
		self.opt_size, = struct.unpack_from("<H", data, self.fh + 16)
		self.opt = self.fh + 20
		magic, = struct.unpack_from("<H", data, self.opt)
		if magic == 0x20B:
			self.ptr = 8
			self.dirs = self.opt + 112
		elif magic == 0x10B:
			self.ptr = 4
			self.dirs = self.opt + 96
		else:
			raise PatchError("unknown optional header magic 0x%x" % magic)
		self.sections = self.fh + 20 + self.opt_size
		self.sec_align, self.file_align = struct.unpack_from("<II", data, self.opt + 32)
		self.size_of_headers, = struct.unpack_from("<I", data, self.opt + 60)
		self.num_dirs, = struct.unpack_from("<I", data, self.dirs - 4)

	def get_dir(self, data, idx):
		if idx >= self.num_dirs:
			return 0, 0
		return struct.unpack_from("<II", data, self.dirs + idx * 8)

	def set_dir(self, data, idx, rva, size):
		struct.pack_into("<II", data, self.dirs + idx * 8, rva, size)

	def read_sections(self, data):
		out = []
		for i in range(self.nsec):
			o = self.sections + i * HDR_SIZE
			name = bytes(data[o:o + 8]).rstrip(b"\0")
			vsize, va, rsize, rptr = struct.unpack_from("<IIII", data, o + 8)
			out.append({"name": name, "vsize": vsize, "va": va, "rsize": rsize, "rptr": rptr})
		return out


def rva_to_off(secs, rva):
	for s in secs:
		if s["va"] <= rva < s["va"] + max(s["vsize"], s["rsize"]):
			return s["rptr"] + rva - s["va"]
	raise PatchError("RVA 0x%x not inside any section" % rva)


def check_header_room(data, lay, secs):
	new_hdr_end = lay.sections + (lay.nsec + 1) * HDR_SIZE
	first_raw = min(s["rptr"] for s in secs if s["rsize"])
	limit = min(first_raw, lay.size_of_headers)
	if new_hdr_end > limit:
		raise PatchError("no room for another section header (need end 0x%x, limit 0x%x)"
				% (new_hdr_end, limit))
	slot = data[lay.sections + lay.nsec * HDR_SIZE:new_hdr_end]
	if any(slot):
		raise PatchError("section header slot is not zero; refusing to overwrite")


def analyze_tail(data, lay, secs):
	"""Return (raw_end, cert_info). Fails on non-certificate overlay."""
	raw_end = max(s["rptr"] + s["rsize"] for s in secs)
	cert_off, cert_size = lay.get_dir(data, DIR_SECURITY)
	cert = None
	if cert_off and cert_size:
		if cert_off < raw_end:
			raise PatchError("certificate offset 0x%x lies inside section data" % cert_off)
		if any(data[raw_end:cert_off]):
			raise PatchError("non-zero overlay data before the certificate table")
		if any(data[cert_off + cert_size:]):
			raise PatchError("non-zero overlay data after the certificate table")
		cert = {"offset": cert_off, "size": cert_size}
	elif any(data[raw_end:]):
		raise PatchError("non-certificate overlay of %d bytes after last section; not handled"
				% (len(data) - raw_end))
	return raw_end, cert


def read_descriptors(data, lay, secs):
	rva, size = lay.get_dir(data, DIR_IMPORT)
	if not rva:
		raise PatchError("source has no import directory")
	off = rva_to_off(secs, rva)
	descs = []
	while True:
		d = bytes(data[off:off + DESC_SIZE])
		if len(d) < DESC_SIZE:
			raise PatchError("import table runs off the end of the file")
		if not any(d):
			break
		descs.append(d)
		off += DESC_SIZE
	return descs


def build_section(descs, va, lay):
	"""Return (.hsimp content for a section placed at RVA va, import array size)."""
	n = len(descs) + 2
	psz = lay.ptr
	arr_size = n * DESC_SIZE
	ilt_off = align(arr_size, 8)
	iat_off = ilt_off + 2 * psz
	hint_off = iat_off + 2 * psz
	name_off = hint_off + align(2 + len(SYMBOL) + 1, 2)
	total = name_off + len(DLL_NAME) + 1
	buf = bytearray(total)
	for i, d in enumerate(descs):
		buf[i * DESC_SIZE:(i + 1) * DESC_SIZE] = d
	new_desc = struct.pack("<IIIII", va + ilt_off, 0, 0, va + name_off, va + iat_off)
	buf[len(descs) * DESC_SIZE:(len(descs) + 1) * DESC_SIZE] = new_desc
	fmt = "<Q" if psz == 8 else "<I"
	struct.pack_into(fmt, buf, ilt_off, va + hint_off)
	struct.pack_into(fmt, buf, iat_off, va + hint_off)
	buf[hint_off:hint_off + 2] = b"\0\0"
	buf[hint_off + 2:hint_off + 2 + len(SYMBOL)] = SYMBOL
	buf[name_off:name_off + len(DLL_NAME)] = DLL_NAME
	return bytes(buf), n * DESC_SIZE


def pe_checksum(data, lay):
	"""Standard PE checksum (16-bit word sum with carry folding + file length)."""
	if sys.byteorder != "little":
		raise PatchError("checksum code assumes a little-endian host")
	buf = bytearray(data)
	cs = lay.opt + 64
	buf[cs:cs + 4] = b"\0\0\0\0"
	if len(buf) % 2:
		buf.append(0)
	words = array("H")
	words.frombytes(bytes(buf))
	total = sum(words)
	total = (total & 0xFFFFFFFF) + (total >> 32)
	total = (total & 0xFFFF) + (total >> 16)
	total = (total & 0xFFFF) + (total >> 16)
	return (total + len(data)) & 0xFFFFFFFF


def patch(src_path):
	"""Return (new_bytes, info). Does not touch the source."""
	with open(src_path, "rb") as f:
		data = bytearray(f.read())
	lay = Layout(data)
	secs = lay.read_sections(data)
	check_header_room(data, lay, secs)
	raw_end, cert = analyze_tail(data, lay, secs)
	descs = read_descriptors(data, lay, secs)

	last_end = max(s["va"] + max(s["vsize"], s["rsize"]) for s in secs)
	new_va = align(last_end, lay.sec_align)
	new_raw = align(raw_end, lay.file_align)
	content, imp_size = build_section(descs, new_va, lay)
	raw_size = align(len(content), lay.file_align)
	virt_size = len(content)

	hdr = lay.sections + lay.nsec * HDR_SIZE
	data[hdr:hdr + HDR_SIZE] = struct.pack("<8sIIIIIIHHI", SECTION_NAME.ljust(8, b"\0"),
			virt_size, new_va, raw_size, new_raw, 0, 0, 0, 0, SECTION_CHARS)
	struct.pack_into("<H", data, lay.fh + 2, lay.nsec + 1)
	soi, = struct.unpack_from("<I", data, lay.opt + 8)
	struct.pack_into("<I", data, lay.opt + 8, soi + raw_size)
	struct.pack_into("<I", data, lay.opt + 56, align(new_va + virt_size, lay.sec_align))
	lay.set_dir(data, DIR_IMPORT, new_va, imp_size)
	if lay.get_dir(data, DIR_BOUND) != (0, 0):
		lay.set_dir(data, DIR_BOUND, 0, 0)
	lay.set_dir(data, DIR_SECURITY, 0, 0)
	dllchar, = struct.unpack_from("<H", data, lay.opt + 70)
	cleared = bool(dllchar & FORCE_INTEGRITY)
	struct.pack_into("<H", data, lay.opt + 70, dllchar & ~FORCE_INTEGRITY)

	# truncate cert/overlay, pad, append section
	del data[raw_end:]
	data.extend(b"\0" * (new_raw - raw_end))
	data.extend(content)
	data.extend(b"\0" * (raw_size - len(content)))
	struct.pack_into("<I", data, lay.opt + 64, pe_checksum(data, lay))

	info = {"added_section": {"name": SECTION_NAME.decode(), "rva": new_va, "virtual_size": virt_size,
			"raw_offset": new_raw, "raw_size": raw_size},
		"original_import_descriptors": len(descs),
		"certificate_present": cert is not None, "certificate": cert,
		"force_integrity_cleared": cleared,
		"header_room_ok": True}
	return data, info


def import_table(pe):
	out = []
	for entry in pe.DIRECTORY_ENTRY_IMPORT:
		funcs = [(i.name.decode() if i.name else None, i.ordinal if not i.name else None)
				for i in entry.imports]
		out.append((entry.dll.decode().lower(), funcs))
	return out


def load_imports(path):
	pe = pefile.PE(path, fast_load=True)
	try:
		pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
		return import_table(pe), pe.OPTIONAL_HEADER.CheckSum, pe.generate_checksum()
	finally:
		pe.close()


def section_hashes(path):
	pe = pefile.PE(path, fast_load=True)
	try:
		return [(s.Name.rstrip(b"\0").decode(errors="replace"), s.SizeOfRawData,
				hashlib.sha256(s.get_data()).hexdigest()) for s in pe.sections]
	finally:
		pe.close()


def verify(out_path, src_path=None):
	"""Fail loudly (PatchError) if the output does not match expectations."""
	print("verify: parsing", out_path)
	out_imps, stored_cs, calc_cs = load_imports(out_path)
	names = [d for d, _ in out_imps]
	if names[-1] != DLL_NAME.decode().lower():
		raise PatchError("last import is %s, expected HSPhysOpt.dll" % names[-1])
	if out_imps[-1][1] != [(SYMBOL.decode(), None)]:
		raise PatchError("HSPhysOpt.dll imports wrong: %r" % (out_imps[-1][1],))
	if stored_cs != calc_cs:
		raise PatchError("checksum mismatch: stored 0x%x vs computed 0x%x" % (stored_cs, calc_cs))
	print("verify: %d imports, last = HSPhysOpt.dll!HSPhysOpt_Anchor; checksum 0x%08x OK"
			% (len(out_imps), stored_cs))
	out_secs = section_hashes(out_path)
	if out_secs[-1][0] != SECTION_NAME.decode():
		raise PatchError("last section is %s, expected .hsimp" % out_secs[-1][0])
	if src_path is None:
		print("verify: (no source given, skipped original comparison)")
		return
	src_imps, _, _ = load_imports(src_path)
	if out_imps[:-1] != src_imps:
		raise PatchError("original imports differ from the source")
	print("verify: all %d original DLL imports identical (%d functions)"
			% (len(src_imps), sum(len(f) for _, f in src_imps)))
	src_secs = section_hashes(src_path)
	if out_secs[:-1] != src_secs:
		raise PatchError("original section bytes differ from the source")
	print("verify: all %d original sections byte-identical" % len(src_secs))


def write_atomic(data, dest):
	fd, tmp = tempfile.mkstemp(dir=os.path.dirname(dest), suffix=".tmp")
	try:
		with os.fdopen(fd, "wb") as f:
			f.write(data)
		os.replace(tmp, dest)
	except BaseException:
		if os.path.exists(tmp):
			os.remove(tmp)
		raise


def copy_companions(args, out_dir):
	if args.dll:
		if os.path.isfile(args.dll):
			shutil.copyfile(args.dll, os.path.join(out_dir, "HSPhysOpt.dll"))
			print("copied", args.dll, "-> HSPhysOpt.dll")
		else:
			print("note: --dll %s does not exist yet, not copied" % args.dll)
	if args.ini:
		target = os.path.join(out_dir, "HSPhysOpt.ini")
		if os.path.exists(target):
			print("HSPhysOpt.ini already exists, left untouched")
		elif os.path.isfile(args.ini):
			shutil.copyfile(args.ini, target)
			print("copied", args.ini, "-> HSPhysOpt.ini")
		else:
			print("note: --ini %s not found, not copied" % args.ini)


def parse_args():
	p = argparse.ArgumentParser(description="Create a PhysOpt-importing copy of the Half Sword exe.")
	p.add_argument("--game-dir", help='the "Half Sword" folder (or give --exe)')
	p.add_argument("--exe", help="the game exe to patch (default: <game-dir>\\" + DEFAULT_EXE + ")")
	p.add_argument("--dll", help="HSPhysOpt.dll to copy next to the output exe")
	p.add_argument("--ini", help="default HSPhysOpt.ini (copied only if none exists)")
	p.add_argument("--out-name", default="HalfSwordUE5-Win64-Shipping-PhysOpt.exe")
	p.add_argument("--out-dir", help="default: the source exe's own folder")
	p.add_argument("--dry-run", action="store_true", help="analyze only, write nothing")
	p.add_argument("--verify-only", metavar="EXE", help="run the checks on an existing output")
	p.add_argument("--source", help="source exe for --verify-only (enables the original comparison)")
	return p.parse_args()


def run(args):
	if args.verify_only:
		verify(args.verify_only, args.source)
		return
	if not args.exe and not args.game_dir:
		raise PatchError("--exe or --game-dir is required")
	src = os.path.abspath(args.exe) if args.exe else os.path.join(args.game_dir, DEFAULT_EXE)
	if not os.path.isfile(src):
		raise PatchError("source exe not found: " + src)
	out_dir = args.out_dir or os.path.dirname(src)
	dest = os.path.join(out_dir, args.out_name)
	if os.path.abspath(dest) == os.path.abspath(src):
		raise PatchError("output would overwrite the source")
	print("source:", src)
	data, info = patch(src)
	sec = info["added_section"]
	print("added %s rva=0x%x size=0x%x raw=0x%x; cert=%s; descriptors %d -> %d"
			% (sec["name"], sec["rva"], sec["virtual_size"], sec["raw_offset"],
				info["certificate_present"], info["original_import_descriptors"],
				info["original_import_descriptors"] + 1))
	if args.dry_run:
		print("dry run: nothing written")
		return
	os.makedirs(out_dir, exist_ok=True)
	write_atomic(data, dest)
	out_hash = sha256_of(data)
	del data
	print("wrote", dest)
	verify(dest, src)
	info.update({"source_exe": src, "source_size": os.path.getsize(src), "source_sha256": sha256_of(src),
		"output_exe": dest, "output_size": os.path.getsize(dest), "output_sha256": out_hash,
		"date": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
		"patcher_version": VERSION})
	with open(dest + ".patchinfo.json", "w", newline="") as f:
		json.dump(info, f, indent="\t")
		f.write("\n")
	copy_companions(args, out_dir)


def main():
	try:
		run(parse_args())
	except PatchError as e:
		print("ERROR:", e, file=sys.stderr)
		return 1
	return 0


if __name__ == "__main__":
	sys.exit(main())
