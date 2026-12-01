"""The dump's key count counts the keys the test sent, and nothing else.

The editor tells itself things with codes of its own: a build that ends puts
the window the user was in back on top, and the key wait that noticed it
returns such a code with no key consumed (keys.h, WPE_TOP_CHANGED).  A dump
that counted one of them said the test had sent a key it never wrote, so the
answer to the test's next keys came with a number ahead of them and the
channel reported a key that was split when nothing at all was typed.

The row here raises that notice between two of its own keys: it starts a
build, waits in the editor's trace for the build's end (the moment the window
in front changes), and only then sends its next two keys, as one burst so the
editor takes them back to back.  The dump that answers counts three keys, the
three the row wrote.

Every row drives the editor through ``EditSession``
(tests/edit_model/oracle.py), so each key answers with a dump and a count that
ran ahead raises ``ChannelMiscount`` instead of passing quietly.
"""
import os

import pytest

pytest.importorskip("pyte")

import gui_owner                                    # noqa: E402
from edit_model.oracle import EditSession           # noqa: E402

EXECUTE_MAKE = "\033a"       # Alt-A: run make in the file's folder
DOWN = "\033[B"              # the cursor down, as a terminal sends it
SEED = b"one\ntwo\nthree\nfour\nfive\n"
BUILD_ROWS = [b"NOTICE_ONE", b"NOTICE_TWO"]
# What the editor writes to its trace when a build's waiting rows end: the
# moment the window in front changes, so the notice follows it at once.
BUILD_END_TRACE = "waitline end the build"
# A build this small ends at once; the owner stretches the bound by the scale.
BUILD_END_S = 20
# Where the cursor stands after the two DOWN keys the row sends.
CURSOR_AFTER_TWO_DOWN = (2, 0)


def _build_ended(session):
    """The trace line that says @session's build has ended, waited for.

    The terminal is read on every look, so an editor still writing its build's
    rows is never left blocked on a full one, and the wait's length belongs to
    the owner (gui_owner.wait_for), not to the row: no clock and no sleep of
    the row's own decides how long a build may take."""
    seen = []

    def look():
        session._drain_screen_now()
        seen.extend(session.trace_since_last())
        return next((line for line in seen if BUILD_END_TRACE in line), None)

    return gui_owner.wait_for(look, "%r in the editor's trace" % BUILD_END_TRACE,
                              BUILD_END_S, state_fn=lambda: "\n".join(seen[-20:]))


def _window_named(dump, name):
    """The window of @dump called @name, or None."""
    return next((w for w in dump.windows.values() if w.name == name), None)


# @scenario SC-edit-model-57
def test_a_builds_own_notice_between_two_keys_is_not_counted_as_one(tmp_path):
    """A build ends between two of the row's keys and the editor tells itself
    that the window in front changed: the dump that answers the next keys
    still counts only the keys the row wrote.  A count that took the editor's
    own notice for a key answers ahead of the row, and the channel refuses it
    as a key that was split."""
    with open(os.path.join(str(tmp_path), "Makefile"), "w") as fh:
        fh.write("all:\n\t@printf 'NOTICE_ONE\\nNOTICE_TWO\\n'\n")
    with EditSession(str(tmp_path), SEED, filename="t.c") as s:
        s.send([EXECUTE_MAKE])
        # No key between the build's start and its end: a key sent while the
        # build runs is taken by the build's own loop, and the notice the row
        # is about to provoke would land after it, counting nothing.
        _build_ended(s)
        got = s.send([DOWN, DOWN])
        messages = _window_named(got, "Messages")
        text = _window_named(got, "t.c")
    assert got.seq == 3, got.raw
    assert messages is not None, got.raw
    assert [r for _, r in messages.lines if r in BUILD_ROWS] == BUILD_ROWS, got.raw
    assert text is not None, got.raw
    assert text.cursor == CURSOR_AFTER_TWO_DOWN, got.raw
