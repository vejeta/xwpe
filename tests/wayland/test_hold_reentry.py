"""Native-Wayland twin of tests/x11/test_hold_reentry.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py).  Single source of truth: see
run_x11_module.  Wayland reports a press once already (the compositor's
event, not a level), so these rows guard the same behaviour there: a click
with nothing to do waits for the release and the editor serves its loop
meanwhile."""
from conftest import run_x11_module

run_x11_module(__name__, "test_hold_reentry")
