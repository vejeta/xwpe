"""Which window a close that names no window closes: two decided cases.

`e_close_window` (we_wind.c) takes a window and closes another one: it ends
whatever happens to be on top of the stack when it runs, never the window its
caller handed it.  Two places a user can reach that today:

* the project's add-files manager, on a window key (Alt-1 and so on).  The
  manager's own loop lets the key raise the window it names first
  (`e_tst_dfkt` -> `e_switch_window`, we_edit.c) and then calls the closer for
  the manager (we_fl_unix.c, the project-management arm of
  `WpeHandleFileManager`).  What the user decided this does: the manager
  closes with nothing added and the named window comes to the front, open; the
  named window is never closed.
* the assistant's multi-line composer, on its own close key (Ctrl-W).  The
  composer's loop is inside `ai_compose_run` (we_ai_ui.c), which keeps the
  composer's window across a nested editor loop in which the user can close
  it, and then calls the closer for a window that may already be gone.  What
  the user decided this does: the close key is a cancel, nothing is sent, and
  the window that was under the composer is still open.

Each row states that decided behaviour, so it is red on a build that closes by
position, and its failure text carries the whole evidence: every screen the
row read, the list of open windows, the project file, the assistant's trace
and the sanitizer's report.  One run of the file is one full reading of what
the build does.  Both rows stay red until the callers that close by position
name the window they close.

The screen is the only witness of the window stack.  The interface trace
(`XWPE_UI_TRACE`) has no event for a window's open, close or raise, so a row
asks the screen which frames are drawn, which title carries the buttons of the
window on top, and which key bar is at the bottom.

Run, on the plain build and on the sanitizer one:

    WPE_BIN=$PWD/wpe       tests/.venv/bin/python -m pytest -q tests/test_window_life_position.py
    WPE_BIN=$PWD/wpe-asan  tests/.venv/bin/python -m pytest -q tests/test_window_life_position.py
"""
import glob
import os
import signal

import pytest

import build_config
from wpe_driver import (ALT, WPE_BIN, WpeSession, active_window_title,
                        box_text, title_row, wait_until)

TYPED_KEY = "z"        # a letter that goes into the window on top
F10 = "\033[21~"       # the menu bar
RIGHT = "\033[C"
PROJECT_TITLE_INDEX = 7   # Right presses from the first title ("#") to Project

# The editor faults on the window the close ended, and the row declares that
# signal so the owner of the editor's processes judges that it died of
# exactly that.  The composer row does in the plain build only, because the
# sanitizer build ends it with an exit code after its report
# (abort_on_error=0), which the row reads from the report file.
PLAIN_BUILD = "asan" not in os.path.basename(WPE_BIN)
PLAIN_CRASH = signal.SIGSEGV if PLAIN_BUILD else None


def known_failure(reason):
    """The xfail mark of a row waiting for its caller to move: strict, so the
    day it passes it fails until the mark is taken off, and only a failed
    assertion counts, so any other error is a different failure and shows."""
    return pytest.mark.xfail(reason=reason, strict=True, raises=AssertionError)

# The file window the rows open first: window 1, the one Alt-1 names.
FIRST_FILE = "main.c"
FIRST_TEXT = "int first_window;\n"
FIRST_LINE = "int first_window;"
# The project the add-files manager adds to, and the file it would add.
PROJECT_FILE = "p.prj"
PROJECT_TEXT = ("#\n"
                "# xwpe - project-file: p.prj\n"
                "CMP=\tgcc\n"
                "EXENAME=\tp\n"
                "FILES=\t" + FIRST_FILE + "\n")
ADDED_FILE = "extra.c"
ADD_MANAGER_TITLE = "Add Files to Project"
SELECT_PROJECT_BOX = "Select Project"   # the box that asks which project
PROJECT_WINDOW_TITLE = "Project: " + PROJECT_FILE   # the project's own window
WINDOWS_LIST_TITLE = "Windows"      # Window > List All
ONE_FILE_PROJECT = "FILES=\t" + FIRST_FILE
# A bar entry of each kind of window: the bar at the bottom of the screen is
# the one of the window that has the focus, so it says which kind that is.
# "Close W." is the file manager's own spelling; a window that holds a file
# says "Close" and carries "F2 Save".
FM_BAR_ENTRY = "Close W."
EDITOR_BAR_ENTRY = "F2 Save"
# The assistant's composer, opened from the edit prompt's Multi-line button.
COMPOSER_SEED_FILE = "t.c"
COMPOSER_SEED_TEXT = "int t;\n"
COMPOSER_SEED_LINE = "int t;"
COMPOSER_HINT = "[Esc = done"
PROMPT_FIELD = "Prompt (Enter/Alt-S Send"
SEND_QUESTION = "Send this prompt"
# The trace event that says a request left the editor for the edit prompt.
SENT_TRACE_HEAD = "edit instr="
REQUEST_TRACE_HEAD = "mock request "
ALT_MULTI_LINE = "\033m"        # the prompt popup's Multi-line button
ALT_ONE = "\0331"               # window 1 to the front
ADD_ITEM_KEY = "\033a"          # Add Item, in the project's own window
CLOSE_WINDOW_KEY = "\x17"       # Ctrl-W: Window > Close
ESCAPE = "\033"
LIST_ALL_WINDOWS = "l"          # Window > List All
NOT_SAVED_QUESTION = "NOT saved"
# Seconds a row waits for a state the editor paints or writes, on an idle
# machine; the owner of the wait stretches it by the run's wait scale.
STATE_WAIT_S = 8.0
KEY_DELAY_S = 0.8
# The sanitizer's report files, one per editor that made a report.
ASAN_LOG_STEM = "asan"
# Where the editor's own crash handler writes, under the session's HOME.
CRASH_FOLDER = os.path.join(".local", "state", "xwpe")
# The window frames a row looks for when it asks which windows are open.
DRAWN_TITLES = (ADD_MANAGER_TITLE, PROJECT_WINDOW_TITLE, FIRST_FILE,
                COMPOSER_SEED_FILE)


def _screen(session, drain=0.6):
    """The screen as text, draining the editor for @drain seconds first."""
    return "\n".join(session.display(drain=drain))


def _said(session, *needles):
    """True when the screen holds every one of @needles, read as it stands."""
    screen = _screen(session, drain=0)
    return all(needle in screen for needle in needles)


def _wait_said(session, *needles):
    """The screen once it holds every one of @needles, or the last one seen."""
    wait_until(session, lambda: _said(session, *needles), STATE_WAIT_S)
    return _screen(session)


def _wait_for(session, ready):
    """The screen once @ready() holds, or the last one seen when it never does."""
    wait_until(session, ready, STATE_WAIT_S)
    return _screen(session)


def _window_open(session, title, *not_shown):
    """True when a window titled @title is drawn and nothing in @not_shown is.

    The box that asks which project to open titles itself "Select Project",
    which holds the name of the window the pick then opens: a row that waited
    for the name alone would take the question for the answer, and drive the
    box with the keys it meant for the window."""
    screen = _screen(session, drain=0)
    if title_row(screen.splitlines(), title) < 0:
        return False
    return not any(shown in screen for shown in not_shown)


def _wait_window(session, title, *not_shown):
    """The screen once a window titled @title is drawn, or the last one seen."""
    return _wait_for(session, lambda: _window_open(session, title, *not_shown))


def _project_open(session):
    """True once the project's own window replaced the box that picked it.

    The window titles itself after the project file ("Project: p.prj"), and
    the bar repeats that label, so the row waits for the box to go and the
    project file's name to stay."""
    screen = _screen(session, drain=0)
    return SELECT_PROJECT_BOX not in screen and PROJECT_FILE in screen


def _send(session, key, delay=KEY_DELAY_S):
    """Send one key; say nothing when the editor's input is already gone.

    A row that measures a close of the wrong window can leave the editor dead
    before its last key, and the evidence is what the row already read, not a
    write error on a terminal with no reader."""
    try:
        session.key(key, delay=delay)
        return True
    except OSError:
        return False


def _title(session):
    """The title of the window on top, "" when no window is drawn as active."""
    try:
        return active_window_title(session.display(drain=0)).text
    except AssertionError:
        return ""


def _text_of(path):
    """The text of the file at @path, "" while there is no such file."""
    try:
        with open(str(path), errors="replace") as handle:
            return handle.read()
    except OSError:
        return ""


def _project_files_line(folder):
    """The FILES line of the project file: what the project holds."""
    for line in _text_of(os.path.join(str(folder), PROJECT_FILE)).splitlines():
        if line.startswith("FILES"):
            return line
    return ""


def _asan_options(folder):
    """The sanitizer's options for one row: a report file of its own.

    Leak reports are off (a row ends its editor by signal) and a report ends
    the editor with an exit code instead of a signal, so the row reads the
    report and says what it found rather than the process owner failing the
    row for a crash it did not declare.  A build without the sanitizer never
    looks at the variable."""
    return "detect_leaks=0:abort_on_error=0:log_path=%s" % os.path.join(
        str(folder), ASAN_LOG_STEM)


def _asan_report(folder):
    """The sanitizer's report for this row, "" when it made none."""
    made = sorted(glob.glob(os.path.join(str(folder), ASAN_LOG_STEM + ".*")))
    if not made:
        return ""
    return _text_of(made[0])


def _crash_file(folder):
    """What the editor's own crash handler wrote, "" when it did not fault.

    Before it lets a fault through, the editor names the signal and its own
    call addresses in a file under its state folder (we_unix.c,
    WpeSignalUnknown).  A build without the sanitizer leaves no other trace of
    a fault, so this file is the row's evidence there; the addresses resolve
    with `addr2line -f -C -e we <address>`."""
    made = sorted(glob.glob(os.path.join(str(folder), CRASH_FOLDER,
                                         "crash-*.txt")))
    if not made:
        return ""
    return _text_of(made[-1])


def _row_env(folder, extra=None):
    """The environment of one row: its own sanitizer report file, plus @extra.

    The sanitizer's options are inert in a build without it, so one row runs
    on both builds and reads a report when the build makes one."""
    env = {"ASAN_OPTIONS": _asan_options(folder)}
    env.update(extra or {})
    return env


def _editor_state(session):
    """Whether the editor is still running, and how it ended when it is not."""
    if session.alive():
        return "running"
    return "ended by itself (exit %s)" % session.exit_code()


class Record:
    """The facts and the checks of one row, gathered before it judges them.

    A row that asserted as it went would stop at its first failed check and
    report one fact of a case that has several; this keeps every screen, file
    and trace it read, and the failure text carries all of it."""

    def __init__(self, name):
        self.name = name
        self.facts = []
        self.checks = []

    def note(self, label, text):
        """Keep one fact under its label."""
        self.facts.append("--- %s ---\n%s" % (label, text))
        return text

    def screen(self, session, label, drain=0.6):
        """Keep the screen as the row read it at this point."""
        return self.note(label, _screen(session, drain=drain))

    def check(self, name, holds, detail=""):
        """Keep one check of the decided behaviour, and whether it holds."""
        self.checks.append((name, bool(holds), detail))
        return holds

    def failed(self):
        """The names of the checks that did not hold."""
        return [name for name, holds, _ in self.checks if not holds]

    def report(self, session=None, folder=None):
        """The whole evidence: every check, then every fact."""
        lines = ["row: %s" % self.name, "checks:"]
        for name, holds, detail in self.checks:
            lines.append("  %s %s%s" % ("holds  " if holds else "FAILED ",
                                        name,
                                        "" if not detail else "\n         %s" % detail))
        if session is not None:
            lines.append("editor alive: %s (exit %s)"
                         % (session.alive(), session.exit_code()))
        lines.append("")
        lines.extend(self.facts)
        if folder is not None:
            report = _asan_report(folder)
            if report:
                lines.append("--- sanitizer report ---\n%s" % report)
        return "\n".join(lines)

    def judge(self, session=None, folder=None):
        """Fail the row, with every fact it gathered, on any check that failed."""
        failed = self.failed()
        assert not failed, "%s\n\n%s" % (
            "the decided behaviour these checks did not hold: %s" % ", ".join(failed),
            self.report(session, folder))


def _make_project_folder(folder):
    """The folder the add-files row runs in: two files and a project of one."""
    (folder / FIRST_FILE).write_text(FIRST_TEXT)
    (folder / ADDED_FILE).write_text("int added_file;\n")
    (folder / PROJECT_FILE).write_text(PROJECT_TEXT)


def _open_add_files_manager(session, rec):
    """Open the project, then its add-files manager, recording each screen.

    Alt-P p opens the project (Enter takes the project file the box offers),
    and Alt-A in the project window opens the manager that adds to it."""
    _send(session, ALT.PROJECT)
    rec.screen(session, "the Project menu open")
    _send(session, "p")
    rec.screen(session, "after Project > Open Project")
    _send(session, "\r")
    if not wait_until(session, lambda: _project_open(session), STATE_WAIT_S):
        rec.screen(session, "after one Enter: the box that picked the project "
                            "is still up")
        _send(session, "\r")
    rec.note("the project window open",
             _wait_for(session, lambda: _project_open(session)))
    _send(session, ADD_ITEM_KEY)
    return _wait_window(session, ADD_MANAGER_TITLE)


def _list_open_windows(session, rec):
    """Window > List All: the names of the windows the editor holds.

    This is the row's answer to "which windows are open", read from the
    editor's own list and not guessed from what a frame happens to leave
    visible around the box on top; Esc closes the list again."""
    if not session.alive():
        rec.note("the list of open windows", "not read: the editor had ended")
        return ""
    _send(session, ALT.WINDOW)
    _send(session, LIST_ALL_WINDOWS)
    listed = _wait_window(session, WINDOWS_LIST_TITLE)
    rec.note("Window > List All: the screen", listed)
    try:
        names = box_text(listed.splitlines(), WINDOWS_LIST_TITLE)
    except AssertionError as error:
        names = ""
        rec.note("Window > List All: the names", str(error))
    else:
        rec.note("Window > List All: the names", names or "(no window named)")
    _send(session, ESCAPE)
    return names


def _bottom_bar(session):
    """The key bar at the bottom of the screen.

    Every kind of window brings its own bar, so the bar names the kind of the
    window that has the focus -- a box that lists files, a window that holds
    one -- which is what a row reads when the box on top hides every frame."""
    rows = [row for row in session.display(drain=0) if row.strip()]
    return rows[-1] if rows else ""


def _drawn(screen, title):
    """True when a window frame on this screen carries @title.

    The name must sit on a row of the frame's line, so a file of that name in
    a list the manager shows does not pass for a window of that name."""
    return title_row(screen.splitlines(), title) >= 0


def _windows_drawn(screen):
    """The window frames this screen draws, of the names this file knows."""
    return [title for title in DRAWN_TITLES if _drawn(screen, title)]


def _question_shown(screen):
    """Which question, if any, this screen asks."""
    for question in (NOT_SAVED_QUESTION, SEND_QUESTION):
        if question in screen:
            return question
    return "none"


# L4
def test_a_window_key_in_the_add_files_manager_leaves_the_named_window_open(tmp_path):
    """Alt-1 in the add-files manager: the manager goes, window 1 stays open.

    What the user gets: a window key pressed in the project's add-files
    manager behaves like a quick pick that loses focus -- the manager closes
    with nothing added, and the window the key named comes to the front, open
    and still holding its file.  The manager's loop lets the key raise that
    window before it calls the closer, and the closer ends the window on top,
    so on a build that closes by position the window the key named is the one
    that goes and the manager is what stays."""
    folder = tmp_path
    _make_project_folder(folder)
    ui_trace = folder / "ui.trace"
    rec = Record("a window key in the project's add-files manager")
    with WpeSession(str(folder), FIRST_TEXT, filename=FIRST_FILE, cols=100,
                    rows=32,
                    env_extra=_row_env(folder, {
                        "XWPE_UI_TRACE": str(ui_trace),
                    })) as session:
        rec.screen(session, "the file window alone (window 1)")
        rec.check("window 1 is on top before the manager opens",
                  FIRST_FILE in _title(session),
                  "the window on top is %r" % _title(session))
        rec.check("the project starts with one file",
                  _project_files_line(folder) == ONE_FILE_PROJECT,
                  _project_files_line(folder))
        project_before = _text_of(folder / PROJECT_FILE)

        manager = _open_add_files_manager(session, rec)
        rec.check("the add-files manager opened",
                  ADD_MANAGER_TITLE in manager,
                  "the screen never said %r" % ADD_MANAGER_TITLE)
        rec.note("the bar while the manager is open", _bottom_bar(session))
        rec.check("the manager has the focus while it is open",
                  FM_BAR_ENTRY in _bottom_bar(session), _bottom_bar(session))

        _send(session, ALT_ONE)
        alive_after_key = session.alive()
        rec.note("the editor right after the window key", _editor_state(session))
        after = rec.screen(session, "after Alt-1 in the manager")
        bar_after_key = _bottom_bar(session)
        title_after_key = _title(session)
        rec.note("the bar after Alt-1", bar_after_key)
        rec.note("the window frames drawn after Alt-1",
                 ", ".join(_windows_drawn(after)) or "(none)")
        rec.note("the project file on disk", _text_of(folder / PROJECT_FILE))

        rec.check("the editor is still running right after the window key",
                  alive_after_key,
                  "the editor was %s right after the key"
                  % ("running" if alive_after_key else "already ended"))
        rec.check("the manager closed with nothing added",
                  not _drawn(after, ADD_MANAGER_TITLE),
                  "the manager's frame is still drawn")
        rec.check("nothing was added to the project",
                  _project_files_line(folder) == ONE_FILE_PROJECT,
                  _project_files_line(folder))
        rec.check("the window the key named is on top",
                  FIRST_FILE in title_after_key
                  and EDITOR_BAR_ENTRY in bar_after_key,
                  "the window on top is %r and the bar says %r"
                  % (title_after_key, bar_after_key))
        rec.check("the window the key named is still open",
                  _drawn(after, FIRST_FILE),
                  "no frame of that window is drawn; the frames drawn are %r"
                  % (_windows_drawn(after),))
        rec.check("that window still holds its file",
                  FIRST_LINE in after,
                  "the file's own line is not on the screen")

        _send(session, TYPED_KEY)
        typed = rec.screen(session, "after a letter typed next")
        rec.check("the key typed next goes to the window the key named",
                  TYPED_KEY + FIRST_LINE in typed,
                  "the line %r is not on the screen" % (TYPED_KEY + FIRST_LINE))

        _send(session, ESCAPE, delay=1.2)
        rec.note("the editor after the Esc that leaves the manager",
                 _editor_state(session))
        rec.screen(session, "after that Esc")
        rec.note("the interface trace of the whole row",
                 _text_of(ui_trace) or "(empty)")
        rec.note("the sanitizer's report", _asan_report(folder) or "(none)")
        rec.note("the editor's own crash file", _crash_file(folder) or "(none)")
        rec.check("the editor survives the Esc that leaves the manager",
                  session.alive(), _editor_state(session))

        _close_without_saving(session)         # main.c, which holds the typed letter
        _send(session, CLOSE_WINDOW_KEY, delay=1.2)   # the project's list
        rec.screen(session, "after Ctrl-W on both windows")
        rec.check("the project list was not marked unsaved: closing it wrote "
                  "nothing",
                  _text_of(folder / PROJECT_FILE) == project_before,
                  "the project file is now:\n%s" % _text_of(folder / PROJECT_FILE))
        rec.check("the editor faulted nowhere",
                  not _asan_report(folder) and not _crash_file(folder),
                  (_asan_report(folder) or _crash_file(folder))[:2000])
        rec.judge(session, folder)


def _close_without_saving(session):
    """Ctrl-W on the window on top; No when it asks to save."""
    _send(session, CLOSE_WINDOW_KEY, delay=1.2)
    if _question_shown(_screen(session, drain=0)) == NOT_SAVED_QUESTION:
        _send(session, "n", delay=1.2)


# L4b
def test_closing_the_project_in_the_add_files_manager_ends_the_list_cleanly(tmp_path):
    """Project > Close Project chosen in the add-files manager ends the
    project's list under it: the manager's caller reads neither the list nor
    its rows afterwards, the project window is gone and the editor goes on."""
    folder = tmp_path
    _make_project_folder(folder)
    rec = Record("Close Project in the project's add-files manager")
    with WpeSession(str(folder), FIRST_TEXT, filename=FIRST_FILE, cols=100,
                    rows=32, env_extra=_row_env(folder)) as session:
        manager = _open_add_files_manager(session, rec)
        rec.check("the add-files manager opened", ADD_MANAGER_TITLE in manager,
                  "the screen never said %r" % ADD_MANAGER_TITLE)
        # The manager takes F10, not Alt-P: the bar's first entry is "#",
        # and Project is the eighth title.
        _send(session, F10)
        for _ in range(PROJECT_TITLE_INDEX):
            _send(session, RIGHT, delay=0.2)
        _send(session, "\r")
        _send(session, "c", delay=1.5)
        after = rec.screen(session, "after Project > Close Project")
        rec.note("the sanitizer's report", _asan_report(folder) or "(none)")
        rec.check("the editor is still running", session.alive(),
                  _editor_state(session))
        rec.check("the project's window is gone",
                  not _drawn(after, PROJECT_WINDOW_TITLE),
                  "its frame is still drawn")
        rec.check("the editor faulted nowhere",
                  not _asan_report(folder) and not _crash_file(folder),
                  (_asan_report(folder) or _crash_file(folder))[:2000])
        rec.judge(session, folder)


# L3
@known_failure("the composer's run reads the composer after its own close "
               "key ended it, so the editor faults (the sanitizer reports the "
               "read); it turns green when the pass that makes the composer "
               "notice its own end lands.")
@build_config.requires("enable-ai")
def test_the_composers_close_key_cancels_and_keeps_the_window_under_it(tmp_path):
    """Ctrl-W in the assistant's composer: nothing sent, the file window stays.

    What the user gets: the composer's own close key is a cancel, like Esc and
    like No at the question that follows -- no request goes out, and the
    window the composer was opened from is still open and on top with its
    text.  The composer's loop keeps the composer's window across a nested
    editor loop that the close key can end, reads the window it kept after
    that loop, and then calls the closer for it.  Today the read of the closed
    window faults, so the editor ends before the closer is reached; on a build
    whose allocator left that memory readable, the closer would take the
    window under the composer instead of the composer."""
    folder = tmp_path
    trace = folder / "ai.trace"
    env = _row_env(folder, {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "REPLYONE",
        "XWPE_AI_TRACE": str(trace),
    })
    rec = Record("the composer's close key")
    with WpeSession(str(folder), COMPOSER_SEED_TEXT, filename=COMPOSER_SEED_FILE,
                    cols=140, rows=30, env_extra=env,
                    expect_crash=PLAIN_CRASH) as session:
        rec.screen(session, "the file window alone")
        rec.check("the file window is on top before the composer opens",
                  COMPOSER_SEED_FILE in _title(session),
                  "the window on top is %r" % _title(session))

        _send(session, ALT.AI)
        _send(session, "e")
        popup = rec.screen(session, "the edit prompt's popup", drain=1.0)
        rec.check("the prompt popup opened", PROMPT_FIELD in popup,
                  "the screen never said %r" % PROMPT_FIELD)
        _send(session, "hello")
        _send(session, ALT_MULTI_LINE, delay=1.2)
        composer = _wait_said(session, COMPOSER_HINT)
        rec.note("the composer open (waited for %r)" % COMPOSER_HINT, composer)
        rec.check("the composer opened", COMPOSER_HINT in composer,
                  "the screen never said %r" % COMPOSER_HINT)
        rec.note("the window on top while the composer is open",
                 "%r, its bar %r" % (_title(session), _bottom_bar(session)))
        rec.check("the composer has the focus while it is open",
                  EDITOR_BAR_ENTRY in _bottom_bar(session), _bottom_bar(session))

        _send(session, CLOSE_WINDOW_KEY, delay=1.2)
        alive_after_close = session.alive()
        rec.note("the editor right after the close key", _editor_state(session))
        closed = rec.screen(session, "after Ctrl-W in the composer")
        rec.note("the question Ctrl-W asked", _question_shown(closed))
        _send(session, ESCAPE, delay=1.2)
        after = rec.screen(session, "after the Esc that follows Ctrl-W")
        rec.note("the bar after the two keys", _bottom_bar(session))
        rec.note("the editor after the two keys", _editor_state(session))
        names = _list_open_windows(session, rec)
        rec.note("the assistant's trace", _text_of(trace) or "(empty)")
        rec.note("the sanitizer's report", _asan_report(folder) or "(none)")
        rec.note("the editor's own crash file", _crash_file(folder) or "(none)")

        sent = _text_of(trace)
        rec.check("the editor is still running right after the close key",
                  alive_after_close,
                  "the editor was %s right after the key"
                  % ("running" if alive_after_close else "already ended"))
        rec.check("the close key sent nothing",
                  SENT_TRACE_HEAD not in sent and REQUEST_TRACE_HEAD not in sent,
                  "the trace holds a request:\n%s" % sent)
        rec.check("the composer is gone", COMPOSER_HINT not in after,
                  "the composer is still on the screen")
        rec.check("no question was left on the screen",
                  _question_shown(after) == "none",
                  "the screen asks %r" % _question_shown(after))
        rec.check("the window under the composer is still open and on top",
                  COMPOSER_SEED_FILE in names and session.alive(),
                  "the editor is %s and its own list of windows names %r"
                  % (_editor_state(session), names))
        rec.check("that window still holds its file",
                  COMPOSER_SEED_FILE in _title(session)
                  and COMPOSER_SEED_LINE in after and session.alive(),
                  "the window on top is %r, its line is %s on the screen and "
                  "the editor is %s"
                  % (_title(session),
                     "there" if COMPOSER_SEED_LINE in after else "not there",
                     _editor_state(session)))
        rec.check("the editor faulted nowhere",
                  not _asan_report(folder) and not _crash_file(folder),
                  (_asan_report(folder) or _crash_file(folder))[:2000])
        rec.judge(session, folder)
