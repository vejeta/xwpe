"""Native-Wayland twin of tests/x11/test_hold_follow.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py).  Single source of truth: see
run_x11_module.  A menu opens at the press, follows the pointer across the
titles while the button is down and acts on the release, on this display
as on X11."""
from conftest import run_x11_module

run_x11_module(__name__, "test_hold_follow")
