"""Native-Wayland twin of tests/x11/test_body_shown_form.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): a byte's shown form is the same whichever
display draws it.  Single source of truth -- see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_body_shown_form")
