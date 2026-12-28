"""Options > AI under X11: an empty Endpoint and the key that lists models find the server on this machine.

The terminal rows (tests/test_ai_find_servers.py) hold the look's rules; this one shows the dialog does it with
a window system too: the user clears Endpoint, presses Alt-M, takes the row of the llama.cpp-shaped stand-in,
presses Ok, and the config file says its address and its model.  The file on disk is the ground truth.  The
stand-in listens in a loopback room (tests/loopback_room.py), where llama.cpp's own port is free and no server
of this machine can be reached.
The Wayland suite runs this same module (tests/wayland/test_ai_find_servers.py).
"""
import os

import pytest

import conftest
from build_config import requires_gui
from conftest import wait_for
from find_stand_in import Server
from host_tools import needs
from loopback_room import ROOM_NEEDS, Room

PORT = 8080                    # llama.cpp's
MODEL = "alpha"
BACKSPACES = 60
XWPERC_POLL_S = 0.1
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XDG_CONFIG_HOME": ""}

needs_ai_build = requires_gui("enable-ai")
needs_room = needs(*ROOM_NEEDS)
find_session = pytest.mark.parametrize("xwpe", [ENV], indirect=True)


@pytest.fixture(autouse=True)
def llama(tmp_path, monkeypatch):
    """The row's editor starts in a room of its own, where a llama.cpp-shaped stand-in listens."""
    made = Room()
    monkeypatch.setattr(conftest, "XWPE_BIN", made.program(tmp_path / "room", conftest.XWPE_BIN))
    srv = Server(made, [MODEL], port=PORT)
    srv.start()
    yield srv
    srv.stop()
    made.close()


def read_config(xwpe):
    """$HOME/.config/xwpe/xwperc of this session (HOME is the folder of the edited file), or ""."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), ".config", "xwpe", "xwperc")
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _take_the_found_server_and_ok(xwpe, llama):
    """Alt-M in the open dialog, the first row, Ok: the config file holds what was found."""
    xwpe.key("alt+m", delay=2.5)                    # the look for servers
    wait_for(lambda: llama.asked, "the stand-in to be asked for its models", 6.0)
    xwpe.key("Return", delay=0.8)                   # the first row
    xwpe.key("alt+o", delay=1.0)                    # Ok
    assert xwpe.proc.poll() is None, "xwpe died in the AI settings dialog"
    wanted = "AIEndpoint : http://127.0.0.1:%d/v1" % PORT
    wait_for(lambda: wanted in read_config(xwpe).splitlines(), "the config file to hold the endpoint", 6.0,
             poll=XWPERC_POLL_S, state_fn=lambda: read_config(xwpe) or "(no file)")
    assert "AIModel : %s" % MODEL in read_config(xwpe).splitlines(), read_config(xwpe)


# @scenario SC-ai-options-find
@needs_ai_build
@needs_room
@find_session
def test_an_empty_endpoint_and_alt_m_find_the_server_and_ok_keeps_it(xwpe, llama):
    xwpe.menu("o", "i", delay=1.0)                  # Options > AI
    xwpe.key("alt+u", delay=0.4)                    # the Endpoint field
    for _ in range(BACKSPACES):
        xwpe.key("BackSpace", delay=0.02)
    _take_the_found_server_and_ok(xwpe, llama)


# @scenario SC-ai-options-find-default
@needs_ai_build
@needs_room
@find_session
def test_the_untouched_default_address_leads_to_the_server_that_answers(xwpe, llama):
    """Nothing listens at the default address of the room: the key finds llama.cpp without a field touched."""
    xwpe.menu("o", "i", delay=1.0)                  # Options > AI
    _take_the_found_server_and_ok(xwpe, llama)
