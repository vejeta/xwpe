"""The keys of a long wait under X11/Xft: the Alt-A menu rows of the notice, and Alt-A W.

The terminal rows are in tests/test_ai_stall_keys.py; this is their twin for the graphical editor, and the same
module runs under the native Wayland backend through tests/wayland/test_ai_stall_keys.py.

A graphical row cannot read the screen, so what the terminal rows read from the menu is read here from the
editor's trace: "menu open n=N" says how many rows the Alt-A menu was opened with (11 without a notice, 12
while a notice stands: Keep waiting joins), and "agent wait keep=1 by=key" is what Alt-A W did.  The late
first byte is the deterministic backend's own (XWPE_AI_MOCK_DELAY_MS), so no server is needed.

Declared terminal-only, with the reason: the retry (Alt-A L) and the policy need a server that holds a turn
and answers the list of loaded models, and their words are read from the pane; the graphical row proves the
menu and the key act under this backend, the terminal rows prove what they do.  Self-skips if the graphical
harness or --enable-ai is missing.
"""
import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner

SEED = "int main(void){return 0;}\n"
WAIT_S = 60
NOTICE_S = 8                     # the notice time at scale 1; the editor is handed it scaled (the native Wayland
                                 # rig takes seconds to deliver a key, so the menu before it needs the room)
LATE_MS = 24000                  # the first byte comes this late: after the key and the notice it brings back
MENU_ROWS_QUIET = 11             # the Alt-A menu with no notice standing (Containment info is one of its rows)
MENU_ROWS_NOTICE = 12            # ... and with Keep waiting among the rows
STATE_TAIL = 1500
MENUS_AFTER_FIRST = 2            # the launch's own Alt-A is the first "menu open"; the row's Alt-A is the second


class Rig:
    """What a row needs from its own folder before the editor starts: the traces beside the workspace."""

    def __init__(self):
        self.ai_path = None

    def __call__(self, tmp_path):
        beside = tmp_path.parent / tmp_path.name
        self.ai_path = beside.with_name(tmp_path.name + ".ai.trace")
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "DONE ok",
               "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(self.ai_path),
               "XDG_STATE_HOME": str(beside.with_name(tmp_path.name + ".state"))}
        env.update(gui_owner.product_env("XWPE_AI_STALL_NOTICE", NOTICE_S))
        env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_MS))
        return env

    def ai(self):
        return self.ai_path.read_text() if self.ai_path and self.ai_path.exists() else ""

    def state(self):
        return "assistant trace tail:\n%s" % self.ai()[-STATE_TAIL:]


def _rig_of(request):
    return request.node.callspec.params["xwpe"]["XWPE_TEST_ENV_FOR"]


def _param():
    # The chat's waiting line turns a spinner and counts the seconds for the whole
    # wait, so the frame never rests: the native Wayland settle must not raise.
    return {"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SEED, "XWPE_TEST_STREAMING": True}


def _launch(xwpe):
    """Ask the chat a question: no checkpoint of the workspace comes first, so the wait is the model's alone."""
    xwpe.key("alt+a")
    xwpe.key("a", delay=0.6)
    xwpe.type("go")
    xwpe.key("Return", delay=0.8)


def _menu_rows(rig):
    """The row counts of the Alt-A menus opened so far, in order."""
    out = []
    for line in rig.ai().splitlines():
        if line.startswith("menu open n="):
            out.append(int(line.split("=", 1)[1]))
    return out


# @scenario SC-ai-runtime-57-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_param()], indirect=True)
def test_the_menu_gains_keep_waiting_while_a_notice_stands_and_alt_g_w_acts_under_x11(xwpe, request):
    """Before the notice the menu has its quiet rows; while the notice stands it has Keep waiting too; Alt-A W
    keeps waiting (the chat is not touched), and the next notice comes one notice time later."""
    rig = _rig_of(request)
    _launch(xwpe)
    xwpe.key("alt+a", delay=0.8)
    wait_for(lambda: len(_menu_rows(rig)) >= MENUS_AFTER_FIRST, "the menu to open before the notice", WAIT_S,
             state_fn=rig.state)
    assert "agent wait notice" not in rig.ai(), \
        "the first menu opened after the notice: the row's keys were late\n" + rig.state()
    xwpe.key("Escape", delay=0.5)
    wait_for(lambda: "agent wait notice=1" in rig.ai(), "the notice", WAIT_S, state_fn=rig.state)
    xwpe.key("alt+a", delay=0.8)
    wait_for(lambda: MENU_ROWS_NOTICE in _menu_rows(rig), "the menu to open during the notice", WAIT_S,
             state_fn=rig.state)
    xwpe.key("w", delay=0.8)
    wait_for(lambda: "agent wait keep=1 by=key" in rig.ai(), "Alt-A W to act", WAIT_S, state_fn=rig.state)
    wait_for(lambda: "agent wait notice=2" in rig.ai(), "the next notice", WAIT_S, state_fn=rig.state)
    wait_for(lambda: "chat turn tokens_in=" in rig.ai(), "the reply", WAIT_S, state_fn=rig.state)
    rows = _menu_rows(rig)
    assert rows[-1] == MENU_ROWS_NOTICE and set(rows[:-1]) == {MENU_ROWS_QUIET}, rows
