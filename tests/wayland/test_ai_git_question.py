"""A checkpoint whose git got no answer is said, under the native Wayland backend.

The rows are those of tests/x11/test_ai_git_question.py, run here against this directory's native Wayland
fixture, so the two suites cannot drift.  Self-skips if the graphical harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_git_question")
