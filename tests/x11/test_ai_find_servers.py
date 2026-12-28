"""Options > AI under X11: an empty Endpoint and the key that lists models find the server on this machine.

The terminal rows (tests/test_ai_find_servers.py) hold the look's rules; this one shows the dialog does it with
a window system too: the user clears Endpoint, presses Alt-M, takes the row of the llama.cpp-shaped stand-in,
presses Ok, and the config file says its address and its model.  The file on disk is the ground truth.  The
stand-in listens on a port the test seam XWPE_AI_FIND_PORTS names, because the usual ones may be taken.
The Wayland suite runs this same module (tests/wayland/test_ai_find_servers.py).
"""
import os

import pytest

from build_config import requires_gui
from conftest import wait_for
from find_stand_in import Server, free_port

PORT = free_port()
MODEL = "alpha"
BACKSPACES = 60
XWPERC_POLL_S = 0.1
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XDG_CONFIG_HOME": "",
       "XWPE_AI_FIND_PORTS": str(PORT)}

needs_ai_build = requires_gui("enable-ai")
find_session = pytest.mark.parametrize("xwpe", [ENV], indirect=True)


def read_config(xwpe):
    """$HOME/.config/xwpe/xwperc of this session (HOME is the folder of the edited file), or ""."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), ".config", "xwpe", "xwperc")
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-ai-options-find
@needs_ai_build
@find_session
def test_an_empty_endpoint_and_alt_m_find_the_server_and_ok_keeps_it(xwpe):
    srv = Server([MODEL], port=PORT)
    srv.start()
    try:
        xwpe.menu("o", "i", delay=1.0)                  # Options > AI
        xwpe.key("alt+u", delay=0.4)                    # the Endpoint field
        for _ in range(BACKSPACES):
            xwpe.key("BackSpace", delay=0.02)
        xwpe.key("alt+m", delay=2.5)                    # the look for servers
        wait_for(lambda: srv.asked, "the stand-in to be asked for its models", 6.0)
        xwpe.key("Return", delay=0.8)                   # the first row
        xwpe.key("alt+o", delay=1.0)                    # Ok
        assert xwpe.proc.poll() is None, "xwpe died in the AI settings dialog"
        wait_for(lambda: "AIEndpoint :" in read_config(xwpe), "the config file to hold the endpoint", 6.0,
                 poll=XWPERC_POLL_S, state_fn=lambda: read_config(xwpe) or "(no file)")
        text = read_config(xwpe)
    finally:
        srv.stop()
    assert "AIEndpoint : http://127.0.0.1:%d/v1" % PORT in text.splitlines(), text
    assert "AIModel : %s" % MODEL in text.splitlines(), text
