"""Native-Wayland twin of tests/x11/test_session_hooks_probe.py: the same
probe rows, run under this directory's conftest, so a nested session of the
Wayland suite is held to the same hooks.  Single source of truth: see
run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_session_hooks_probe")
