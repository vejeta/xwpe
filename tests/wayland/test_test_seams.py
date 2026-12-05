"""The test seams under the native Wayland backend: honoured only in a test run.

The rows are those of tests/x11/test_test_seams.py, run here against this directory's native Wayland fixture, so
the two suites cannot drift.  Self-skips if the graphical harness is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_test_seams")
