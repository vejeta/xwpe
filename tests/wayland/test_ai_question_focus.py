"""A question of the assistant that opened while he worked in another window has its
second from the moment he is back, under the native Wayland backend.

The rows are those of tests/x11/test_ai_question_focus.py, run here against this
directory's native Wayland fixture, so the two suites cannot drift.  The other window
stands beside the compositor's own, which loses the keyboard and gets it back.
Self-skips if the graphical harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_question_focus")
