#!/bin/sh
# usage: scan_types.sh <value>...   (game must be in a fight or at the jester setup: first value starts the fight)
first=1
for v in "$@"; do
	if [ $first = 1 ]; then python tools/weapon_run.py --type $v --seconds 6 --out out/weapons/type$v.csv >/dev/null; first=0
	else python tools/weapon_run.py --type $v --seconds 6 --restart --out out/weapons/type$v.csv >/dev/null; fi
	echo "type $v: $(python tools/weapon_held.py out/weapons/type$v.csv)"
done
