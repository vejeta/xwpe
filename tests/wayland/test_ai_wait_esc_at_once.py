"""Esc in a waiting box is taken at once, under the native Wayland backend.

The row is that of tests/x11/test_ai_wait_esc_at_once.py, run here against this directory's native Wayland
fixture, so the two suites cannot drift.  Self-skips if the graphical harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_wait_esc_at_once")
