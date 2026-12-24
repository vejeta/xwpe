"""A Copy that other programs did not get gives the editor's own copy at the Pastes that follow, until another program copies (X11).

Another program (xclip) owns the CLIPBOARD with OLD.  The editor's hand-over
of a Copy is refused (XWPE_TEST_FAULT=clip-handover:1, as no memory for the
selection does), so the selection is still OLD.  Every Paste then gives the
copy the user made, for as long as the selection is the one that stood at the
refusal; when the other program copies NEW, the next Paste gives NEW.
The rows of the terminal are in tests/test_clip_handover.py, the Wayland
twin is tests/wayland/test_clip_handover.py.
"""
import subprocess
import time

import pytest
from host_tools import needs

from conftest import X_TOOL_S, xtool_env

pytestmark = needs("xclip")

REFUSED_ENV = {"XWPE_TEST_FAULT": "clip-handover:1"}
OLD = "OLD_PROGRAM_TEXT"
NEW = "NEW_PROGRAM_TEXT"


def _other_program_copies(text):
    subprocess.run(["xclip", "-selection", "clipboard"], input=text.encode(),
                   env=xtool_env(), timeout=X_TOOL_S)
    time.sleep(0.5)


def _mark_whole_and_copy(xwpe):
    xwpe.key("ctrl+k")
    xwpe.key("x")
    xwpe.key("ctrl+c", delay=0.6)


def _saved(xwpe):
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        return fh.read().decode("utf-8", "replace")


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_every_paste_after_a_refused_copy_gives_the_own_copy_until_another_program_copies(xwpe):
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    xwpe.key("ctrl+v", delay=0.6)
    xwpe.key("ctrl+v", delay=0.6)
    text = _saved(xwpe)
    assert OLD not in text, "the other program's old text came at a later Paste: %r" % text[:80]
    assert text.count("int main") == 3, "the own copy was not pasted at each Paste: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_new_copy_of_the_other_program_is_pasted_at_the_next_paste(xwpe):
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    _other_program_copies(NEW)
    xwpe.key("ctrl+v", delay=0.6)
    text = _saved(xwpe)
    assert NEW in text, "the other program's new copy was not pasted: %r" % text[:80]
    assert OLD not in text
    assert text.count("int main") == 1, "the own copy came over the new one: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_change_of_primary_alone_leaves_the_own_copy_at_the_paste(xwpe):
    """A Paste reads CLIPBOARD; another program's PRIMARY changing is not a new copy of what it reads."""
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    subprocess.run(["xclip", "-selection", "primary"], input=b"PRIMARY_TEXT",
                   env=xtool_env(), timeout=X_TOOL_S)
    time.sleep(0.5)
    xwpe.key("ctrl+v", delay=0.6)
    text = _saved(xwpe)
    assert OLD not in text and "PRIMARY_TEXT" not in text, text[:80]
    assert text.count("int main") == 2, "the own copy was not pasted: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_two_copies_of_the_other_program_after_the_refusal_paste_the_last(xwpe):
    _other_program_copies(OLD)
    _mark_whole_and_copy(xwpe)
    _other_program_copies("MIDDLE_TEXT")
    _other_program_copies(NEW)
    xwpe.key("ctrl+v", delay=0.6)
    text = _saved(xwpe)
    assert NEW in text and "MIDDLE_TEXT" not in text, text[:80]
    assert text.count("int main") == 1, "the own copy came over the new one: %r" % text[:80]
