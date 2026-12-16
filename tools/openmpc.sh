#!/bin/sh
# Fetch the Open MPC addin installer and release tools at one pinned commit of
# open-mpc/mpc-vst-plugins into tmp/openmpc (once per commit). Prints the folder.
#   tools/release/addin/{install.sh,uninstall.sh,addin-lib.sh}  go into every addin zip, unchanged
#   tools/{release_addin.py,catalog_check.py,...}                 package and check the zip
# Bump OPENMPC_REF to take a newer installer (docs/ADDINS.md there: its rules for doing so).
set -eu
REF=${OPENMPC_REF:-df161f830ff7d9e12052d26e245867764d12db48}
OUT=tmp/openmpc/$REF
FILES="tools/release/addin/install.sh tools/release/addin/uninstall.sh tools/release/addin/addin-lib.sh
tools/release_addin.py tools/catalog_check.py tools/deps.py tools/skin_compat.py tools/user_files.py"
if [ ! -f "$OUT/.complete" ]; then
	rm -rf "$OUT"
	for f in $FILES; do
		mkdir -p "$OUT/$(dirname "$f")"
		curl -fsSL "https://raw.githubusercontent.com/open-mpc/mpc-vst-plugins/$REF/$f" -o "$OUT/$f"
	done
	touch "$OUT/.complete"
fi
echo "$OUT"
