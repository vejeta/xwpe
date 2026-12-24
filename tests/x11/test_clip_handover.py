"""A Copy that other programs did not get gives the editor's own copy at the Pastes that follow, until the selection holds another text (X11).

Another program (xclip) owns the CLIPBOARD with OLD.  The editor's hand-over
of a Copy is refused (XWPE_TEST_FAULT=clip-handover:1, as no memory for the
selection does), so the selection is still OLD.  Every Paste then gives the
copy the user made, for as long as the selection holds the text it held at
the refusal; when the other program copies NEW, the next Paste gives NEW.
The rows of the terminal are in tests/test_clip_handover.py, the Wayland
twin is tests/wayland/test_clip_handover.py.

Every wait is for the event: the other program's text is the selection when
xclip -o gives it, and a Paste has landed when the file holds what it brings.
"""
import subprocess

import pytest
from host_tools import needs

from conftest import X_TOOL_S, xtool, xtool_env
from gui_owner import wait_for

pytestmark = needs("xclip")

REFUSED_ENV = {"XWPE_TEST_FAULT": "clip-handover:1"}
OLD = "OLD_PROGRAM_TEXT"
NEW = "NEW_PROGRAM_TEXT"
EVENT_S = 10.0


def _selection(name="clipboard"):
    return xtool(["xclip", "-selection", name, "-o"]).stdout.decode("utf-8", "replace")


def _other_program_copies(text, selection="clipboard"):
    """Another program copies @text; returns once that text is the selection."""
    subprocess.run(["xclip", "-selection", selection], input=text.encode(),
                   env=xtool_env(), timeout=X_TOOL_S)
    wait_for(lambda: _selection(selection) == text, "the other program's text to be the selection", EVENT_S)


def _mark_whole_and_copy(xwpe):
    xwpe.key("ctrl+k")
    xwpe.key("x")
    xwpe.key("ctrl+c")


def _saved(xwpe):
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        return fh.read().decode("utf-8", "replace")


def _saved_when(xwpe, landed, what):
    """The file's text once @landed(text) holds: the Paste has been done."""
    return wait_for(lambda: (lambda t: t if landed(t) else None)(_saved(xwpe)), what, EVENT_S)


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_every_paste_after_a_refused_copy_gives_the_own_copy_until_another_program_copies(xwpe):
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    xwpe.key("ctrl+v")
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: t.count("int main") >= 3, "both Pastes to give the own copy")
    assert OLD not in text, "the other program's old text came at a later Paste: %r" % text[:80]
    assert text.count("int main") == 3, "the own copy was not pasted at each Paste: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_new_copy_of_the_other_program_is_pasted_at_the_next_paste(xwpe):
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    _other_program_copies(NEW)
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: NEW in t or OLD in t or t.count("int main") > 1,
                       "the Paste to bring a text")
    assert NEW in text, "the other program's new copy was not pasted: %r" % text[:80]
    assert OLD not in text
    assert text.count("int main") == 1, "the own copy came over the new one: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_change_of_primary_alone_leaves_the_own_copy_at_the_paste(xwpe):
    """A Paste reads CLIPBOARD; another program's PRIMARY changing is not a new copy of what it reads."""
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    _other_program_copies("PRIMARY_TEXT", "primary")
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: t.count("int main") > 1 or OLD in t or "PRIMARY_TEXT" in t,
                       "the Paste to bring a text")
    assert OLD not in text and "PRIMARY_TEXT" not in text, text[:80]
    assert text.count("int main") == 2, "the own copy was not pasted: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_two_copies_of_the_other_program_after_the_refusal_paste_the_last(xwpe):
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    _other_program_copies("MIDDLE_TEXT")
    _other_program_copies(NEW)
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: NEW in t or t.count("int main") > 1, "the Paste to bring a text")
    assert NEW in text and "MIDDLE_TEXT" not in text, text[:80]
    assert text.count("int main") == 1, "the own copy came over the new one: %r" % text[:80]
