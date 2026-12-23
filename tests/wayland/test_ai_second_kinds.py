"""A question of the assistant takes a plain key only after a full second with no key,
under the native Wayland backend.

The rows are those of tests/x11/test_ai_second_kinds.py, run here against this
directory's native Wayland fixture, so the two suites cannot drift.
Self-skips if the graphical harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_second_kinds")
