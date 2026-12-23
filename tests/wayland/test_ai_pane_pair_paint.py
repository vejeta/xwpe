"""Native-Wayland twin of tests/x11/test_ai_pane_pair_paint.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): the pair is painted whole whichever display
draws it.  Single source of truth: see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_pane_pair_paint")
