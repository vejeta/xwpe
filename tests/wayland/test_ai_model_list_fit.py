"""Native-Wayland twin of tests/x11/test_ai_model_list_fit.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): a list row's cells are the same whichever
display draws them.  Single source of truth -- see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_model_list_fit")
