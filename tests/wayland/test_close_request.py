"""Native-Wayland twin of tests/x11/test_close_request.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture and its `window_closer` (conftest.py, which
sends xdg_toplevel.close through a proxy).  Single source of truth: see
run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_close_request")
