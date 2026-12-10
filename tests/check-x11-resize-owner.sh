#!/bin/sh
# check-x11-resize-owner.sh -- a live window size is taken only inside the X11
# key reader's own Xlib calls.
#
# Under libx11-compat the hook that hands the editor a new size runs inside
# whichever Xlib call pumped the platform's events.  The reader's calls are
# the one place that is safe to take it; everywhere else it is only noted.
# The rules and their canaries are in tests/check_x11_resize_owner.py.
#
#   check-x11-resize-owner.sh [--selftest]
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-x11-resize-owner: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_x11_resize_owner.py" --srcdir "$SRCDIR" "$@"
