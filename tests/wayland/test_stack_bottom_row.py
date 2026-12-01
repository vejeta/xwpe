"""Native-Wayland twin of tests/x11/test_stack_bottom_row.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py): the bottom row names the whole
path of the frame under the cursor in the Stack window, in the trace and in
the pixels of the status row, and a click on it runs no entry of the bar.
Single source of truth -- see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_stack_bottom_row")
