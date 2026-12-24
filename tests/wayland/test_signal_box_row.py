"""Native-Wayland twin of tests/x11/test_signal_box_row.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py): the bottom row under the
box of a program that died of a signal.  Single source of truth --
see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_signal_box_row")
