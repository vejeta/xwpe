"""Native-Wayland twin of tests/x11/test_start_whole.py.

The body is the X11 module's, run here under this directory's native
wl_surface `xwpe` fixture: a start question that does not fit is read in pages
on both displays (see run_x11_module)."""
from conftest import run_x11_module

run_x11_module(__name__, "test_start_whole")
