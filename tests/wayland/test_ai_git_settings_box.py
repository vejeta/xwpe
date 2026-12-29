"""The question about a change of the repository's settings, under the native Wayland backend.

The rows are those of tests/x11/test_ai_git_settings_box.py, run here against this directory's native Wayland
fixture, so the two suites cannot drift.  Self-skips if the graphical harness, --enable-ai or
--enable-ai-agent-host is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_git_settings_box")
