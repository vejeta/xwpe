"""A menu taller than the window, under native Wayland.  The rows live in the X11 module (single source of truth):

tests/x11/test_menu_low_screen.py.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_menu_low_screen")
