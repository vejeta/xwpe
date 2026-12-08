"""Native-Wayland twin of tests/x11/test_palette.py.

The test bodies are the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py), so the Wayland input path is
held to the same palette, quick open and key-codes view.  Single source of
truth -- see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_palette")
