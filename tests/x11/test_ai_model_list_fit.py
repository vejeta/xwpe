"""The model list fits a wide name to its box, on the graphical editor.

Twin of tests/test_ai_options.py::test_model_picker_row_is_cut_between_letters
for the backends that read the cells the editor drew from its dump
(we_testdump.c).  The Wayland twin runs these bodies.

The list is opened from the dialog Options > AI with Alt-M against a
stand-in Ollama server that lists a name of sixty two-byte letters.  The
Read folders list needs an agent run, which only the terminal rows have; its
row is the terminal one.
"""
import json
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest
from build_config import requires_gui
from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)

from edit_model.gui_session import GuiEditSession

ALT_O = "\033o"
ALT_M = "\033m"
UP = "\033[A"                          # a key that moves nothing in the one-row-up list
LIST_TRIES = 12                        # dumps taken until the list holds its rows
TWO_BYTE = "\u00e9"                    # a letter of two bytes and one cell
CUT_MARK = "..."
NAMES = ["aa-model", TWO_BYTE * 60]


def _ollama(names):
    """A stand-in Ollama server whose /api/tags lists ``names``; returns
    (server, port)."""
    tags = json.dumps({"models": [{"name": n} for n in names]}).encode()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(tags)))
            self.end_headers()
            self.wfile.write(tags)

    server = HTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, server.server_address[1]


class Rig:
    """The editor's environment, made once the row's folder is known: a
    stand-in server that lists the names, and an assistant pointed at it."""

    def __init__(self):
        self.server = None

    def __call__(self, tmp_path):
        self.server, port = _ollama(NAMES)
        return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
                "XWPE_AI_ENDPOINT": "http://127.0.0.1:%d" % port,
                "XWPE_AI_MODEL": NAMES[0], "OPENAI_API_KEY": ""}


RIG = Rig()


# @scenario SC-ai-options-58
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": RIG,
                                   "XWPE_TEST_STATE_DUMP": True}],
                         indirect=True)
def test_model_list_row_is_cut_between_letters(xwpe):
    """The row of the wide name ends in the mark and holds no half letter."""
    try:
        ses = GuiEditSession(xwpe, "t.c")
        dump = ses.send([ALT_O, "i", ALT_M])
        rows = []
        for _ in range(LIST_TRIES):          # the list fills in as the listing answers
            rows = [text for text in dump.screen.values() if TWO_BYTE in text]
            if rows:
                break
            dump = ses.send([UP])
    finally:
        RIG.server.shutdown()
    assert rows, "the wide name is not listed: %r" % dump.screen
    assert "\\x" not in "".join(rows) and "\ufffd" not in "".join(rows), \
        "a letter was cut in two: %r" % rows
    assert CUT_MARK in rows[0], "the cut row does not hold the mark: %r" % rows
