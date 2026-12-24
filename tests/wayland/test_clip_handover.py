"""A Copy that other programs did not get gives the editor's own copy at the Pastes that follow, until the selection holds another text (native Wayland).

Another client (wl-copy) owns the selection with OLD.  The editor's hand-over
of a Copy is refused (XWPE_TEST_FAULT=clip-handover:1), so the selection is
still OLD.  Every Paste gives the user's copy while the selection holds the
text it held then; when the client copies NEW, the next Paste gives NEW.  The
terminal rows are in tests/test_clip_handover.py, the X11 twin in
tests/x11/test_clip_handover.py.

Every wait is for the event: the client's text is the selection when wl-paste
gives it, and a Paste has landed when the file holds what it brings.
"""
import subprocess

import pytest
from host_tools import needs

from gui_owner import wait_for

pytestmark = needs("wl-copy", "wl-paste")

REFUSED_ENV = {"XWPE_TEST_FAULT": "clip-handover:1"}
OLD = "OLD_CLIENT_TEXT"
NEW = "NEW_CLIENT_TEXT"
EVENT_S = 10.0


def _selection(xwpe):
    out = subprocess.run(["wl-paste", "-n"], env=xwpe.env, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, timeout=5)
    return out.stdout.decode("utf-8", "replace")


def _other_client_copies(xwpe, text):
    """Another client copies @text; returns once that text is the selection."""
    subprocess.run(["wl-copy", text], env=xwpe.env, stderr=subprocess.DEVNULL, timeout=5)
    wait_for(lambda: _selection(xwpe) == text, "the other client's text to be the selection", EVENT_S)


def _mark_whole_and_copy(xwpe):
    xwpe.key("ctrl+k")
    xwpe.key("x")
    xwpe.key("ctrl+c")


def _saved_when(xwpe, landed, what):
    """The file's text once @landed(text) holds: the Paste has been done."""
    def look():
        xwpe.save()
        text = xwpe.saved_text()
        return text if landed(text) else None
    return wait_for(look, what, EVENT_S)


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_every_paste_after_a_refused_copy_gives_the_own_copy_until_another_client_copies(xwpe):
    _other_client_copies(xwpe, OLD)
    _mark_whole_and_copy(xwpe)
    xwpe.key("ctrl+v")
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: t.count("int main") >= 3, "both Pastes to give the own copy")
    assert OLD not in text, "the other client's old text came at a later Paste: %r" % text[:80]
    assert text.count("int main") == 3, "the own copy was not pasted at each Paste: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_new_copy_of_the_other_client_is_pasted_at_the_next_paste(xwpe):
    _other_client_copies(xwpe, OLD)
    _mark_whole_and_copy(xwpe)
    _other_client_copies(xwpe, NEW)
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: NEW in t or OLD in t or t.count("int main") > 1,
                       "the Paste to bring a text")
    assert NEW in text, "the other client's new copy was not pasted: %r" % text[:80]
    assert OLD not in text
    assert text.count("int main") == 1, "the own copy came over the new one: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_client_that_takes_the_keyboard_and_gives_it_back_does_not_end_the_own_copy(xwpe):
    """The compositor tells the selection again at every keyboard focus; the text is the same."""
    _other_client_copies(xwpe, OLD)
    _mark_whole_and_copy(xwpe)
    _selection(xwpe)                       # wl-paste takes the keyboard and gives it back
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: t.count("int main") > 1 or OLD in t, "the Paste to bring a text")
    assert OLD not in text, "the other client's old text was pasted: %r" % text[:80]
    assert text.count("int main") == 2, "the own copy was not pasted: %r" % text[:80]


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_two_copies_of_the_other_client_after_the_refusal_paste_the_last(xwpe):
    _other_client_copies(xwpe, OLD)
    _mark_whole_and_copy(xwpe)
    _other_client_copies(xwpe, "MIDDLE_TEXT")
    _other_client_copies(xwpe, NEW)
    xwpe.key("ctrl+v")
    text = _saved_when(xwpe, lambda t: NEW in t or t.count("int main") > 1, "the Paste to bring a text")
    assert NEW in text and "MIDDLE_TEXT" not in text, text[:80]
    assert text.count("int main") == 1, "the own copy came over the new one: %r" % text[:80]
