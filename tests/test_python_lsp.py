"""Python IDE features via the LSP bridge (pyright or pylsp), in wpe.

The editor-bridge counterpart to tests/test_lsp_python.c (which tests the
engine): opening a .py is recognised as an LSP-backed language (the status bar
advertises the active Python server -- pyright preferred, pylsp fallback), and
Alt-Q E starts it and surfaces diagnostics in Messages.  Covers the we_debug.c
glue the engine test bypasses: extension -> language -> server selection, the
eager start, the status-bar label, and the Alt-Q dispatch.

Skips when neither pyright-langserver nor pylsp is on PATH.
"""
import shutil
import time

import pytest

from host_tools import needs

from wpe_driver import WpeSession

# `undefined_name` guarantees a diagnostic from either server.
PROG = (
    "def add(a, b):\n"
    "    return a + b\n"
    "\n"
    "def main():\n"
    "    total = add(2, 3)\n"
    "    print(total)\n"
    "    return undefined_name\n"
    "\n"
    "main()\n"
)

ALT_Q = "\033q"     # the LSP prefix (Alt-Q)
# A screen wide enough for the bar to show the server's whole name.  At 80
# columns the Borland bar has room for "pylsp" but cuts "pyright" to "pyrig~"
# (we_bars.c e_bar_name_entry); tests/test_bindings.c pins that cut.
BAR_NAME_COLS = 100

pytestmark = needs("pyright-langserver|pylsp")


def _server_label():
    return "pyright" if shutil.which("pyright-langserver") else "pylsp"


def _text(w):
    return "\n".join(w.display())


def test_python_lsp_bridge(tmp_path):
    """Opening a .py is recognised (the bar names the active server), and Alt-Q E
    starts it and surfaces diagnostics -- the editor bridge wired end to end."""
    label = _server_label()       # the editor prefers pyright; pylsp is fallback
    with WpeSession(str(tmp_path), PROG, filename="demo.py", wait=2.0,
                    cols=BAR_NAME_COLS) as w:
        time.sleep(1.0)
        w._drain(1.0)
        # extension -> language -> server: the bar advertises whichever Python
        # server backs this file (proves e_lsp_lang_for + e_lsp_server_for/label).
        assert label in _text(w), \
            "status bar should advertise the %s LSP for a .py file:\n%s" \
            % (label, _text(w))

        # Alt-Q E starts the server and reports diagnostics.
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=12.0)
        time.sleep(2.0)
        w._drain(3.0)
        assert w.alive(), "wpe died starting the Python language server"
        text = _text(w)
        assert ("LSP:" in text or "error" in text or "Language server" in text), \
            "no Python diagnostics/status in Messages:\n%s" % text


WIDE_PROG = PROG.replace("    return undefined_name\n",
                         "    return \"caf\u00e9 \U0001f600\", undefined_name\n")
WIDE_CURSOR = (23, 8)       # screen column and row of `undefined_name`


def test_python_lsp_keeps_utf16_and_the_jump_lands_on_the_symbol(tmp_path):
    """The editor offers utf-8 and utf-16; pyright ignores the offer and
    counts in utf-16 (the trace says so), and Alt-Q . still puts the cursor
    on `undefined_name` after an accented letter and an emoji on its line."""
    trace = tmp_path / "lsp-trace.log"
    with WpeSession(str(tmp_path), WIDE_PROG, filename="demo.py", wait=2.0,
                    env_extra={"XWPE_LSP_TRACE": str(trace)}) as w:
        time.sleep(1.0)
        w._drain(1.0)
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=12.0)
        time.sleep(2.0)
        w._drain(3.0)
        assert w.alive(), "wpe died starting the Python language server"
        if _server_label() != "pyright":
            pytest.skip("the encoding row is for pyright")
        w.key(ALT_Q, delay=0.4)
        w.key(".", delay=2.5)
        w._drain(0.8)
        text = trace.read_text(errors="replace")
        assert '"positionEncodings": [ "utf-8", "utf-16" ]' in text, \
            "initialize should offer the encodings:\n%s" % text[:2000]
        assert "positionEncoding=absent -> utf-16" in text, \
            "pyright should stay on utf-16:\n%s" % text[:2000]
        assert (w.screen.cursor.x, w.screen.cursor.y) == WIDE_CURSOR, \
            "the cursor should be on `undefined_name` at %s, is at %s:\n%s" \
            % (WIDE_CURSOR, (w.screen.cursor.x, w.screen.cursor.y), _text(w))
