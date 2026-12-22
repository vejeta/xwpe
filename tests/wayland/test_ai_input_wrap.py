"""Native-Wayland twin of tests/x11/test_ai_input_wrap.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): the pane's rows are the same whichever display
draws them.  Single source of truth -- see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_input_wrap")
