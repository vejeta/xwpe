"""Native-Wayland twin of tests/x11/test_hold_end.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py).  Single source of truth: see
run_x11_module.

Not reachable in this harness, said once here: the window manager's close of
the toplevel (no harness sends xdg_toplevel.close).  After the close the main
reader sees the flag the handler set (WpeWl.running == 0) once the hold is
over and ends through e_quit, as the X11 close does; the manual line is in
WAYLAND-TESTING.txt."""
from conftest import run_x11_module

run_x11_module(__name__, "test_hold_end")
