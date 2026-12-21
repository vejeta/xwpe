"""Native-Wayland twin of tests/x11/test_shown_bidi.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): the cell of a bidirectional control is the
replacement character's pixels, and the file keeps its bytes.  Single source
of truth -- see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_shown_bidi")
