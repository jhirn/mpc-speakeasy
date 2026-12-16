#!/bin/sh
# Run Speakeasy's scenarios in open-mpc/mpc-compat-tests (Akai's MPC firmware under QEngine).
#
#   COMPAT=../mpc-compat-tests compat/run.sh -i mpc-g2-3110 [-i mpc-g2-3101]
#
# COMPAT is a checkout of the harness, set up as its emu/README.md says (Docker, QEngine instances built from the update
# images, emu/build.sh run once). This copies speakeasy_scenarios.py into its emu/ folder, registers it with run.py, puts the
# release zip (dist/, from mise run release) beside it, and runs the speakeasy_ scenarios. Extra arguments go to emu/run.sh.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
: "${COMPAT:?set COMPAT to a checkout of open-mpc/mpc-compat-tests}"
ZIP=$(ls "$HERE"/../dist/MPC-Speakeasy-*-mpc-aarch64.zip 2>/dev/null | tail -n 1)
[ -n "$ZIP" ] || { echo "no release zip in dist/: mise run release" >&2; exit 2; }
cp "$HERE/speakeasy_scenarios.py" "$COMPAT/emu/"
mkdir -p "$COMPAT/emu/speakeasy-fixture" && rm -f "$COMPAT"/emu/speakeasy-fixture/*.zip && cp "$ZIP" "$COMPAT/emu/speakeasy-fixture/"
# run.py imports the scenario modules by name; add ours once.
grep -q 'speakeasy_scenarios' "$COMPAT/emu/run.py" ||
	sed -i.bak 's/^\(    import run, scenarios, sample, sample_scenarios, routes, modeslot\)/\1, speakeasy_scenarios/' "$COMPAT/emu/run.py"
grep -q 'speakeasy_scenarios' "$COMPAT/emu/run.py" || { echo "couldn't register the scenarios with $COMPAT/emu/run.py" >&2; exit 3; }
exec "$COMPAT/emu/run.sh" -k speakeasy_ "$@"
