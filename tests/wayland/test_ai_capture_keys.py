"""What was typed before the hooks' waiting box is kept and given back after it, under the native Wayland backend.

The rows are those of tests/x11/test_ai_capture_keys.py, run here against this directory's native Wayland
fixture, so the two suites cannot drift.  A Wayland compositor gives the queued keys first and keeps only the
last click; the click row types one click, so its order does not matter here.  Self-skips if the graphical
harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_capture_keys")
