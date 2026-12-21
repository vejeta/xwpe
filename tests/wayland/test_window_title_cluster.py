"""Native-Wayland twin of tests/x11/test_window_title_cluster.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): a title's cells are the same whichever display
draws them.  Single source of truth -- see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_window_title_cluster")
