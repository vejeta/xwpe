"""What Alt-X asks and does: one question, then the end.

The quit asks once, before anything is ended, about everything the editor
holds (unsaved windows, an unwritten project list).  A single unsaved file
keeps the box it has always had; anything else is one box with three buttons
that say what they do: "Save all and quit", "Quit without saving", "Cancel".
Cancel and Esc keep the editor exactly as it was.

Run: tests/.venv/bin/python -m pytest -q tests/test_editor_end.py
"""
import os

import pytest

pytest.importorskip("pyte")

from mode_premise import file_mode_is_obeyed  # noqa: E402
from test_editor_end_evidence import (  # noqa: E402
    ASK_S, EDITOR_END_S, ESC, ENTER, SETTLED_S, THREE_SEEDS, _blob, _file_text,
    _premise, _question, _windows_open, _written)
from test_child_ends import _open_file  # noqa: E402
from test_project_windows import (  # noqa: E402
    PRJ_TEXT, _open_d_prj, _screen_text, _session)
from test_pipe_window import (  # noqa: E402
    F2, PIPE_ENV, SAVE_AS_BOX, SEED as PIPE_SEED, _name_into_box,
    _text_of, _wait_said)
from wpe_driver import ALT, WpeSession, wait_until  # noqa: E402

TRACE = "ui.trace"
ASK_LINE = "endwork ask kinds="
SAVE_ALL = "Save all and quit"
QUIT_NOW = "Quit without saving"
CANCEL = "Cancel"
OLD_BOX = "NOT saved!"
MANY_COLS = 100
NOT_A_FILE = "This window is not a file:"   # the status row, with the key that saves it
ALT_X = "\033x"


def _trace_lines(tmp_path):
    """What the editor's trace holds, one string per line."""
    try:
        with open(str(tmp_path / TRACE)) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _asks(tmp_path):
    """The `endwork ask` lines of the trace: one per question shown."""
    return [line for line in _trace_lines(tmp_path) if ASK_LINE in line]


def _session3(tmp_path, env=None, cols=MANY_COLS, rows=None):
    """A session with a.c, b.c and c.c open and changed (a '1', '2' and '3'
    typed in front of each), on a screen of @cols columns."""
    for name, seed, _key in THREE_SEEDS[1:]:
        (tmp_path / name).write_text(seed)
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE)}
    if env:
        extra.update(env)
    size = {} if rows is None else {"rows": rows}
    return WpeSession(str(tmp_path), THREE_SEEDS[0][1],
                      filename=THREE_SEEDS[0][0], wait=1.5, env_extra=extra,
                      cols=cols, **size)


def _change_three(w):
    """Open the other two files and type the row's letter into each."""
    names = tuple(name for name, _seed, _key in THREE_SEEDS)
    for name, _seed, key in THREE_SEEDS:
        if name != names[0]:
            _open_file(w, name)
        w.key(key, delay=0.4)
    _premise(_windows_open(w, names) == list(names),
             "the row needs three open windows:\n%s" % _blob(w))
    return names


def _quit_box(w):
    """Quit from the menu and wait for the box that names its buttons."""
    w.menu(ALT.FILE, "q", delay=0.0)
    _premise(wait_until(w, lambda: SAVE_ALL in _blob(w), ASK_S,
                        what="the quit box"),
             "the quit box never came:\n%s" % _blob(w))


def _typed_text(name):
    """What a file holds once the row typed its letter in front."""
    for entry, seed, key in THREE_SEEDS:
        if entry == name:
            return key + seed
    raise KeyError(name)


# @scenario SC-editor-end-01
@pytest.mark.parametrize("answer", ["yes", "no", "esc"])
def test_one_unsaved_file_keeps_its_old_box(tmp_path, answer):
    """One unsaved file, Quit: the box the editor always had, word for word.
    Yes writes the file and ends, No ends and writes nothing, Esc stays."""
    seed = "int main(void){return 0;}\n"
    keys = {"yes": "y", "no": "n", "esc": ESC}
    with WpeSession(str(tmp_path), seed, wait=1.5) as w:
        w.key("X", delay=0.4)
        w.menu(ALT.FILE, "q", delay=0.0)
        _premise(_question(w), "no question came:\n%s" % _blob(w))
        blob = _blob(w)
        assert "File t.c NOT saved!" in blob \
            and "Do you want to save File ?" in blob, blob
        assert SAVE_ALL not in blob, "the list box was shown for one file:\n" + blob
        w.key(keys[answer], delay=0.4)
        if answer == "esc":
            assert w.alive() and "t.c" in _blob(w), _blob(w)
            assert (tmp_path / "t.c").read_text() == seed
            return
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    expected = "X" + seed if answer == "yes" else seed
    assert (tmp_path / "t.c").read_text() == expected


# @scenario SC-editor-end-02
def test_save_all_writes_three_files_and_ends(tmp_path):
    """Three unsaved files, Quit, S: one question, three files written, exit 0.
    The box names its three buttons and they all fit the screen."""
    with _session3(tmp_path) as w:
        names = _change_three(w)
        _quit_box(w)
        blob = _blob(w)
        assert QUIT_NOW in blob and CANCEL in blob, blob
        row = [line for line in w.display(drain=0) if SAVE_ALL in line][0]
        assert QUIT_NOW in row and CANCEL in row and len(row.rstrip()) <= MANY_COLS, row
        w.key("s", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert len(_asks(tmp_path)) == 1, _trace_lines(tmp_path)
    for name in names:
        assert _file_text(tmp_path, name) == _typed_text(name), name


# @scenario SC-editor-end-03
def test_quit_without_saving_writes_nothing(tmp_path):
    """Three unsaved files, Quit, Q: no file changed, no .ESV, exit 0."""
    with _session3(tmp_path) as w:
        _change_three(w)
        _quit_box(w)
        w.key("q", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert not _written(tmp_path), _written(tmp_path)
    assert not [n for n in os.listdir(str(tmp_path)) if n.endswith(".ESV")]


# @scenario SC-editor-end-04
def test_esc_at_the_box_keeps_everything(tmp_path):
    """Three unsaved files, Quit, Esc: three windows, nothing written, no new
    file, and the editor still answers."""
    with _session3(tmp_path) as w:
        names = _change_three(w)
        before = sorted(os.listdir(str(tmp_path)))
        _quit_box(w)
        w.key(ESC, delay=0.4)
        left = _windows_open(w, names)
        assert w.alive() and left == list(names), _blob(w)
        assert SAVE_ALL not in _blob(w), _blob(w)
        assert not _written(tmp_path), _written(tmp_path)
        assert sorted(os.listdir(str(tmp_path))) == before


# @scenario SC-editor-end-05
def test_enter_saves_when_only_unsaved_work_is_pending(tmp_path):
    """Nothing but unsaved text is pending: Enter is the button that loses
    nothing, "Save all and quit"."""
    with _session3(tmp_path) as w:
        names = _change_three(w)
        _quit_box(w)
        w.key(ENTER, delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    for name in names:
        assert _file_text(tmp_path, name) == _typed_text(name), name


# @scenario SC-editor-end-06
def test_a_read_only_file_keeps_the_editor(tmp_path):
    """Three unsaved files, b.c cannot be written, Quit, S: the write owner's
    box names it, the editor stays, a.c and c.c were written and are no longer
    pending."""
    for name, seed, _key in THREE_SEEDS[1:]:
        (tmp_path / name).write_text(seed)
    file_mode_is_obeyed(str(tmp_path), 0o400, os.O_WRONLY)
    with _session3(tmp_path) as w:
        names = _change_three(w)
        os.chmod(str(tmp_path / "b.c"), 0o400)
        try:
            _quit_box(w)
            w.key("s", delay=0.4)
            assert wait_until(w, lambda: "b.c" in _blob(w) and
                              SAVE_ALL not in _blob(w), SETTLED_S,
                              what="the refusal"), _blob(w)
            said = _blob(w)
            w.key(ESC, delay=0.6)
            assert w.alive() and _windows_open(w, names) == list(names), _blob(w)
        finally:
            os.chmod(str(tmp_path / "b.c"), 0o600)
        assert _file_text(tmp_path, "a.c") == _typed_text("a.c"), said
        assert _file_text(tmp_path, "c.c") == _typed_text("c.c"), said
        assert _file_text(tmp_path, "b.c") == "int b;\n", said
        assert len(_asks(tmp_path)) == 1, _trace_lines(tmp_path)


# @scenario SC-editor-end-07
def test_a_window_without_a_file_keeps_the_editor(tmp_path):
    """A changed window from a pipe and a changed file, Quit, S: the file is
    written, the editor stays, no box opens, and the status row says the
    window is not a file."""
    (tmp_path / "b.c").write_text("int b;\n")
    kept = tmp_path / "kept.txt"
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE)}
    extra.update(PIPE_ENV)
    with WpeSession(str(tmp_path), PIPE_SEED, wait=1.5, env_extra=extra,
                    cols=MANY_COLS) as w:
        # The first window becomes a file by Save As, then changes again; the
        # second window, opened later, is a pipe window with a change.
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=False, delay=1.0)
        _wait_said(w, SAVE_AS_BOX)
        _name_into_box(w, "kept.txt")
        _premise(wait_until(w, lambda: _text_of(kept) == "X" + PIPE_SEED,
                            SETTLED_S, what="Save As"), _blob(w))
        w.key("Z", delay=0.4)
        _open_file(w, "b.c")
        w.key("Y", delay=0.4)
        _quit_box(w)
        assert "2 files have unsaved changes" in _blob(w), _blob(w)
        w.key("s", delay=0.4)
        assert wait_until(w, lambda: NOT_A_FILE in _blob(w), SETTLED_S,
                          what="the status row"), _blob(w)
        blob = _blob(w)
        assert w.alive() and SAVE_ALL not in blob and SAVE_AS_BOX not in blob, blob
        assert _text_of(kept) == "XZ" + PIPE_SEED, _text_of(kept)
        # The editor still answers: the window that is left asks its own
        # question, which an editor that went on to end could not.
        w.menu(ALT.FILE, "q", delay=0.0)
        assert _question(w), _blob(w)
        w.key(ESC, delay=0.4)
    assert (tmp_path / "b.c").read_text() == "int b;\n"


def _dirty_project(w, tmp_path):
    """Open d.prj and delete a member while the file refuses the write, so
    the project window holds a list the file does not."""
    prj = tmp_path / "d.prj"
    _open_d_prj(w)
    os.chmod(str(prj), 0o400)
    try:
        w.key("\033d", delay=1.5)
        w.key(ESC, delay=1.0)
    finally:
        os.chmod(str(prj), 0o600)
    _premise("Project: d.prj" in _screen_text(w), "the project window is not open")
    _premise(prj.read_text() == PRJ_TEXT, "the refused write changed the file")


# @scenario SC-editor-end-08
@pytest.mark.parametrize("answer", ["save", "quit"])
def test_an_unwritten_project_list_follows_the_answer(tmp_path, answer):
    """A project list the file does not hold yet: the quit names it. S writes
    the list, Q leaves the project file as it was."""
    file_mode_is_obeyed(str(tmp_path), 0o400, os.O_WRONLY)
    with _session(tmp_path, args=()) as w:
        _dirty_project(w, tmp_path)
        w.key(ALT_X, delay=0.0)         # the project window's own Quit
        assert wait_until(w, lambda: "project list has unsaved" in _blob(w),
                          ASK_S, what="the quit box"), _blob(w)
        w.key("s" if answer == "save" else "q", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    text = (tmp_path / "d.prj").read_text()
    if answer == "save":
        assert "extra.c" not in text, text
    else:
        assert text == PRJ_TEXT, text


NARROW = (66, 58, 40)           # screens the three buttons in one row do not fit
SHORT_ROWS = (10, 8)            # lines: the stacked buttons do not fit the lower one


def _session_args3(tmp_path, cols=MANY_COLS, rows=None):
    """A session of @cols columns with a.c, b.c and c.c opened from the
    command line (the File Manager does not fit a screen that small)."""
    for name, seed, _key in THREE_SEEDS:
        (tmp_path / name).write_text(seed)
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE)}
    size = {} if rows is None else {"rows": rows}
    return WpeSession(str(tmp_path), THREE_SEEDS[2][1], filename="c.c",
                      args=("a.c", "b.c"), wait=1.5, env_extra=extra,
                      cols=cols, **size)


def _change_by_number(w):
    """Type the row's letter into windows 1, 2 and 3, and name them."""
    for number, (name, _seed, key) in enumerate(THREE_SEEDS, start=1):
        w.key(ALT_WINDOW % number, delay=0.5)
        w.key(key, delay=0.4)
    return tuple(name for name, _seed, _key in THREE_SEEDS)


# @scenario SC-editor-end-18
@pytest.mark.parametrize("cols", NARROW)
def test_the_box_answers_on_a_narrow_screen(tmp_path, cols):
    """Three changed files at 66, 58 and 40 columns, Quit: the line and the
    three buttons are all on the screen, and S writes the files and ends."""
    with _session_args3(tmp_path, cols=cols) as w:
        names = _change_by_number(w)
        _quit_box(w)
        blob = _blob(w)
        assert "3 files" in blob and QUIT_NOW in blob and CANCEL in blob, blob
        w.key("s", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    for name in names:
        assert _file_text(tmp_path, name) == _typed_text(name), name


# @scenario SC-editor-end-19
@pytest.mark.parametrize("rows", SHORT_ROWS)
def test_the_box_answers_on_a_short_screen(tmp_path, rows):
    """Three changed files on a screen of 10 and of 8 lines: the box may be
    cut, and S still writes the files and ends."""
    with _session_args3(tmp_path, rows=rows) as w:
        names = _change_by_number(w)
        w.menu(ALT.FILE, "q", delay=0.0)
        assert wait_until(w, lambda: "Quit xwpe?" in _blob(w) or
                          SAVE_ALL in _blob(w), ASK_S, what="the quit box"), _blob(w)
        w.key("s", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    for name in names:
        assert _file_text(tmp_path, name) == _typed_text(name), name


# @scenario SC-editor-end-20
def test_a_resize_under_the_box_does_not_ask_again(tmp_path):
    """The box opened on a narrow screen cuts its line to "and 2 more"; the
    screen is widened and S pressed: the work is the work the user saw, so the
    answer stands, one question was asked and the files are written."""
    with _session_args3(tmp_path, cols=NARROW[0]) as w:
        names = _change_by_number(w)
        _quit_box(w)
        assert "and 2 more" in _blob(w), _blob(w)
        w.resize(MANY_COLS, 24)
        w.key("s", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert len(_asks(tmp_path)) == 1, _trace_lines(tmp_path)
    for name in names:
        assert _file_text(tmp_path, name) == _typed_text(name), name


NEW_TEXTS = ("new0", "new1", "new2")
NO_NAME_SAYS = "has no name"
ALT_WINDOW = "\033%d"           # Alt-1, Alt-2, ...: the window of that number


def _new_windows(w, texts):
    """Open one File > New window for each of @texts and type it in."""
    for text in texts:
        w.key(ALT.FILE, "n", delay=0.9)
        w.key(text, delay=0.6)


def _unnamed_files(folder):
    """The files below @folder that a write of a window with no name would
    have made: Noname and its backup."""
    return sorted(n for n in os.listdir(str(folder)) if n.startswith("Noname"))


def _window_shows(w, number, text):
    """True when window @number shows @text on screen."""
    w.key(ALT_WINDOW % number, delay=0.6)
    return text in _blob(w)


# @scenario SC-editor-end-13
def test_three_unnamed_windows_are_never_written_over_each_other(tmp_path):
    """A changed file and File > New three times, new0, new1 and new2 typed,
    Quit, S: the file is written, the editor stays, no file Noname (or its
    backup) is on disk, the status row says the window has no name, and every
    window still holds its text."""
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=MANY_COLS) as w:
        w.key("X", delay=0.4)
        _new_windows(w, NEW_TEXTS)
        _quit_box(w)
        assert "4 files have unsaved changes" in _blob(w), _blob(w)
        w.key("s", delay=0.4)
        assert wait_until(w, lambda: NO_NAME_SAYS in _blob(w), SETTLED_S,
                          what="the status row"), _blob(w)
        assert w.alive() and SAVE_ALL not in _blob(w), _blob(w)
        assert _unnamed_files(tmp_path) == [], _unnamed_files(tmp_path)
        for number, text in enumerate(NEW_TEXTS, start=2):
            assert _window_shows(w, number, text), (number, _blob(w))
        assert (tmp_path / "t.c").read_text() == "Xint a;\n"


# @scenario SC-editor-end-14
def test_an_unnamed_window_beside_two_named_files_keeps_only_itself(tmp_path):
    """One unnamed window and two changed named files, Quit, S: the files are
    written, the unnamed window is not, the editor stays with it in front."""
    for name, seed, _key in THREE_SEEDS[1:]:
        (tmp_path / name).write_text(seed)
    with _session3(tmp_path) as w:
        _change_three(w)
        _new_windows(w, ("lost?",))
        _quit_box(w)
        w.key("s", delay=0.4)
        assert wait_until(w, lambda: NO_NAME_SAYS in _blob(w), SETTLED_S,
                          what="the status row"), _blob(w)
        assert w.alive() and "lost?" in _blob(w), _blob(w)
        for name, _seed, _key in THREE_SEEDS:
            assert _file_text(tmp_path, name) == _typed_text(name), name
        assert _unnamed_files(tmp_path) == [], _unnamed_files(tmp_path)


# @scenario SC-editor-end-15
def test_one_unnamed_window_asks_for_a_name_and_keeps_an_existing_noname(tmp_path):
    """A file Noname the user never opened, one new window typed in, Quit with
    the old box, Yes: the file Noname is not replaced, the editor stays and
    the window keeps its text."""
    (tmp_path / "Noname").write_text("not mine\n")
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=MANY_COLS) as w:
        _new_windows(w, ("typed",))
        w.menu(ALT.FILE, "q", delay=0.0)
        assert _question(w), _blob(w)
        w.key("y", delay=0.4)
        assert wait_until(w, lambda: NO_NAME_SAYS in _blob(w), SETTLED_S,
                          what="the status row"), _blob(w)
        assert w.alive() and "typed" in _blob(w), _blob(w)
        assert (tmp_path / "Noname").read_text() == "not mine\n"
        assert _unnamed_files(tmp_path) == ["Noname"], _unnamed_files(tmp_path)


# @scenario SC-editor-end-16
def test_save_all_does_not_write_unnamed_windows_over_each_other(tmp_path):
    """File > Save All with two new windows typed in writes no file Noname."""
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5, cols=MANY_COLS) as w:
        _new_windows(w, NEW_TEXTS[:2])
        w.menu(ALT.FILE, "l", delay=1.0)
        assert wait_until(w, lambda: NO_NAME_SAYS in _blob(w), SETTLED_S,
                          what="the status row"), _blob(w)
        assert _unnamed_files(tmp_path) == [], _unnamed_files(tmp_path)
        for number, text in enumerate(NEW_TEXTS[:2], start=2):
            assert _window_shows(w, number, text), (number, _blob(w))


# @scenario SC-editor-end-17
def test_two_windows_of_one_file_are_not_written_over_each_other(tmp_path):
    """A file and a hard link to it are two windows with different changes.
    Quit, S: the first is written, the second is not and keeps its text, the
    editor stays and the status row says the file changed since the window
    read it."""
    (tmp_path / "a.c").write_text("int a;\n")
    os.link(str(tmp_path / "a.c"), str(tmp_path / "b.c"))
    with WpeSession(str(tmp_path), "int a;\n", filename="a.c", wait=1.5,
                    cols=MANY_COLS) as w:
        w.key("X", delay=0.4)
        _open_file(w, "b.c")
        w.key("Y", delay=0.4)
        _quit_box(w)
        assert "2 files have unsaved changes" in _blob(w), _blob(w)
        w.key("s", delay=0.4)
        assert wait_until(w, lambda: "changed since this window read it" in _blob(w), SETTLED_S,
                          what="the status row"), _blob(w)
        assert w.alive() and "Yint a;" in _blob(w), _blob(w)
    assert (tmp_path / "a.c").read_text() == "Xint a;\n"
    assert (tmp_path / "b.c").read_text() == "Xint a;\n"


def _project_session_traced(tmp_path):
    """The project session of test_project_windows, with the editor's trace."""
    for fn in ("extra.c", "util.c"):
        (tmp_path / fn).write_text("int x;\n")
    (tmp_path / "d.prj").write_text(PRJ_TEXT)
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE)}
    return WpeSession(str(tmp_path), "int main(void){return 0;}\n", filename="t.c",
                      wait=2.0, env_extra=extra, cols=100, rows=30)


# @scenario SC-editor-end-21
def test_a_refused_project_list_is_one_question_and_keeps_the_editor(tmp_path):
    """The project list is unsaved and its file refuses the write: Quit, S shows
    the writer's box and the editor stays.  The refusal is the answer: exactly
    one question was asked, not a second one because the list is still
    pending."""
    file_mode_is_obeyed(str(tmp_path), 0o400, os.O_WRONLY)
    prj = tmp_path / "d.prj"
    with _project_session_traced(tmp_path) as w:
        _dirty_project(w, tmp_path)
        os.chmod(str(prj), 0o400)
        try:
            w.key(ALT_X, delay=0.0)
            assert wait_until(w, lambda: "project list has unsaved" in _blob(w),
                              ASK_S, what="the quit box"), _blob(w)
            w.key("s", delay=2.0)
            said = _screen_text(w)
            w.key(ESC, delay=1.5)
            after = _screen_text(w)
            assert w.alive(), after
            asks = len(_asks(tmp_path))
        finally:
            os.chmod(str(prj), 0o600)
    assert "Cannot write" in said and "still in its window" in said, said
    assert "Project: d.prj" in after, after
    assert asks == 1, _trace_lines(tmp_path)


BASKET_LINE = "Empty the wastebasket (1 entry)"
DELETE_AT_EXIT_RC = "[General]\nOptions1 : 4196\n"   # the default file options, "delete at exit"


def _basket(tmp_path):
    """The wastebasket below the session's HOME, with one entry in it."""
    basket = tmp_path / ".wastebasket"
    basket.mkdir()
    (basket / "old.txt").write_text("gone\n")
    return basket


def _entries(basket):
    """The names the wastebasket holds, [] when it is not there."""
    try:
        return sorted(os.listdir(str(basket)))
    except OSError:
        return []


# @scenario SC-editor-end-09
def test_the_wastebasket_check_box_is_off_and_keeps_the_entries(tmp_path):
    """Entries in the wastebasket and the option "prompt": Quit shows the box
    with the check box off, and Quit without ticking it ends the editor and
    leaves every entry."""
    basket = _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        w.menu(ALT.FILE, "q", delay=0.0)
        assert wait_until(w, lambda: BASKET_LINE in _blob(w), ASK_S,
                          what="the quit box"), _blob(w)
        assert "Delete Directory" not in _blob(w), _blob(w)
        w.key("q", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert _entries(basket) == ["old.txt"]


# @scenario SC-editor-end-10
def test_the_wastebasket_is_emptied_after_the_answer_not_before(tmp_path):
    """The check box ticked (E) and Quit: the entries are still there while
    the box is open and gone once the editor has ended."""
    basket = _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        w.menu(ALT.FILE, "q", delay=0.0)
        assert wait_until(w, lambda: BASKET_LINE in _blob(w), ASK_S,
                          what="the quit box"), _blob(w)
        w.key("e", delay=0.4)
        assert _entries(basket) == ["old.txt"]
        w.key("q", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert _entries(basket) == []


# @scenario SC-editor-end-11
def test_delete_at_exit_asks_nothing_and_empties_the_wastebasket(tmp_path):
    """The option "delete at exit" and nothing else pending: no box, the
    entries are removed as the editor ends."""
    basket = _basket(tmp_path)
    (tmp_path / "xwperc").write_text(DELETE_AT_EXIT_RC)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        w.menu(ALT.FILE, "q", delay=0.0)
        code = w.ended_within(EDITOR_END_S)
        assert BASKET_LINE not in _blob(w), _blob(w)
    assert code == 0, code
    assert _entries(basket) == []


# @scenario SC-editor-end-12
def test_a_changed_file_and_the_wastebasket_are_one_box(tmp_path):
    """An unsaved file and entries in the wastebasket: one box with both,
    and Save all and quit writes the file and leaves the entries."""
    basket = _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        w.key("X", delay=0.4)
        w.menu(ALT.FILE, "q", delay=0.0)
        assert wait_until(w, lambda: BASKET_LINE in _blob(w), ASK_S,
                          what="the quit box"), _blob(w)
        assert "1 file has unsaved changes" in _blob(w), _blob(w)
        w.key("s", delay=0.4)
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert (tmp_path / "t.c").read_text() == "Xint a;\n"
    assert _entries(basket) == ["old.txt"]
