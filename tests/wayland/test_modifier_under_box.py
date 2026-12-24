"""Native-Wayland twin of tests/x11/test_modifier_under_box.py.

The bodies are the X11 module's, run here under this directory's native
wl_surface `xwpe` fixture: a modifier let go under a box is let go for the
editor on both displays (see run_x11_module)."""
from conftest import run_x11_module

run_x11_module(__name__, "test_modifier_under_box")
