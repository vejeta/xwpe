"""The end of a run leaves the keyboard in the window the user types in, under native Wayland.

The rows are those of tests/x11/test_ai_run_end_keyboard.py, run here against this directory's native
Wayland fixture, so the two suites cannot drift.  Self-skips if the graphical harness or --enable-ai is
missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_run_end_keyboard")
