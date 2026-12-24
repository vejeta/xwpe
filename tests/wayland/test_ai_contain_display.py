"""What the display adds to the sandbox, under the native Wayland backend.

The rows are those of tests/x11/test_ai_contain_display.py, run here against this directory's native
Wayland fixture: the editor's environment names the compositor's socket in its runtime folder, and the
contained command must not reach it.  Self-skips if the graphical harness or --enable-ai is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_contain_display")
