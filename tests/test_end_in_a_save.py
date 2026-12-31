"""The end of the editor in the middle of a Save loses no text.

SIGTERM, SIGHUP, a closed terminal and a lost display give the editor a few
seconds to end (WPE_END_GRACE_S).  A Save of a big file onto a slow disk can
need longer, and the Save writes the file in place (that is what keeps its
links, owner, mode and ACLs), so the end could cut the file short and leave
the new text nowhere.  Now a Save looks up from its work: when the end is asked
for, the text of every window with unsaved changes goes to its .ESV first,
whole, and the Save goes on with the time that is left.  A Save that ends takes
its copy away again; one the end cuts leaves it and the next start says so.

The slow disk is the test seam save-slow:N (N milliseconds at every 64 rows of
a window's Save, never of the rescue copy).

Run: tests/.venv/bin/python -m pytest -q tests/test_end_in_a_save.py
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

from test_editor_end import ALT_WINDOW  # noqa: E402
from test_signal_save import wait_for_exit  # noqa: E402
from wpe_driver import ALT, WpeSession, wait_until  # noqa: E402

EXIT_DEADLINE_S = 10
TYPED = "X"
# A Save of this many rows takes about thirty seconds with save-slow:100.
LONG_ROWS = 20000
SLOW_MS = 100
# A Save of this many rows takes about 1.2 seconds with save-slow:30, inside the
# end's five also where each pause lasts twice as long (a loaded macOS runner
# made 77 pauses of 30 ms in five seconds).
SHORT_ROWS = 2560
SHORT_SLOW_MS = 30
# A file of this many rows takes about seven seconds to back up with save-slow:100.
BACKUP_ROWS = 100000
SETTLED_S = 12
CUT_SAYS = "did not end"


def _rows(count):
    return "".join("int v%d;\n" % n for n in range(count))


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


def _slow(ms):
    return {"XWPE_TEST_FAULT": "save-slow:%d" % ms}


def _start_save(w):
    """Type one letter at the top, press File > Save and wait until the editor
    has cut the file to write it again (the copy of the old text is made).

    The short Save is over in a second or two of real time, so the file is
    looked at from the key on: a pause the wait scale stretches comes too late."""
    size = os.path.getsize(w.path)
    w.key(TYPED, delay=0.6)
    w.key(ALT.FILE, delay=0.5)
    w.key_at_his_pace("s", pace=0.05)
    assert wait_until(w, lambda: os.path.getsize(w.path) < size, SETTLED_S,
                      what="the Save to begin writing the file"), "the Save never began"


def _ended_by(w, sig):
    code = wait_for_exit(w, EXIT_DEADLINE_S)
    assert code is not None, "the editor did not end after the signal"
    assert code == -sig, code


def _file_whole_or_copy_has_the_text(folder, name, new_text, old_text):
    """The file is the old text or the new text, whole; or the new text is in
    NAME.ESV.  Return where it was found."""
    text = _read(os.path.join(str(folder), name))
    if text == new_text:
        return "file"
    esv = os.path.join(str(folder), name + ".ESV")
    if os.path.exists(esv) and _read(esv) == new_text:
        return "esv"
    pytest.fail("the file holds %d of %d bytes (the old text is %d) and there is no whole copy of the "
                "text (%s)" % (len(text), len(new_text), len(old_text), sorted(os.listdir(str(folder)))))


def _cut_save_row(tmp_path, sig, rows=LONG_ROWS, slow=SLOW_MS):
    old = _rows(rows)
    with WpeSession(str(tmp_path), old, env_extra=_slow(slow), cols=100) as w:
        _start_save(w)
        assert os.path.getsize(w.path) < len(old) + len(TYPED), "the Save was done at once"
        os.kill(w.proc.pid, sig)
        _ended_by(w, sig)
    return old


# @scenario SC-editor-end-95
def test_sigterm_in_a_long_save_keeps_the_new_text(tmp_path):
    old = _cut_save_row(tmp_path, signal.SIGTERM)
    where = _file_whole_or_copy_has_the_text(tmp_path, "t.c", TYPED + old, old)
    assert where == "esv", "the Save should have been cut by the end's limit"


# @scenario SC-editor-end-96
def test_sighup_in_a_long_save_keeps_the_new_text(tmp_path):
    old = _cut_save_row(tmp_path, signal.SIGHUP)
    _file_whole_or_copy_has_the_text(tmp_path, "t.c", TYPED + old, old)


# @scenario SC-editor-end-97
def test_the_next_start_says_which_save_was_cut_and_where_the_text_is(tmp_path):
    old = _cut_save_row(tmp_path, signal.SIGTERM)
    (tmp_path / "u.c").write_text("int u;\n")
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", wait=1.5, cols=140) as w:
        blob = "\n".join(w.display())
        assert wait_until(w, lambda: CUT_SAYS in "\n".join(w.display()), SETTLED_S,
                          what="the start to say that a Save was cut"), blob
        rows = [row.strip() for row in w.display() if row.strip()]
        shown = "".join("".join(rows).split())
        assert "t.c" in shown and "t.c.ESV" in shown, "\n".join(rows)
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", wait=1.5, cols=140) as w:
        assert CUT_SAYS not in "\n".join(w.display()), "the same note was told twice"


# @scenario SC-editor-end-98
def test_a_second_window_with_unsaved_text_is_kept_too(tmp_path):
    """The slow Save is of t.c; b.c holds typed text no Save has touched.  Both
    texts are in their .ESV before the end's limit."""
    old = _rows(LONG_ROWS)
    (tmp_path / "b.c").write_text("int b;\n")
    with WpeSession(str(tmp_path), old, args=("b.c",), env_extra=_slow(SLOW_MS), cols=100) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key("Y", delay=0.4)
        w.key(ALT_WINDOW % 2, delay=0.5)
        _start_save(w)
        os.kill(w.proc.pid, signal.SIGTERM)
        _ended_by(w, signal.SIGTERM)
    assert _read(tmp_path / "b.c.ESV") == "Yint b;\n"
    _file_whole_or_copy_has_the_text(tmp_path, "t.c", TYPED + old, old)


# @scenario SC-editor-end-99
def test_with_no_room_for_the_copy_the_next_start_says_so(tmp_path):
    """The folder cannot take the rescue copy.  The note says no copy was
    written and that the backup holds the text from before."""
    old = _rows(LONG_ROWS)
    extra = _slow(SLOW_MS)
    extra["XWPE_TEST_FAULT"] += ",rescue-no-room:1"
    with WpeSession(str(tmp_path), old, env_extra=extra, cols=100) as w:
        _start_save(w)
        os.kill(w.proc.pid, signal.SIGTERM)
        _ended_by(w, signal.SIGTERM)
    assert not os.path.exists(str(tmp_path / "t.c.ESV"))
    assert _read(tmp_path / "t.bak") == old
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", wait=1.5, cols=140) as w:
        assert wait_until(w, lambda: "no copy" in "\n".join(w.display()), SETTLED_S,
                          what="the start to say that no copy was written"), "\n".join(w.display())


# @scenario SC-editor-end-100
def test_a_save_that_ends_in_time_takes_its_copy_away(tmp_path):
    """The end is asked for while the Save writes, and the Save needs one of the
    five seconds: the file is whole, no .ESV is left and the next start has
    nothing to say."""
    old = _rows(SHORT_ROWS)
    with WpeSession(str(tmp_path), old, env_extra=_slow(SHORT_SLOW_MS), cols=100) as w:
        _start_save(w)
        assert os.path.getsize(w.path) < len(old) + len(TYPED), "the Save was done at once"
        os.kill(w.proc.pid, signal.SIGTERM)
        _ended_by(w, signal.SIGTERM)
    assert _read(tmp_path / "t.c") == TYPED + old
    assert not os.path.exists(str(tmp_path / "t.c.ESV")), sorted(os.listdir(str(tmp_path)))
    (tmp_path / "u.c").write_text("int u;\n")
    with WpeSession(str(tmp_path), "int u;\n", filename="u.c", wait=1.5, cols=140) as w:
        assert CUT_SAYS not in "\n".join(w.display())


# @scenario SC-editor-end-101
def test_the_end_during_the_backup_copy_keeps_the_new_text(tmp_path):
    """The end arrives while the old text is still being copied to the .bak.
    The moment is the event that the .bak has appeared (the copy has begun
    and the file is not cut yet).  The promise is that the new text is safe in
    one of the places it may be: the file or the saved copy."""
    old = _rows(BACKUP_ROWS)
    with WpeSession(str(tmp_path), old, env_extra=_slow(SLOW_MS), cols=100) as w:
        w.key(TYPED, delay=0.6)
        w.key(ALT.FILE, "s", delay=0.0)
        assert wait_until(w, lambda: os.path.exists(str(tmp_path / "t.bak")), SETTLED_S,
                          what="the backup copy to begin"), "the backup never began"
        os.kill(w.proc.pid, signal.SIGTERM)
        _ended_by(w, signal.SIGTERM)
    _file_whole_or_copy_has_the_text(tmp_path, "t.c", TYPED + old, old)
