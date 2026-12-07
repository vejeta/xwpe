"""The assistant's own git waits under the native Wayland backend: the box's quiet second, Esc, kept keys, the commit's end.

The rows are those of tests/x11/test_ai_capture_wait.py, run here against this directory's native Wayland
fixture, so the two suites cannot drift.  Self-skips if the graphical harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_capture_wait")
