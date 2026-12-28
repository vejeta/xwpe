"""Options > AI under X11: a typed key and a picked provider are the user's only at Ok; a save is at once.

The terminal rows (tests/test_ai_options_cancel.py) hold the rules; this one shows the dialog keeps them with a
window system too.  Nothing is asked of any server.  The files on disk are the ground truth.
The Wayland suite runs this same module (tests/wayland/test_ai_options_cancel.py).
"""
import os

import pytest

from build_config import requires_gui
from conftest import wait_for

AT = "http://127.0.0.1:1/v1"
ALPHA = "http://127.0.0.1:2/v1"
KEY = "sktyped"
POLL_S = 0.1
XWPERC = ("[Programming]\nAIBackend : 1\nAIEndpoint : %s\nAIModel : model-before\nAIPolicy : ask\n"
          "AIProvider : alpha|%s|alpha-model|\n" % (AT, ALPHA))
ENV = {"XWPE_AI_ENABLE": "1", "XDG_CONFIG_HOME": "", "OPENAI_API_KEY": "", "XWPE_TEST_XWPERC": XWPERC}

needs_ai_build = requires_gui("enable-ai")
dialog_session = pytest.mark.parametrize("xwpe", [ENV], indirect=True)


def _folder(xwpe):
    """The config folder of this session: HOME is the folder of the edited file."""
    return os.path.join(os.path.dirname(xwpe.srcfile), ".config", "xwpe")


def _read(xwpe, leaf):
    try:
        with open(os.path.join(_folder(xwpe), leaf)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-ai-options-cancel
@needs_ai_build
@dialog_session
def test_save_current_as_stands_after_cancel_and_cancel_writes_nothing_else(xwpe):
    xwpe.menu("o", "i", delay=1.0)                  # Options > AI
    xwpe.key("alt+k", delay=0.4)                    # the API key field
    xwpe.type(KEY)
    xwpe.key("alt+v", delay=1.0)                    # the profiles: alpha, then "Save current as"
    xwpe.key("Down", delay=0.2)
    xwpe.key("Return", delay=0.8)
    xwpe.type("mine")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: "AIProvider : mine|" in _read(xwpe, "xwperc"), "the profile in the settings file", 6.0,
             poll=POLL_S, state_fn=lambda: _read(xwpe, "xwperc") or "(no file)")
    xwpe.key("Escape", delay=1.0)                   # Cancel
    assert xwpe.proc.poll() is None, "xwpe died in the AI settings dialog"
    saved = _read(xwpe, "xwperc")
    assert "AIProviderName : mine" not in saved.splitlines(), saved
    assert _read(xwpe, "openai-api-key-mine").strip() == KEY, saved
    assert _read(xwpe, "openai-api-key") == "", saved
