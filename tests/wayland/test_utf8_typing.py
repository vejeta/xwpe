"""Native-Wayland twin of tests/x11/test_utf8_typing.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): a codepoint that shares the numeric range of an
xwpe key code must reach the buffer as text through weston's keymap, which
holds the typed characters from the start (tests/typed_keymap.py).  Single
source of truth -- see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_utf8_typing")
