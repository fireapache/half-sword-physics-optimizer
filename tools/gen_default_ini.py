"""Regenerates the kDefaultIni literal in hsphysopt/config.cpp from profiles/HSPhysOpt.ini.

usage: python gen_default_ini.py
"""
import os
import re

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ini = open(os.path.join(root, "profiles", "HSPhysOpt.ini"), newline="").read().replace("\r\n", "\n").rstrip("\n").split("\n")
bs = chr(92)
lines = []
for line in ini:
	escaped = line.replace(bs, bs + bs).replace('"', bs + '"')
	lines.append('\t\t"' + escaped + bs + "r" + bs + 'n"')
literal = "\n".join(lines) + ";"

path = os.path.join(root, "hsphysopt", "config.cpp")
text = open(path, newline="").read()
pattern = re.compile(r"(const char\* const kDefaultIni =\n)(.*?);\n", re.S)
match = pattern.search(text)
assert match, "kDefaultIni not found"
text = text[:match.start(2)] + literal + "\n" + text[match.end():]
open(path, "w", newline="").write(text)
print("kDefaultIni regenerated:", len(lines), "lines")
