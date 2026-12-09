"""Native-Wayland twin of tests/x11/test_dialog_field_utf8.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): characters above Latin-1 typed into a dialog
field reach the editor through weston's keymap, which holds them from the
start (tests/typed_keymap.py).  Single source of truth -- see
run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_dialog_field_utf8")
