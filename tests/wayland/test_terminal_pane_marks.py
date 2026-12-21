"""Native-Wayland twin of tests/x11/test_terminal_pane_marks.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): the terminal pane is the same libvterm grid on
both displays, so a program's accent is on its letter in both.  Single source
of truth -- see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_terminal_pane_marks")
