"""The review built again after a `c` that made no commit, under the native Wayland backend.

The row is the one of tests/x11/test_ai_contain_d185_commit_fixes.py, run here against this
directory's native Wayland fixture, so the two suites cannot drift.  Self-skips if the graphical
harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_contain_d185_commit_fixes")
