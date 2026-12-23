"""A key typed after the Esc that stops a Grep never reaches its list, under the native Wayland backend.

The rows are those of tests/x11/test_work_search.py, run here against this
directory's native Wayland fixture, so the two suites cannot drift.
Self-skips if the graphical harness is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_work_search")
