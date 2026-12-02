"""Per-thread CPU sampler for a running process (Windows), grouped by thread description.

usage: python threadprof.py <process name or pid> [--interval 1.0] [--seconds 30] [--top 25] [--csv out.csv]

Prints, per interval, CPU% (of one core) per named thread and per name group, so you can see
whether the game thread, render thread or physics/task workers are the bottleneck.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import re
import sys
import time
from collections import defaultdict

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
TH32CS_SNAPTHREAD = 0x4
TH32CS_SNAPPROCESS = 0x2
THREAD_QUERY_LIMITED_INFORMATION = 0x0800


class THREADENTRY32(ctypes.Structure):
	_fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD),
		("th32OwnerProcessID", wt.DWORD), ("tpBasePri", wt.LONG), ("tpDeltaPri", wt.LONG), ("dwFlags", wt.DWORD)]


class PROCESSENTRY32W(ctypes.Structure):
	_fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
		("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD), ("cntThreads", wt.DWORD),
		("th32ParentProcessID", wt.DWORD), ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD),
		("szExeFile", wt.WCHAR * 260)]


k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.OpenThread.restype = wt.HANDLE
GetThreadDescription = k32.GetThreadDescription
GetThreadDescription.argtypes = [wt.HANDLE, ctypes.POINTER(ctypes.c_void_p)]
LocalFree = k32.LocalFree


def find_pid(name_or_pid):
	if name_or_pid.isdigit():
		return int(name_or_pid)
	snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
	e = PROCESSENTRY32W()
	e.dwSize = ctypes.sizeof(e)
	ok = k32.Process32FirstW(snap, ctypes.byref(e))
	found = None
	while ok:
		if e.szExeFile.lower().startswith(name_or_pid.lower()):
			found = e.th32ProcessID
		ok = k32.Process32NextW(snap, ctypes.byref(e))
	k32.CloseHandle(snap)
	return found


def thread_ids(pid):
	snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
	e = THREADENTRY32()
	e.dwSize = ctypes.sizeof(e)
	out = []
	ok = k32.Thread32First(snap, ctypes.byref(e))
	while ok:
		if e.th32OwnerProcessID == pid:
			out.append(e.th32ThreadID)
		ok = k32.Thread32Next(snap, ctypes.byref(e))
	k32.CloseHandle(snap)
	return out


def thread_info(tid):
	h = k32.OpenThread(THREAD_QUERY_LIMITED_INFORMATION, False, tid)
	if not h:
		return None
	c, x, kt, ut = wt.FILETIME(), wt.FILETIME(), wt.FILETIME(), wt.FILETIME()
	k32.GetThreadTimes(h, ctypes.byref(c), ctypes.byref(x), ctypes.byref(kt), ctypes.byref(ut))
	p = ctypes.c_void_p()
	name = ""
	if GetThreadDescription(h, ctypes.byref(p)) >= 0 and p.value:
		name = ctypes.wstring_at(p.value)
		LocalFree(p)
	k32.CloseHandle(h)
	t = ((kt.dwHighDateTime << 32 | kt.dwLowDateTime) + (ut.dwHighDateTime << 32 | ut.dwLowDateTime)) / 1e7
	return name or f"tid{tid}", t


def group_of(name):
	return re.sub(r"\s*[#(]?\d+\)?$", "", re.sub(r"\d+", "#", name)).strip() or name


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("proc")
	ap.add_argument("--interval", type=float, default=1.0)
	ap.add_argument("--seconds", type=float, default=30)
	ap.add_argument("--top", type=int, default=20)
	ap.add_argument("--csv")
	a = ap.parse_args()
	pid = find_pid(a.proc)
	if not pid:
		sys.exit(f"process {a.proc!r} not found")
	prev = {}
	totals = defaultdict(float)
	names = {}
	csv = open(a.csv, "w") if a.csv else None
	t_end = time.time() + a.seconds
	t_prev = time.perf_counter()
	n = 0
	while time.time() < t_end:
		time.sleep(a.interval)
		now = time.perf_counter()
		dt = now - t_prev
		t_prev = now
		cur = {}
		for tid in thread_ids(pid):
			info = thread_info(tid)
			if info:
				cur[tid] = info
		rows = []
		for tid, (name, t) in cur.items():
			names[tid] = name
			if tid in prev:
				pct = 100.0 * (t - prev[tid][1]) / dt
				rows.append((pct, tid, name))
				totals[tid] += pct
		prev = cur
		if not rows:
			continue
		n += 1
		rows.sort(reverse=True)
		groups = defaultdict(float)
		for pct, tid, name in rows:
			groups[group_of(name)] += pct
		print(f"--- t={n * a.interval:.0f}s  process total {sum(r[0] for r in rows):.0f}% (of one core)")
		print("   " + ", ".join(f"{g}={v:.0f}%" for g, v in sorted(groups.items(), key=lambda kv: -kv[1])[:8]))
		for pct, tid, name in rows[:a.top]:
			if pct >= 1.0:
				print(f"   {pct:6.1f}%  {tid:6d}  {name}")
			if csv:
				csv.write(f"{n},{tid},{name},{pct:.2f}\n")
	if n:
		print("=== average over run")
		avg = sorted(((v / n, names[t]) for t, v in totals.items()), reverse=True)
		for v, name in avg[:a.top]:
			print(f"   {v:6.1f}%  {name}")


if __name__ == "__main__":
	main()
