#!/bin/sh
# check-display-state.sh -- synthetic input goes through the display owner.
#
# No test file sends input with xdotool, names a verb only the door sends,
# adds the modifier reset, or starts the suite's display servers itself:
# tests/display_state.py (Door, DisplayState) is the one place that does.
# The scan is tests/check_display_state.py; the sites that remain are
# counted in tests/display-state.allow and a count may only fall.
#
#   check-display-state.sh [--selftest]
#
# The script runs the scanner's self-test (a planted offence must be named
# under its rule, a clean file and a clean owner file must not) and then the
# tree.
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-display-state: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_display_state.py" --srcdir "$SRCDIR" "$@"
