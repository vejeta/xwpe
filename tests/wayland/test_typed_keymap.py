"""Native-Wayland twin of tests/x11/test_typed_keymap.py.

The body is the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): weston takes the keymap from XKB_DEFAULT_* and
XKB_CONFIG_EXTRA_PATH in its environment (the property on the X server's root
window only makes it pass empty names to libxkbcommon) and never rereads it
when a key is rebound, so the characters must be in the keymap before weston
starts.  Single source of truth -- see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_typed_keymap")
