#!/bin/sh
# Run a Ghidra script headless against an analysed MPC binary.
#   tools/ghidra/gh.sh import <MPC binary>              once per build: import and analyse (about an hour)
#   tools/ghidra/gh.sh refs   <out> "string" ...        the functions that reference each exact string
#   tools/ghidra/gh.sh decomp <out> <ghidra addr> ...   decompile functions (hex, Ghidra addresses)
# Needs GHIDRA (the Ghidra install folder) and a JDK in JAVA_HOME or on PATH.
# GHIDRA_PROJECT: the project folder (absolute; default ./ghidra-project).
# GHIDRA_PROGRAM: the name of the imported binary, for refs and decomp.
set -eu
: "${GHIDRA:?set GHIDRA to the Ghidra install folder}"
PROJ=${GHIDRA_PROJECT:-$PWD/ghidra-project}
mkdir -p "$PROJ"
HERE=$(cd "$(dirname "$0")" && pwd)
H="$GHIDRA/support/analyzeHeadless"
cmd=${1:-}
[ $# -gt 0 ] && shift
case "$cmd" in
import)
	exec "$H" "$PROJ" mpc -import "$1" -overwrite
	;;
refs | decomp)
	out=$1
	shift
	case "$out" in /*) ;; *) out=$PWD/$out ;; esac
	script=StringRefs.java
	[ "$cmd" = decomp ] && script=Decomp.java
	: "${GHIDRA_PROGRAM:?set GHIDRA_PROGRAM to the imported binary name}"
	"$H" "$PROJ" mpc -process "$GHIDRA_PROGRAM" -noanalysis -readOnly \
		-scriptPath "$HERE" -postScript "$script" "$out" "$@" >/dev/null 2>&1
	cat "$out"
	;;
*)
	echo "usage: gh.sh import|refs|decomp ..." >&2
	exit 2
	;;
esac
