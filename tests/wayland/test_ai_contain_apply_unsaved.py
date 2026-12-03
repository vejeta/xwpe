"""A file open with unsaved changes is never written under, said under the native Wayland backend.

The rows are those of tests/x11/test_ai_contain_apply_unsaved.py, run here against this directory's native
Wayland fixture, so the two suites cannot drift.  Self-skips if the graphical harness, git or --enable-ai is
missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_contain_apply_unsaved")
