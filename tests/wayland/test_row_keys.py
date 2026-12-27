"""A click on a key the bottom row names, under native Wayland.  The rows live in the X11 module:

tests/x11/test_row_keys.py.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_row_keys")
