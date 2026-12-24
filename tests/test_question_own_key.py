"""A question the user opens with his own key answers a new press at once.

Only a key still held from before the box opened is not an answer.  On the
terminal a held key arrives as a series of equal keys a few milliseconds
apart, so the first key in the box that is the key that opened it, with another
equal one behind it, is dropped with the series and the box says so; a single
press of that key answers.  Any other key answers at once.  Rows here are the
other side of tests/test_question_typeahead.py: the answers that must not be
lost (a row of "Replace this occurrence?", an Enter on "Overwrite it?" and on
a box that only says something, Tab to No and Enter), the held key, and the
first-run "Which keys do you want?" that opens by itself.
"""
import os

import pytest

pytest.importorskip("pyte")

from edit_model.oracle import ENTER, F2, EditSession, alt  # noqa: E402
from gui_owner import wait_for  # noqa: E402
from test_question_typeahead import (CONFIRM_ASK, CTRL_W, OLD_TEXT, OVERWRITE_ASK,  # noqa: E402
                                     SEED_TEXT, WAIT_S, _blob, _next_dump)

HELD_WORDS = "Let go of the key first"
TAB = "\t"


def _read(path):
    with open(path) as fh:
        return fh.read()


def test_a_row_of_confirmations_answered_with_pauses_is_all_taken(tmp_path):
    """Four hits, a y for each pressed after the box showed: every one is a
    new press of the key that answered the box before, and all four are replaced."""
    with EditSession(str(tmp_path), "a\na\na\na\n") as s:
        d = s.send([alt("s"), "r", "a", alt("n"), "b", alt("a")])
        assert d.ctx == "message" and CONFIRM_ASK in _blob(s), _blob(s)
        for _ in range(4):
            s.send(["y"])
        assert CONFIRM_ASK not in _blob(s), "a confirmation lost its y:\n" + _blob(s)
        s.send([ENTER, F2])
        assert s.disk() == b"b\nb\nb\nb\n", s.disk()


def test_a_held_key_dropped_by_the_box_is_not_typed_into_the_file(tmp_path):
    """The series of a held Enter is dropped by the box, Esc keeps the file,
    and a letter typed then is the only thing his text gets: none of the held
    Enters waits behind the box and breaks a line."""
    work = str(tmp_path)
    target = os.path.join(work, "x.c")
    with open(target, "w") as fh:
        fh.write(OLD_TEXT)
    with EditSession(work, SEED_TEXT) as s:
        os.write(s.master_fd, (alt("f") + "a").encode())
        _next_dump(s, lambda d: d.ctx == "filemanager", "the Save As manager")
        os.write(s.master_fd, ("x.c" + ENTER).encode())
        _next_dump(s, lambda d: d.ctx == "message" and OVERWRITE_ASK in _blob(s),
                   "the overwrite question", WAIT_S)
        os.write(s.master_fd, (ENTER * 4).encode())
        _next_dump(s, lambda d: d.ctx == "message" and HELD_WORDS in _blob(s),
                   "the box to say the key is held", WAIT_S)
        for keys, ctx in ((alt("n"), "the question to close"), ("\033", "the manager to close")):
            left = s.last.ctx
            os.write(s.master_fd, keys.encode())
            _next_dump(s, lambda d, left=left: d.ctx != left, ctx, WAIT_S)
        os.write(s.master_fd, ("z" + F2).encode())      # raw: a stray Enter is not one of the keys a row sends
        wait_for(lambda: s.disk() != SEED_TEXT.encode() or None, "the save", WAIT_S)
        assert s.disk() == b"z" + SEED_TEXT.encode(), "a held Enter went into the text: %r" % s.disk()
    assert _read(target) == OLD_TEXT


def test_a_held_enter_that_arrives_before_the_box_is_drawn_leaves_no_empty_lines(tmp_path):
    """The Enter that submits the Save As name is held down, and its repeats
    reach the editor in the same breath as the first: before the question is
    on the screen.  The first is his, the repeats are the key repeating, so
    none of them waits behind the box and breaks a line of his text."""
    work = str(tmp_path)
    target = os.path.join(work, "x.c")
    with open(target, "w") as fh:
        fh.write(OLD_TEXT)
    with EditSession(work, SEED_TEXT) as s:
        os.write(s.master_fd, (alt("f") + "a").encode())
        _next_dump(s, lambda d: d.ctx == "filemanager", "the Save As manager")
        os.write(s.master_fd, ("x.c" + ENTER * 5).encode())    # the name, and Enter held: five in a row
        _next_dump(s, lambda d: d.ctx == "message" and OVERWRITE_ASK in _blob(s),
                   "the overwrite question", WAIT_S)
        for keys, ctx in ((alt("n"), "the question to close"), ("\033", "the manager to close")):
            left = s.last.ctx
            os.write(s.master_fd, keys.encode())
            _next_dump(s, lambda d, left=left: d.ctx != left, ctx, WAIT_S)
        os.write(s.master_fd, ("z" + F2).encode())
        wait_for(lambda: s.disk() != SEED_TEXT.encode() or None, "the save", WAIT_S)
        assert s.disk() == b"z" + SEED_TEXT.encode(), "a held Enter went into the text: %r" % s.disk()
    assert _read(target) == OLD_TEXT


def test_enter_on_the_overwrite_question_answers_it(tmp_path):
    """Save As over a file that exists: the Enter that submitted the name
    opened the box, and a new Enter on its focused button answers it."""
    work = str(tmp_path)
    target = os.path.join(work, "x.c")
    with open(target, "w") as fh:
        fh.write(OLD_TEXT)
    with EditSession(work, SEED_TEXT) as s:
        os.write(s.master_fd, (alt("f") + "a").encode())
        _next_dump(s, lambda d: d.ctx == "filemanager", "the Save As manager")
        os.write(s.master_fd, ("x.c" + ENTER).encode())
        _next_dump(s, lambda d: d.ctx == "message" and OVERWRITE_ASK in _blob(s),
                   "the overwrite question", WAIT_S)
        os.write(s.master_fd, ENTER.encode())
        _next_dump(s, lambda d: d.ctx != "message", "the Enter to answer the question")
        wait_for(lambda: _read(target) == SEED_TEXT or None,
                 "the file written by the Enter that answered Yes", WAIT_S)


def test_enter_dismisses_the_not_found_box(tmp_path):
    """A search that finds nothing says so; the Enter that started it is spent,
    and a new Enter takes the box away."""
    with EditSession(str(tmp_path), SEED_TEXT) as s:
        os.write(s.master_fd, (alt("s") + "f" + "zzzz" + ENTER).encode())
        _next_dump(s, lambda d: d.ctx == "message", "the not-found box")
        os.write(s.master_fd, ENTER.encode())
        _next_dump(s, lambda d: d.ctx != "message", "the box to go away")


def test_tab_to_no_then_enter_answers_no(tmp_path):
    """Ctrl-W over an edited file: Tab moves to No, Enter on it gives the edits
    up.  The Tab is a different key from the one that opened the box, so
    nothing it does is held back."""
    with EditSession(str(tmp_path), SEED_TEXT) as s:
        s.send(["X"])
        os.write(s.master_fd, CTRL_W.encode())
        _next_dump(s, lambda d: d.ctx == "message", "the close question")
        os.write(s.master_fd, TAB.encode())
        os.write(s.master_fd, ENTER.encode())
        _next_dump(s, lambda d: d.ctx != "message", "the question to close")
        assert s.disk() == SEED_TEXT.encode()


def test_the_key_that_opened_the_box_still_held_does_not_answer_it(tmp_path):
    """The Enter that submitted the Save As name, held down: the series of
    Enter it keeps sending does not answer "Overwrite it?" and the box says
    so; the same key pressed once more later does."""
    work = str(tmp_path)
    target = os.path.join(work, "x.c")
    with open(target, "w") as fh:
        fh.write(OLD_TEXT)
    with EditSession(work, SEED_TEXT) as s:
        os.write(s.master_fd, (alt("f") + "a").encode())
        _next_dump(s, lambda d: d.ctx == "filemanager", "the Save As manager")
        os.write(s.master_fd, ("x.c" + ENTER).encode())
        _next_dump(s, lambda d: d.ctx == "message" and OVERWRITE_ASK in _blob(s),
                   "the overwrite question", WAIT_S)
        os.write(s.master_fd, (ENTER * 4).encode())     # the key still held: a series
        _next_dump(s, lambda d: d.ctx == "message" and HELD_WORDS in _blob(s),
                   "the box to say the key is held", WAIT_S)
        with open(target) as fh:
            assert fh.read() == OLD_TEXT, "a held Enter replaced the file"
        os.write(s.master_fd, ENTER.encode())           # a new press
        _next_dump(s, lambda d: d.ctx != "message", "the question to close")
        wait_for(lambda: _read(target) == SEED_TEXT or None,
                 "the file written by the new press that answered Yes", WAIT_S)
