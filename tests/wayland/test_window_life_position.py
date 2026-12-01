"""A window key in the project's add-files manager, under the native Wayland
backend.

The row is that of tests/x11/test_window_life_position.py, run here against
this directory's native Wayland fixture, so the two suites cannot drift.
Self-skips if the graphical harness is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_window_life_position")
