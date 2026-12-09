"""The Wayland twin of tests/x11/test_show_definition.py: the same body, run on
the native Wayland backend.  See run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_show_definition")
