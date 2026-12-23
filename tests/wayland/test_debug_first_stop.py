"""Native-Wayland twin of tests/x11/test_debug_first_stop.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py): a session's first stop (pdb,
Rust) and the save before an adapter session.  Single source of truth --
see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_debug_first_stop")
