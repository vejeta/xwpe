"""A write the hosted engine asks about is approved in the diff box, under the native Wayland backend.

The box is the editor's own write box, shared UI.  The rows are those of
tests/x11/test_ai_host_ask_write.py, run here against this directory's native Wayland fixture, so
the two suites cannot drift.  Self-skips if the graphical harness, --enable-ai or
--enable-ai-agent-host is missing.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_host_ask_write")
