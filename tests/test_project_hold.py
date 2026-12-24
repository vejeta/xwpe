"""The open project is a file the editor holds: the file under its name is not
read or written in silence when it is another file.

A checkout, vim and sed -i save by renaming, and a link can be put at the
name, so the file at the project's name can stop being the file the editor
read as the project.  The editor then asks one question and leaves the other
file alone on No.  The rows drive the terminal editor as `wpe`.

Run: tests/.venv/bin/python -m pytest -q tests/test_project_hold.py
"""

import os
import stat

import pytest

from mode_premise import file_mode_is_obeyed
from wpe_driver import (WpeSession, expect_until, pane_frame_drawn, wait_screen,
                        wait_settled, wait_settled_screen, wait_until)

NO_BIRTH = {"XWPE_TEST_FAULT": "seen-no-birth:1"}

THIS_PROJECT = ("#\n# xwpe - project-file: p.prj\n#\nCMP=\tgcc\nCMPFLAGS=\t-g\n"
                "LDFLAGS=\t\nEXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tm.c \n")
OTHER_PROJECT = ("#\n# xwpe - project-file: q.prj\n#\nCMP=\tclang\nCMPFLAGS=\t-O2\n"
                 "LDFLAGS=\t\nEXENAME=\tq\nCMPSWTCH=\tgnu\n\nFILES=\tzz.c \n")

# What the question says, and what the screen shows when a box is up.
READ_OTHER = "another file took the name"
READ_UNSURE = "changed or replaced"
WRITE_OTHER = "was replaced on disk since the project was opened"
OPTIONS_BOX = "Project-Options"
CLOSE_TAIL = "No closes the project window"

# What the editor paints on the way, so a row waits for the state it needs
# instead of sleeping a guess at how long the editor takes to reach it.
SELECT_PROJECT = "Select Project"   # the file box Open Project picks the .prj in
ADD_BOX = "Add Files to Project"    # the file box Add Item picks the member in
ADDED_OK = "Added to project"       # said once the member is in the list
MESSAGE_BOX = " Message "           # the frame title of a question or a refusal
MESSAGE_OK = "Ok"                   # a refusal's only button; a question has Yes/No/Cancel
NAME_BOX = " Project "              # the frame title of the box Save As asks the name in
DENIED = "Permission denied"        # what a project the system will not open says
SESSION_SAVE = "session save "      # the trace line a kept conversation writes

# How long a box takes to paint, a pane to be drawn, or a save to land, on an
# idle machine.  The wait owner stretches these by XWPE_TEST_WAIT_SCALE, so a
# row names the seconds it needs and never multiplies them itself.
BOX_S = 8
DISK_S = 8

KEY_YES = "\033y"
KEY_NO = "\033n"
KEY_OPTIONS = "\033o"      # Options button of the project window
KEY_ADD = "\033a"          # Add button: file box, then the list
KEY_CLOSE_WINDOW = "\x17"  # Ctrl-W
KEY_F9 = "\033[20~"        # compile / build
KEY_ENTER = "\r"
KEY_ESC = "\033"

PROJECT_WINDOW = " Project: p.prj q"      # the title in the frame, not the status row


def _files(tmp_path):
    """The folder of one row: this project (p.prj, member m.c), another
    project (q.prj, member zz.c) and the sources."""
    for name in ("m.c", "zz.c", "e.c"):
        (tmp_path / name).write_text("int x;\n")
    (tmp_path / "p.prj").write_text(THIS_PROJECT)
    (tmp_path / "q.prj").write_text(OTHER_PROJECT)
    return tmp_path


def _screen(s):
    """The screen as it stands, with no drain of its own.

    Every caller reads it after the wait owner drained (wait_screen,
    wait_until), so a drain here would be one more fixed sleep; and one look
    per turn of the owner's wait is what catches a box that is up for a
    moment.
    """
    return "\n".join(s.display(drain=0))


def _screen_with(s, needle, tmo=BOX_S):
    """The screen once the editor has painted @needle.

    A row asserts on the text this returns, so the wait never decides the
    row's verdict: a state that does not arrive leaves the row's own assert to
    fail, with its own message and the screen as it really was.
    """
    wait_settled_screen(s, needle, tmo=tmo)
    return _screen(s)


def _screen_without(s, needle, tmo=BOX_S):
    """The screen once @needle is off it: a box the row answered or left.

    A row goes on only when the editor has taken the box down, so its next key
    reaches the window underneath and not the box that was over it.
    """
    wait_settled(s, lambda: needle not in _screen(s), tmo,
                 what="%r to be off the screen" % needle)
    return _screen(s)


def _open_project(s):
    """Open Project p.prj from the menu: the project window is the top one."""
    s.key("\033p", "p")
    _screen_with(s, SELECT_PROJECT)   # the box reads keys once it is painted
    s.key(KEY_ENTER, KEY_ENTER)       # the first Enter goes into the list, the second picks
    shown = _screen_with(s, PROJECT_WINDOW)
    assert PROJECT_WINDOW in shown, "the project did not open:\n" + shown


def _session(tmp_path, env_extra=None):
    """The editor on a source, with the project opened from the menu."""
    return WpeSession(str(tmp_path), "int a;\n", filename="zz_seed.c", env_extra=env_extra)


def _swap_by_rename(tmp_path):
    """Another project takes the name by rename, as a checkout does."""
    os.replace(tmp_path / "q.prj", tmp_path / "p.prj")


def _swap_by_link(tmp_path):
    """The name becomes a link to another project's file (a checkout)."""
    os.rename(tmp_path / "p.prj", tmp_path / "keep.prj")
    (tmp_path / "real.prj").write_text(OTHER_PROJECT)
    os.symlink(tmp_path / "real.prj", tmp_path / "p.prj")


def _add_member_asking(s):
    """Add Item: the first file of the list is added to the project, and the
    box of the Add dialog stays up (a question about the file is over it).

    What is over it is the caller's to wait for: a row the editor asks about
    the file waits for its question, a row it does not ask waits for "Added to
    project".
    """
    s.key(KEY_ADD)
    _screen_with(s, ADD_BOX)          # the box reads keys once it is painted
    s.key(KEY_ENTER, KEY_ENTER)       # the first Enter goes into the list, the second adds


def _finish_add(s):
    """Done with the Add dialog: no box is over it, and its own box is down."""
    _screen_without(s, MESSAGE_BOX)   # an answered box is down before Esc, or Esc answers it
    s.key(KEY_ESC)
    _screen_without(s, ADD_BOX)


def _add_member(s):
    """Add Item for a row that is not asked: add, answer the Ok of "Added to
    project", and leave the dialog."""
    _add_member_asking(s)
    _screen_with(s, ADDED_OK)
    s.key(KEY_ENTER)                  # the Ok of "Added to project"
    _finish_add(s)


def _field(text, name):
    for line in text.splitlines():
        if line.startswith(name + "="):
            return line.split("=", 1)[1].strip()
    return ""


def _project_text(path):
    """The text of a project file a row reads, or "" while it is not there."""
    try:
        return path.read_text()
    except OSError:
        return ""


def _wait_member_written(s, path, member):
    """Wait until the project file on disk lists @member.

    A row reads the file after its session ends, and the session's owner ends
    the editor with a signal: a save still in flight when the row leaves would
    be read as a file that was never written.
    """
    expect_until(s, lambda: member in _field(_project_text(path), "FILES"), DISK_S,
                 "%s to list %s" % (path.name, member))


# @scenario SC-read-owner-H1
def test_h1_a_project_swapped_between_two_reads_is_asked_about(tmp_path):
    """The Options box of a project whose name now leads to another file asks
    first.  No leaves the lists and settings as they were: the next write of
    the project (after the file is put back) carries this project's own
    compiler and program, not the defaults and not the other project's."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        os.rename(tmp_path / "p.prj", tmp_path / "keep.prj")
        _swap_by_rename(tmp_path)
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, READ_OTHER)
        assert READ_OTHER in shown, "nothing was asked about the other file:\n" + shown
        assert OPTIONS_BOX not in shown, "the options box opened on the other file:\n" + shown
        s.key(KEY_NO)
        shown = _screen_without(s, READ_OTHER)
        assert OPTIONS_BOX not in shown, "the options box opened after No:\n" + shown
        assert "m.c" in shown and "zz.c" not in shown, "the window lost its list:\n" + shown
        os.replace(tmp_path / "keep.prj", tmp_path / "p.prj")
        _add_member(s)
        _wait_member_written(s, tmp_path / "p.prj", "e.c")
    written = (tmp_path / "p.prj").read_text()
    assert _field(written, "CMP") == "gcc", written
    assert _field(written, "EXENAME") == "p", "the settings after No were not the project's:\n" + written
    assert "m.c" in _field(written, "FILES") and "e.c" in _field(written, "FILES"), written


# @scenario SC-read-owner-H1
@pytest.mark.parametrize("typed", ["y", "yy", "\r", KEY_OPTIONS * 6], ids=["y", "two_y", "enter", "held_key"])
def test_h1b_a_key_typed_before_the_question_reads_no_other_file(tmp_path, typed):
    """The key that opens the Options box and another in the same write, or the
    key held: they come before the question, so the other file is not read as
    the project and the question waits.  A y after it does read it; what he
    typed before is then the Options box's, which he opened first."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        s.burst(KEY_OPTIONS + typed)
        shown = _screen_with(s, READ_OTHER)
        s._drain(1.0)
        shown = _screen(s)
        assert READ_OTHER in shown and OPTIONS_BOX not in shown, "a key typed before the question answered it:\n" + shown
        s.key("y")
        shown = _screen_without(s, READ_OTHER)
        assert READ_OTHER not in shown, "the y after the question did not answer:\n" + shown


# @scenario SC-read-owner-H2
def test_h2_yes_reads_the_file_that_is_there_now(tmp_path):
    """Yes makes the file that is there now the project: the box shows its
    settings, and nothing is asked again."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, READ_OTHER)
        assert READ_OTHER in shown
        s.key(KEY_ENTER)                    # Yes: read the file that is there now
        shown = _screen_with(s, "clang")    # the box opens on the newcomer's own settings
        assert OPTIONS_BOX in shown and "clang" in shown, \
            "Yes did not read the newcomer:\n" + shown
        s.key(KEY_ESC)
        _screen_without(s, OPTIONS_BOX)     # the box is down before it is asked for again
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, OPTIONS_BOX)
        assert READ_OTHER not in shown and OPTIONS_BOX in shown, \
            "the editor asked again about a file it had accepted:\n" + shown


# @scenario SC-read-owner-H2b
def test_h2b_a_yes_is_about_the_file_that_was_asked_about(tmp_path):
    """A third file takes the name while the question is up: the Yes is not
    an answer about it.  It is refused with the sentence, not read, and not
    asked about again."""
    _files(tmp_path)
    third = tmp_path / "third.prj"
    third.write_text(OTHER_PROJECT.replace("clang", "tcc"))
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, READ_OTHER)
        assert READ_OTHER in shown
        os.replace(third, tmp_path / "p.prj")        # while the box is up
        s.key(KEY_YES)
        shown = _screen_with(s, MESSAGE_OK)          # the refusal: its only button is Ok
        assert OPTIONS_BOX not in shown and "tcc" not in shown, \
            "a Yes about one file read another:\n" + shown
        assert READ_OTHER in shown, "the third file was not said:\n" + shown


# @scenario SC-read-owner-H3
def test_h3_the_editors_own_save_is_not_another_file(tmp_path):
    """A guard: after the editor wrote the project, on a system with no birth
    time, its next read asks nothing."""
    _files(tmp_path)
    with _session(tmp_path, NO_BIRTH) as s:
        _open_project(s)
        _add_member(s)
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, OPTIONS_BOX)
        assert READ_OTHER not in shown and READ_UNSURE not in shown, \
            "the editor asked about its own save:\n" + shown
        assert OPTIONS_BOX in shown, shown


# @scenario SC-read-owner-H4
def test_h4_an_own_save_that_makes_the_file_again_is_not_another_file(tmp_path):
    """A guard: the project file removed outside and made again by the
    editor's save is the editor's own, on every system."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        os.remove(tmp_path / "p.prj")
        _add_member(s)
        expect_until(s, lambda: (tmp_path / "p.prj").exists(), DISK_S,
                     "the save to make the project file again")
        assert (tmp_path / "p.prj").exists(), "the save did not make the project again"
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, OPTIONS_BOX)
        assert READ_OTHER not in shown and READ_UNSURE not in shown, \
            "the editor asked about the file its own save made:\n" + shown
        assert OPTIONS_BOX in shown, shown


# @scenario SC-read-owner-H5
def test_h5_the_write_does_not_go_through_a_swapped_link(tmp_path):
    """The name became a link to another project's file: Add Item asks, the
    default answer is No, and the other project's file is as it was."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_link(tmp_path)
        before = (tmp_path / "real.prj").read_bytes()
        _add_member_asking(s)
        shown = _screen_with(s, WRITE_OTHER)
        assert WRITE_OTHER in shown, "nothing was asked about the other file:\n" + shown
        s.key(KEY_ENTER)                    # No, the default of the write question
        _finish_add(s)
        assert (tmp_path / "real.prj").read_bytes() == before, \
            "the project list was written into another project's file"
        assert (tmp_path / "keep.prj").read_bytes() == THIS_PROJECT.encode()


# @scenario SC-read-owner-H5b
def test_h5b_the_write_does_not_overwrite_a_file_renamed_over_the_name(tmp_path):
    """The same by rename-over: the newcomer is as it was after the default
    answer."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        before = (tmp_path / "p.prj").read_bytes()
        _add_member_asking(s)
        shown = _screen_with(s, WRITE_OTHER)
        assert WRITE_OTHER in shown
        s.key(KEY_ENTER)                    # No, the default of the write question
        _finish_add(s)
    assert (tmp_path / "p.prj").read_bytes() == before, \
        "the newcomer was overwritten by the default answer"


# @scenario SC-read-owner-H5d
def test_h5d_yes_writes_the_list_into_the_file_that_was_asked_about(tmp_path):
    """Yes writes this project's list over the file the user was asked about,
    once: the file is the project from then on and nothing is asked twice."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        _add_member_asking(s)
        shown = _screen_with(s, WRITE_OTHER)
        assert WRITE_OTHER in shown
        s.key(KEY_YES)
        shown = _screen_with(s, ADDED_OK)     # the Yes wrote the list and said so
        assert WRITE_OTHER not in shown, "a Yes was asked about twice:\n" + shown
        assert ADDED_OK in shown, shown
        s.key(KEY_ENTER)                      # the Ok of "Added to project"
        _finish_add(s)
        _wait_member_written(s, tmp_path / "p.prj", "e.c")
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, OPTIONS_BOX)
        assert READ_OTHER not in shown and OPTIONS_BOX in shown, \
            "the file the user said Yes about is not the project:\n" + shown
    written = (tmp_path / "p.prj").read_text()
    assert "e.c" in _field(written, "FILES"), "Yes did not write the list:\n" + written


# @scenario SC-read-owner-H5c
def test_h5c_the_write_question_defaults_to_no_and_the_read_question_to_yes(tmp_path):
    """Enter on the write question leaves the file; Enter on the read
    question reads it."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        s.key(KEY_OPTIONS)
        _screen_with(s, READ_OTHER)         # the question is up before Enter answers it
        s.key(KEY_ENTER)
        shown = _screen_with(s, OPTIONS_BOX)
        assert OPTIONS_BOX in shown, "Enter did not answer Yes to the read question"


# @scenario SC-read-owner-H9
def test_h9_a_project_that_was_swapped_can_still_be_closed(tmp_path):
    """The write was refused, the window is marked unsaved, and closing it
    asks: No closes the window and the other file is byte for byte as it
    was."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        _swap_by_rename(tmp_path)
        before = (tmp_path / "p.prj").read_bytes()
        _add_member_asking(s)
        shown = _screen_with(s, WRITE_OTHER)
        assert WRITE_OTHER in shown
        s.key(KEY_ENTER)                    # No, the default of the write question
        _finish_add(s)
        s.key(KEY_CLOSE_WINDOW)
        shown = _screen_with(s, CLOSE_TAIL)
        assert READ_OTHER in shown and CLOSE_TAIL in shown, \
            "closing a swapped project asked nothing about it:\n" + shown
        s.key(KEY_NO)
        shown = _screen_without(s, PROJECT_WINDOW)
        assert PROJECT_WINDOW not in shown, "No did not close the project window:\n" + shown
    assert (tmp_path / "p.prj").read_bytes() == before, "the newcomer was written on a No"


def _leave_unsaved_over_a_swapped_name(s, tmp_path):
    """The name was swapped for another project's file, a member was added and
    the write question was answered No: the project window is unsaved."""
    _open_project(s)
    _swap_by_rename(tmp_path)
    _add_member_asking(s)
    shown = _screen_with(s, WRITE_OTHER)
    assert WRITE_OTHER in shown
    s.key(KEY_ENTER)                    # No, the default of the write question
    _finish_add(s)


# @scenario SC-read-owner-H9b
def test_h9b_a_yes_to_reading_is_not_a_yes_to_writing_when_closing(tmp_path):
    """Enter on every question of the close: the read question defaults to Yes,
    and the write that follows is its own question, defaulting to No.  The
    other project's file is byte for byte as it was."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _leave_unsaved_over_a_swapped_name(s, tmp_path)
        before = (tmp_path / "p.prj").read_bytes()
        s.key(KEY_CLOSE_WINDOW)
        shown = _screen_with(s, CLOSE_TAIL)
        assert READ_OTHER in shown and CLOSE_TAIL in shown
        s.key(KEY_ENTER)                    # Yes to reading
        shown = _screen_with(s, WRITE_OTHER)
        assert WRITE_OTHER in shown, \
            "a Yes to reading wrote the list without asking:\n" + shown
        s.key(KEY_ENTER)                    # No to writing, which is its own question
        _screen_without(s, MESSAGE_BOX)     # the answer is taken before the row leaves
    assert (tmp_path / "p.prj").read_bytes() == before, "the newcomer was overwritten on Enter"


# @scenario SC-read-owner-H9c
def test_h9c_a_yes_to_reading_is_not_a_yes_to_writing_before_a_build(tmp_path):
    """The same on the build of a project with an unsaved list: Enter on the
    read question, then Enter on the write question, leaves the file."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _leave_unsaved_over_a_swapped_name(s, tmp_path)
        before = (tmp_path / "p.prj").read_bytes()
        s.key(KEY_F9)
        shown = _screen_with(s, READ_OTHER)
        assert READ_OTHER in shown, "the build did not ask about the swapped file:\n" + shown
        s.key(KEY_ENTER)                    # Yes to reading
        shown = _screen_with(s, WRITE_OTHER)
        assert WRITE_OTHER in shown, \
            "a Yes to reading wrote the list without asking:\n" + shown
        s.key(KEY_ENTER)                    # No to writing, which is its own question
        _screen_without(s, MESSAGE_BOX)     # the answer is taken before the build runs on
    assert (tmp_path / "p.prj").read_bytes() == before, "the newcomer was overwritten on Enter"


# @scenario SC-read-owner-HD
def test_hd_a_project_closed_to_reading_opens_no_box_on_defaults(tmp_path):
    """A refused read says why and stops: the Options box does not open on
    the compiler defaults, whose Save would then write them over the
    project."""
    _files(tmp_path)
    file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
    with _session(tmp_path) as s:
        _open_project(s)
        (tmp_path / "p.prj").chmod(0)
        s.key(KEY_OPTIONS)
        shown = _screen_with(s, DENIED)
        assert DENIED in shown
        s.key(KEY_ENTER)                    # the Ok of the refusal
        shown = _screen_without(s, DENIED)
        assert OPTIONS_BOX not in shown, "the options box opened on defaults:\n" + shown
        (tmp_path / "p.prj").chmod(stat.S_IRUSR | stat.S_IWUSR)


def _session_name(place):
    """The file name the assistant keeps a project's conversation under: a
    hash of the project file's place (the editor's unsigned long djb2)."""
    h = 5381
    for byte in place.encode():
        h = (h * 33 + byte) & 0xFFFFFFFFFFFFFFFF
    return "project-%d.session" % h


def _saved_lines(trace):
    """The lines the editor's trace says about a conversation it kept, in the
    order it wrote them, and none while the trace is not there yet."""
    if not trace.exists():
        return []
    return [l for l in trace.read_text().splitlines() if l.startswith(SESSION_SAVE)]


# @scenario SC-read-owner-H6
def test_h6_the_conversation_follows_the_file_the_editor_read(tmp_path):
    """The project's name became a link to another project's file after the
    editor read the project: the conversation is still kept for the file the
    editor read, not for the other project."""
    work = tmp_path / "work"
    work.mkdir()
    _files(work)
    state = tmp_path / "state"
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "noted",
           "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state)}
    expected = _session_name(os.path.realpath(work / "p.prj"))
    with WpeSession(str(work), "int a;\n", filename="zz_seed.c", env_extra=env) as s:
        _open_project(s)
        s.key(KEY_ESC)                    # the project window closes, the project stays open
        _screen_without(s, PROJECT_WINDOW)
        _swap_by_link(work)
        s.key("\033a", "a")
        expect_until(s, lambda: pane_frame_drawn(s.display(drain=0)), BOX_S,
                     "the assistant's pane to be drawn")
        s.key("hello")
        s.key(KEY_ENTER)
        expect_until(s, lambda: _saved_lines(trace), DISK_S, "the conversation to be saved")
    saved = _saved_lines(trace)
    assert saved, "no conversation was saved:\n" + trace.read_text()
    kept = os.path.basename(saved[-1].split(" ", 2)[2].rsplit(" cli=", 1)[0])
    assert kept == expected, "the conversation was kept for %s, not for the file read (%s)" % (kept, expected)


# @scenario SC-read-owner-H7
def test_h7_save_as_to_another_project_name_asks_nothing(tmp_path):
    """The user names another project file in Project-Options > Save As: the
    old project's hold does not decide about the new name."""
    _files(tmp_path)
    with _session(tmp_path) as s:
        _open_project(s)
        s.key(KEY_OPTIONS)
        _screen_with(s, OPTIONS_BOX)
        s.key("\033a")                        # Save As
        shown = _screen_with(s, NAME_BOX)
        assert "Project:" in shown
        s.key("q.prj")
        shown = _screen_with(s, "q.prj")      # the typed name replaces the field's text
        s.key(KEY_ENTER)
        shown = _screen_without(s, NAME_BOX)
        assert WRITE_OTHER not in shown and READ_OTHER not in shown, \
            "the old project's hold asked about the new name:\n" + shown
        expect_until(s, lambda: _field(_project_text(tmp_path / "q.prj"), "EXENAME") == "p",
                     DISK_S, "q.prj to hold this project's program")
    assert _field((tmp_path / "q.prj").read_text(), "EXENAME") == "p", \
        "Save As did not write this project into q.prj"
