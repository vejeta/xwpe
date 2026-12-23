"""An option dialog that could not be drawn is Cancel, never OK.

Change Case, Replace, Find File, Grep and the other option dialogs run in one box.  When
no memory is there for the box's background it is not drawn and its run gave
back -1; the callers took any answer but Esc for "OK" and applied the options
of a dialog nobody saw: Ctrl-K D turned the block to upper case.  A dialog
that was not drawn now gives the Cancel every caller already handles, and the
sentence "Not Enough Memory" says why.

The seam XWPE_TEST_FAULT=dialog-not-drawn:1 refuses the first option dialog of
the run, as no memory for its background does.

RED with the -1 given back as it was: the refused Change Case turns the marked
text to upper case.

The editor is started as `wpe` (WPE_BIN), the name that keeps the whole
programming layer on.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_dialog_not_drawn.py
"""
import pytest

pytest.importorskip("pyte")

from wpe_driver import WpeSession, wait_screen, wait_until  # noqa: E402

CTRL_K = "\x0b"
ENTER = "\r"
BOX_GONE_S = 5.0                # before XWPE_TEST_WAIT_SCALE
SEED = "Alpha\n"            # mixed case: either direction of the change shows
NO_MEMORY = "Not Enough Memory"


def _refused():
    """The run's one fault: the first option dialog is not drawn."""
    return {"XWPE_TEST_FAULT": "dialog-not-drawn:1"}


def _blob(s):
    return "\n".join(s.display())


# @scenario SC-unsaved-text-72
def test_a_change_case_dialog_not_drawn_changes_nothing(tmp_path):
    """Ctrl-K X marks the text, Ctrl-K D asks how to change the case; the
    dialog is refused, so the Cancel of every dialog runs and the text stays."""
    with WpeSession(str(tmp_path), SEED, env_extra=_refused()) as s:
        s.key(CTRL_K, "x", delay=0.3)
        s.key(CTRL_K, "d", delay=0.6)
        assert wait_screen(s, NO_MEMORY), \
            "the dialog was drawn, or its refusal said nothing:\n" + _blob(s)
        s.key(ENTER)
        assert wait_until(s, lambda: NO_MEMORY not in _blob(s), BOX_GONE_S,
                          what="the refusal's box to go away"), _blob(s)
        s.key("x")                           # a later key takes effect: the editor is back
        s.save()
        assert s.disk() == ("x" + SEED).encode(), \
            "a dialog nobody saw changed the case of the text: %r" % s.disk()
        assert s.alive()
