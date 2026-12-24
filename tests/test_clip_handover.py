"""A Copy or Cut that other programs did not get says so (terminal).

The editor gives the text of a Copy or a Cut to the system's clipboard through
its display's writer (OSC 52 in a terminal, the selections under X11 and
Wayland).  When the writer cannot (no memory, the display gone), nothing said
so, and the next Paste could bring another program's text while the user's own
was only in Undo.  Now the status row says that other programs did not get the
copy, and the next Paste gives the editor's own copy, and says so.

The seam XWPE_TEST_FAULT=clip-handover:1 refuses the first hand-over of the
run, as no memory for the writer does.  The X11 and Wayland rows, which read
the selection from another program, are in tests/x11/test_clip_handover.py.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_clip_handover.py
"""
from wpe_driver import ALT, WpeSession, wait_screen

NOT_HANDED = "Other programs did not get the copy"
OWN_PASTED = "the editor's own copy is pasted"
SEED = "AAA\nBBB\n"


def _refused():
    return {"XWPE_TEST_FAULT": "clip-handover:1"}


def _screen(s):
    return "\n".join(s.display())


def test_a_copy_other_programs_did_not_get_says_so_and_pastes_the_own_copy(tmp_path):
    with WpeSession(str(tmp_path), SEED, env_extra=_refused()) as s:
        s.menu(ALT.BLOCK, "o")                 # Mark WhOle
        s.menu(ALT.EDIT, "c")                  # Copy
        assert wait_screen(s, NOT_HANDED), "the row did not say the copy was not handed over:\n" + _screen(s)
        s.menu(ALT.EDIT, "p")                  # Paste
        assert wait_screen(s, OWN_PASTED), "the paste did not say it gave the own copy:\n" + _screen(s)
        s.save()
        assert s.text().count("AAA") == 2, "the own copy was not pasted: %r" % s.text()


def test_a_copy_that_was_handed_over_says_nothing(tmp_path):
    with WpeSession(str(tmp_path), SEED) as s:
        s.menu(ALT.BLOCK, "o")
        s.menu(ALT.EDIT, "c")
        s.menu(ALT.EDIT, "p")
        s.save()
        assert NOT_HANDED not in _screen(s) and OWN_PASTED not in _screen(s), _screen(s)
        assert s.text().count("AAA") == 2
