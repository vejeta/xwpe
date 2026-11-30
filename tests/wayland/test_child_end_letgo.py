"""The Wayland twin of tests/x11/test_child_end_letgo.py: the same bodies, run
on the native Wayland backend.  See run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_child_end_letgo")
