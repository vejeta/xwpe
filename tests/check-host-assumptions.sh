#!/bin/sh
# check-host-assumptions.sh -- a row asks the machine through the owner of its
# facts, and a probe program it runs cannot die of what the machine refuses.
#
# tests/host_tools.py owns the questions about the host (does bubblewrap
# start, what does the resolver file look like, what does a step inherit).
# This check scans the probe programs (tests/contain*_probe.py) for a system
# call outside their guard, and the workflows and CI scripts for a question
# the owner already answers.  The sites that remain are counted in
# tests/host-assumptions.allow and a count may only fall.
#
#   check-host-assumptions.sh [--selftest]
#
# The script runs the scanner's self-test (a planted offence must be named,
# a clean file must not) and then the tree.
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-host-assumptions: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_host_assumptions.py" --srcdir "$SRCDIR" "$@"
