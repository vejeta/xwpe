"""Options > AI > Advanced: how long a command of the assistant may run.

The field shows the limit in force (ten minutes unless the user chose another), takes whole seconds from 1 to
a day, and saves them; anything else is said in a box and the limit stays as it was.
"""
import os

import pytest

import gui_owner
from build_config import requires
from wpe_driver import WpeSession, wait_screen

pytestmark = requires("enable-ai")

FIELD_WIDTH = 6
KEY = "AIToolTimeout"


def _advanced(s):
    s.key("\033o", delay=0.5)
    s.key("i", delay=0.7)
    s.key("\033a", delay=0.7)
    assert wait_screen(s, "Command limit (Alt-S):"), "\n".join(s.display())
    return "\n".join(s.display())


def _session(tmp_path):
    home = tmp_path / "home"
    cfg = home / ".config" / "xwpe"
    os.makedirs(cfg)
    (cfg / "xwperc").write_text("[Programming]\nAIBackend : 4\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": str(home)}
    return cfg / "xwperc", WpeSession(str(tmp_path), "int a;\n", env_extra=env, filename="t.c")


# @scenario SC-ai-options-42b
@pytest.mark.parametrize("typed, kept, said", [("90", "90", False), ("10m", "", True), ("0", "", True)],
                         ids=["seconds", "a-unit", "zero"])
def test_the_command_limit_is_a_field_of_the_advanced_dialog(tmp_path, typed, kept, said):
    rc, session = _session(tmp_path)
    with session as s:
        screen = _advanced(s)
        row = next(r for r in screen.split("\n") if "Command limit" in r)
        assert "600" in row and "seconds" in row, row
        assert "Ok" in screen and "Cancel" in screen, "the buttons are off the screen:\n" + screen
        s.key("\033s", delay=0.4)
        s.key("\x7f" * FIELD_WIDTH, delay=0.4)
        s.key("\033[3~" * FIELD_WIDTH, delay=0.4)
        s.key(typed, delay=0.4)
        s.key("\033o", delay=0.8)
        if said:
            assert wait_screen(s, "whole seconds, 1 to 86400"), "\n".join(s.display())
            s.key("\r", delay=0.6)
        s.key("\033o", delay=0.8)               # the main dialog's Ok saves; its Esc takes the field back
    lines = [ln for ln in rc.read_text().split("\n") if KEY in ln]
    # The number typed, as it is: it is no wait of the row.  The default is never written.
    assert lines == ([] if said else [gui_owner.product_option_malformed(KEY, kept).strip()]), lines
