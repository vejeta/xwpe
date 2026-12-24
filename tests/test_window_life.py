"""What the editor does when a window ends under the action holding it.

Rows L2, L3, L5, L6 and L7 of the window-lifetime class.  Each one drives a key
sequence in which a window is freed while the code that asked for it is still
on the C stack, and asserts the state the user should get instead.

  L2  a manual page whose two-letter section has no page is retried with the
      one-letter section: the retry reads the desk of the page window the loop
      closed one statement before (we_fl_unix.c, e_ed_man).
  L3  the assistant's composer ended by its own close key: the composer's text
      is read after the close, and the close that follows is by position, so it
      takes the window that was under the composer (we_ai_ui.c,
      ai_compose_run).
  L5  the help key for the other kind, pressed with the Help window on top: the
      old Help window is ended and the new one is opened through the ended
      window's desk (we_fl_fkt.c, e_help_loc).
  L6  a build replaces Messages while it is on top, Remove All is asked from
      Watches itself, and Clear Desktop keeps an unsaved file on Escape: each
      close must end the named window, not whichever window is now on top.
  L7  a File Manager and a project list ended while an assistant task waits on
      them: the task's heartbeat paints through the window the close freed,
      because only a text window's close told the assistant (we_winkind.c,
      e_window_close; we_ai_ui.c, ai_spin_cb).

L7 is green once one owner ends every kind of window and tells every holder.
L2, L3 and L5 stay red until the callers that read a window after closing it
are moved onto that owner.

A row is red in two ways and both are reported: the editor touched an ended
window, which the sanitizer writes to a log in the row's folder (the row
quotes its first lines), and the state the user is left with, which the row
reads from the screen, the window list and the files on disk.  The plain build
usually survives the same touch by luck of the allocator, so a row that is
green there and red under the sanitizer is the finding, not a flake.

Run (plain build, then the sanitizer build):

  WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q \
    tests/test_window_life.py
  WPE_BIN=$PWD/wpe-asan ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
    tests/.venv/bin/python -m pytest -q tests/test_window_life.py
"""
import os
import re
import socket
import threading

import pytest

from build_config import requires
from host_tools import needs
from wpe_driver import (ALT, FRAME_BOTTOM_LEFT, WpeSession, picture_pane_frame,
                        wait_screen, wait_until)

pytestmark = requires("enable-ai")

F1 = "\033OP"                # the editor's own help
CTRL_F1 = "\033[11;5~"      # Topic Search: the manual page of the word at the caret
F3 = "\033OR"                # the File Manager
F9 = "\033[20~"              # build the current source
CTRL_G = "\x07"              # the debugger command prefix
ALT_0 = "\0330"              # the window list
ALT_M = "\033m"              # Multi-line, in the assistant's task popup
ALT_P = "\033p"              # the Project menu
CTRL_W = "\x17"              # close this window
DOWN = "\033[B"
HOME_KEY = "\033[H"
ENTER = "\r"
ESC = "\033"

# The marks a help page carries: the start of a manual-page button, the end of
# a link or button, and the end of a page.
HFB = "\x07"
HED = "\x05"
HFE = "\x06"
# What separates the nodes of an Info file.
IFE = "\x1f"

SANITIZER = "AddressSanitizer"
SANITIZER_LOG = "asan.log"
REPORT_LINES = 24            # lines of a report a failure message quotes
OPEN_WAIT_S = 12
QUESTION_WAIT_S = 3
HEARTBEAT_WATCH_S = 1.5      # several heartbeats of a waiting assistant task
SERVER_TAKEN = 2             # the check's connect, then the listing it sends

WINDOW_LIST_TITLE = "Windows"
HELP_BAR_MARK = "<BSP> Back"          # the Help viewer's own bottom bar
INFO_NODE_MARKER = "INFO-TOP-MARKER"

SOURCE = "int main(void){return 0;}\n"
FILE_MANAGER_MARKERS = ("File-Manager", "DirTree:")
PROJECT_FILE = "demo.prj"
PROJECT_TITLE = "Project: " + PROJECT_FILE
PROJECT_MARKERS = (PROJECT_TITLE, "Add", "Delete")
PROJECT = "CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n"


def write_text(path, text):
    """Write @text to @path, which a row's own folder holds."""
    with open(path, "w") as fh:
        fh.write(text)


def read_text(path):
    """The text of @path, or "" when there is no such file."""
    try:
        with open(path, errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def screen_text(w):
    """The screen as it stands, without draining for another paint."""
    return "\n".join(w.display(drain=0))


def sanitizer_env(folder):
    """The sanitizer's options for one row: no leak report, an end at the
    first error, and the report in a file of the row's own folder, so a row
    can quote it and the screen stays readable."""
    return {"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1:log_path=%s"
            % os.path.join(str(folder), SANITIZER_LOG)}


def sanitizer_report(folder):
    """The text of every sanitizer log the editor wrote in @folder: the log's
    name carries the pid, so a row that ran one editor reads one report."""
    text = ""
    for name in sorted(os.listdir(str(folder))):
        if name.startswith(SANITIZER_LOG):
            text += read_text(os.path.join(str(folder), name))
    return text


def report_head(text):
    """The first lines of a sanitizer report, for a failure message."""
    return "\n".join(text.splitlines()[:REPORT_LINES])


def list_box_rows(rows, title):
    """The rows inside the frame of the window @title, cut to the columns
    between its borders.  A list is a window over the others, so the whole
    screen also holds what they show and only the frame's inside is the list."""
    y, x0, x1 = picture_pane_frame(rows, title)
    inside = []
    for row in rows[y + 1:]:
        if row[x0:x0 + 1] == FRAME_BOTTOM_LEFT:
            break
        inside.append(row[x0 + 1:x1])
    return inside


def windows_titled(rows, title):
    """The rows of the window list that name @title: inside the frame a row of
    the list is the title alone, set off from the frame and the scroll bar by
    blanks."""
    return [r for r in rows if re.match(r" {2,}%s {2,}" % re.escape(title), r)]


def count_windows(w, title):
    """How many windows the window list names @title: open the list, read it
    inside its own frame, close it again."""
    w.key(ALT_0, delay=0.8)
    assert wait_screen(w, WINDOW_LIST_TITLE, tmo=OPEN_WAIT_S), screen_text(w)
    rows = list_box_rows(w.display(drain=0), WINDOW_LIST_TITLE)
    w.key(ESC, delay=0.8)
    return len(windows_titled(rows, title))


def markers_up(w, markers):
    """Every one of @markers is painted, so the window that owns them is up."""
    text = screen_text(w)
    return all(m in text for m in markers)


# --- L2: a manual page asked again with a shorter section -------------------
#
# A page that comes back empty makes the viewer cut the section to its first
# letter and ask again.  The cut only reaches a section whose first letter is
# not a digit: the split that takes the section out of the word collapses
# "3x" to "3" before the loop starts, so the loop's own retry never runs for
# it.  The row therefore asks for a section like "nx", which the loop cuts to
# "n" and asks a second time.

MAN_WORD = "zword"
MAN_SECTION_AS_ASKED = "nx"       # a two-letter section no page answers
MAN_SECTION_RETRIED = "n"         # what the loop cuts it to for the second ask
MAN_PAGE_MARKER = "SECTION-N-MARKER"
MAN_BUTTON_WORD = "%s(%s)" % (MAN_WORD, MAN_SECTION_AS_ASKED)


def man_stub(bindir, log):
    """A `man` on PATH that has no page for the two-letter section and a page
    for the one-letter one, and writes every call's arguments to @log.

    What the row gains: the retry is reached without a host manual, and the
    log says which sections the editor asked for, so a row that never reached
    the second ask cannot pass for one that did."""
    os.makedirs(str(bindir), exist_ok=True)
    path = os.path.join(str(bindir), "man")
    write_text(path, "#!/bin/sh\n"
                     "printf '%%s\\n' \"$*\" >> \"%s\"\n"
                     "if [ \"$1\" = \"%s\" ]; then\n"
                     "  exit 0\n"
                     "fi\n"
                     "cat <<'PAGE'\n"
                     "ZWORD(n)            Manual            ZWORD(n)\n"
                     "\n"
                     "NAME\n"
                     "    zword - a page of the test\n"
                     "\n"
                     "DESCRIPTION\n"
                     "    %s\n"
                     "PAGE\n"
               % (log, MAN_SECTION_AS_ASKED, MAN_PAGE_MARKER))
    os.chmod(path, 0o755)
    return path


def help_page_with_a_man_button(word):
    """A help page whose first row is a manual-page button for @word.

    F1 puts the caret on an empty first row, so Down reaches the page's own
    first row and Enter follows the button at the caret: the help viewer scans
    the row from the caret for the mark that opens a manual page."""
    return ("%s%s%s the manual page of %s\n"
            "\nHELP-BUTTON-MARKER\n%s\n" % (HFB, word, HED, word, HFE))


def man_calls(log):
    """The argument lines the stub `man` wrote, one per call."""
    return [line.strip() for line in read_text(log).splitlines() if line.strip()]


# L2
def test_a_manual_page_asked_again_with_a_shorter_section_opens_its_page(tmp_path):
    """A manual page for a word whose two-letter section has no page: the
    viewer cuts the section and asks again, and the page of the one-letter
    section opens in one window of its own.

    The loop ends the window of the empty page and then reads that window's
    desk to open the next one, so the second ask goes through a window that is
    gone: a report under the sanitizer, and by luck of the allocator nothing a
    user sees on the plain build."""
    workdir = str(tmp_path)
    log = os.path.join(workdir, "man-argv.log")
    bindir = os.path.join(workdir, "bin")
    man_stub(bindir, log)
    write_text(os.path.join(workdir, "help.xwpe"),
               help_page_with_a_man_button(MAN_BUTTON_WORD))
    env = {"PATH": bindir + os.pathsep + os.environ["PATH"],
           "XWPE_LIB": workdir}
    env.update(sanitizer_env(workdir))
    with WpeSession(workdir, SOURCE, filename="t.c", env_extra=env,
                    wait=2.0) as w:
        w.key(F1, delay=1.5)
        assert wait_screen(w, HELP_BAR_MARK, tmo=OPEN_WAIT_S), screen_text(w)
        assert wait_screen(w, MAN_BUTTON_WORD, tmo=OPEN_WAIT_S), screen_text(w)
        w.key(DOWN, HOME_KEY, delay=0.6)
        w.key(ENTER, delay=3.0)
        shown = wait_screen(w, MAN_PAGE_MARKER, tmo=OPEN_WAIT_S)
        report = sanitizer_report(workdir)
        alive = w.alive()
        code = w.exit_code()
        screen = screen_text(w)
        pages = -1
        if alive and SANITIZER not in report:
            pages = count_windows(w, MAN_BUTTON_WORD)
    calls = man_calls(log)
    assert calls == ["%s %s" % (MAN_SECTION_AS_ASKED, MAN_WORD),
                     "%s %s" % (MAN_SECTION_RETRIED, MAN_WORD)], \
        "the viewer never asked the second, shorter section: %s" % calls
    assert SANITIZER not in report, \
        "the second ask read the page window the loop had ended:\n%s" \
        % report_head(report)
    assert alive, "the editor died on the second ask (exit %r):\n%s" \
        % (code, screen)
    assert shown, "the page of section %s did not open:\n%s" \
        % (MAN_SECTION_RETRIED, screen)
    assert pages == 1, "the window list names %d windows for %s:\n%s" \
        % (pages, MAN_BUTTON_WORD, screen)


# L2b
def test_a_word_with_no_manual_page_runs_man_once(tmp_path):
    """Topic search on a word with no manual page asks man once and shows the
    "No manual entry" page.

    The retry with a shorter section is decided by the second byte of the
    section, which a word without a section never set: it read whatever the
    stack held and, on some runs, asked man a second time through the window
    the first ask had ended."""
    workdir = str(tmp_path)
    log = os.path.join(workdir, "man-argv.log")
    bindir = os.path.join(workdir, "bin")
    os.makedirs(bindir)
    stub = os.path.join(bindir, "man")
    write_text(stub, "#!/bin/sh\nprintf '%%s\\n' \"$*\" >> \"%s\"\nexit 0\n" % log)
    os.chmod(stub, 0o755)
    env = {"PATH": bindir + os.pathsep + os.environ["PATH"]}
    env.update(sanitizer_env(workdir))
    with WpeSession(workdir, "zword\n", filename="t.c", env_extra=env,
                    wait=2.0) as w:
        w.key(CTRL_F1, delay=1.5)
        shown = wait_screen(w, "No manual entry", tmo=OPEN_WAIT_S)
        report = sanitizer_report(workdir)
        screen = screen_text(w)
    assert shown, "the page for a word without a manual entry did not open:\n%s" \
        % screen
    assert SANITIZER not in report, report_head(report)
    assert man_calls(log) == ["zword"], \
        "man was asked %s" % man_calls(log)


# --- L1: the recovery of a saved clipboard -----------------------------------

CLIPBOARD_RECOVERY = "Buffer.ESV"
CLIPBOARD_TEXT = "text the clipboard held"
RECOVERED_FILE = "t.c"
RECOVERED_TEXT = "int recovered;"
ALT_Y = "\033y"            # Show Buffer: the clipboard viewer
OTHER_FILE = "other.txt"
CLIPBOARD_TITLE = "Buffer"


def recovery_folder(tmp_path, also_file):
    """A folder with a saved clipboard, and with a saved file when @also_file."""
    write_text(os.path.join(str(tmp_path), CLIPBOARD_RECOVERY),
               CLIPBOARD_TEXT + "\n")
    if also_file:
        write_text(os.path.join(str(tmp_path), RECOVERED_FILE + ".ESV"),
                   RECOVERED_TEXT + "\n")


def check_recovered_clipboard(w, workdir):
    """The editor is up with the file named on its line on top and no report;
    the clipboard holds the saved text, and it opened no window of its own.
    Return the failure text, or "" when all of it holds."""
    report = sanitizer_report(workdir)
    if SANITIZER in report:
        return "the recovery read the window it ended:\n%s" % report_head(report)
    if not w.alive():
        return "the editor died in the recovery (exit %r)" % w.exit_code()
    buffers = count_windows(w, CLIPBOARD_TITLE)
    w.key(ALT_Y, delay=0.8)
    shown = screen_text(w)
    if CLIPBOARD_TEXT not in shown:
        return "the clipboard does not hold the saved text:\n%s" % shown
    w.key(CTRL_W, delay=0.8)
    if buffers != 0:
        return "the clipboard's copy opened %d window(s)" % buffers
    return ""


# L1
@pytest.mark.parametrize("also_file", [False, True],
                         ids=["clipboard-only", "with-a-saved-file"])
def test_a_saved_clipboard_is_recovered_without_a_window(tmp_path, also_file):
    """wpe -r in a folder holding Buffer.ESV: the text goes back on the
    clipboard (Alt-Y shows it), no window is left for the copy, the file named
    on the command line is on top, and a saved file beside it, when there is
    one, opens marked unsaved.

    The recovery ended the window of the saved clipboard and then read it to
    set the file's syntax and indent: a report under the sanitizer, and in the
    plain build a read of the name the end had released."""
    workdir = str(tmp_path)
    recovery_folder(tmp_path, also_file)
    env = sanitizer_env(workdir)
    with WpeSession(workdir, SOURCE, filename=OTHER_FILE, env_extra=env,
                    wait=2.0, args=("-r",)) as w:
        failure = check_recovered_clipboard(w, workdir)
        recovered = -1
        if not failure and also_file:
            recovered = count_windows(w, RECOVERED_FILE)
    assert not failure, failure
    if also_file:
        assert recovered == 1, \
            "the saved file %s opened %d window(s)" % (RECOVERED_FILE, recovered)


# --- L3: the composer ended by its own close key ----------------------------

AGENT_PROMPT = "AI agent task"
AGENT_KEY = "g"
COMPOSER_MARK = "Esc = done"      # the composer window's title carries the hint
SEND_ASK = "Send this prompt to the AI?"
COMPOSER_TEXT = "what the composer holds"
STREAM_START = "stream start"     # the trace line of a request that went out
FILE_NAME = "a.c"


def refuse_send_if_asked(w):
    """Answer N when the composer's Send question is up, and say whether it
    was.  The row asserts that nothing is sent; a key pressed at no question
    would land in whatever window is on top and change the file the row reads
    back."""
    if not wait_until(w, lambda: SEND_ASK in screen_text(w),
                      tmo=QUESTION_WAIT_S, what="the composer's Send question"):
        return False
    w.key("n", delay=0.8)
    return True


# L3
def test_the_composers_close_key_leaves_the_window_under_it_open(tmp_path):
    """The assistant's multi-line composer, ended by the close key the user
    presses inside it, then Esc: nothing is sent and the window that was under
    the composer is still open.

    The composer's run reads the composer's text after the close key ended it,
    and the close it does afterwards takes the window on top, which is now the
    window that was under the composer: a report under the sanitizer, and on
    the plain build the user's own window closed for him."""
    workdir = str(tmp_path)
    trace = os.path.join(workdir, "ai.trace")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "MOCK-REPLY-MARKER",
           "XWPE_AI_TRACE": trace}
    env.update(sanitizer_env(workdir))
    with WpeSession(workdir, SOURCE, filename=FILE_NAME, env_extra=env,
                    wait=2.0) as w:
        w.key(ALT.AI, delay=0.6)
        w.key(AGENT_KEY, delay=1.0)
        assert wait_screen(w, AGENT_PROMPT, tmo=OPEN_WAIT_S), screen_text(w)
        w.key(COMPOSER_TEXT, delay=0.6)
        w.key(ALT_M, delay=1.5)
        assert wait_screen(w, COMPOSER_MARK, tmo=OPEN_WAIT_S), screen_text(w)
        w.key(CTRL_W, delay=1.0)
        w.key(ESC, delay=1.0)
        w._drain(1.0)
        report = sanitizer_report(workdir)
        alive = w.alive()
        code = w.exit_code()
        screen = screen_text(w)
        asked = False
        windows = -1
        if alive and SANITIZER not in report:
            asked = refuse_send_if_asked(w)
            windows = count_windows(w, FILE_NAME)
            screen = screen_text(w)
    assert SANITIZER not in report, \
        "the composer was read after its own close key ended it:\n%s" \
        % report_head(report)
    assert alive, "the editor died in the composer's close (exit %r):\n%s" \
        % (code, screen)
    assert STREAM_START not in read_text(trace), (
        "a request went out for a composer the user had closed (the Send "
        "question %s up):\n%s"
        % ("was" if asked else "was not", read_text(trace)))
    assert windows == 1, \
        "the window under the composer is gone: the window list names %d " \
        "windows for %s:\n%s" % (windows, FILE_NAME, screen)
    assert read_text(os.path.join(workdir, FILE_NAME)) == SOURCE, \
        "the file the composer was opened from changed"


ALT_1 = "\0331"            # window 1 to the front


def composer_env(workdir, trace):
    """The assistant on the mock backend, with its trace and the sanitizer."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "MOCK-REPLY-MARKER",
           "XWPE_AI_TRACE": trace}
    env.update(sanitizer_env(workdir))
    return env


def open_composer(w):
    """Alt-A g, some text, Alt-M: the multi-line composer is on top."""
    w.key(ALT.AI, delay=0.6)
    w.key(AGENT_KEY, delay=1.0)
    assert wait_screen(w, AGENT_PROMPT, tmo=OPEN_WAIT_S), screen_text(w)
    w.key(COMPOSER_TEXT, delay=0.6)
    w.key(ALT_M, delay=1.5)
    assert wait_screen(w, COMPOSER_MARK, tmo=OPEN_WAIT_S), screen_text(w)


# L3c
def test_closing_a_window_raised_over_the_composer_leaves_the_composer_open(tmp_path):
    """F1 puts the Help window over the composer and Ctrl-W ends the Help
    window: the composer is still open, and nothing is asked or sent."""
    workdir = str(tmp_path)
    trace = os.path.join(workdir, "ai.trace")
    with WpeSession(workdir, SOURCE, filename=FILE_NAME,
                    env_extra=composer_env(workdir, trace), wait=2.0) as w:
        open_composer(w)
        w.key(F1, delay=1.5)
        w.key(CTRL_W, delay=1.2)
        screen = screen_text(w)
        report = sanitizer_report(workdir)
    assert SANITIZER not in report, report_head(report)
    assert SEND_ASK not in screen, "the composer was ended and asked:\n%s" % screen
    assert COMPOSER_MARK in screen, "the composer is gone:\n%s" % screen
    assert STREAM_START not in read_text(trace), "a request went out"


# L3d
def test_the_window_a_prompt_came_from_closed_under_the_composer(tmp_path):
    """Alt-1 in the composer brings the file window up and Ctrl-W ends it,
    then Esc ends the composer: the prompt has no window to go from, so
    nothing is asked or sent and the editor does not read the window."""
    workdir = str(tmp_path)
    trace = os.path.join(workdir, "ai.trace")
    with WpeSession(workdir, SOURCE, filename=FILE_NAME,
                    env_extra=composer_env(workdir, trace), wait=2.0) as w:
        open_composer(w)
        w.key(ALT_1, delay=1.0)
        w.key(CTRL_W, delay=1.0)
        w.key(ESC, delay=1.5)
        screen = screen_text(w)
        report = sanitizer_report(workdir)
        alive = w.alive()
    assert SANITIZER not in report, report_head(report)
    assert alive, "the editor died when the prompt's window was gone:\n%s" % screen
    assert SEND_ASK not in screen, "the prompt was sent from a closed window"
    assert STREAM_START not in read_text(trace), "a request went out"


# L3e
def test_the_composer_closes_by_name_when_another_window_is_on_top(tmp_path):
    """Alt-1 in the composer, then Esc, then No: the composer ends and the
    file window, which was on top, stays open."""
    workdir = str(tmp_path)
    trace = os.path.join(workdir, "ai.trace")
    with WpeSession(workdir, SOURCE, filename=FILE_NAME,
                    env_extra=composer_env(workdir, trace), wait=2.0) as w:
        open_composer(w)
        w.key(ALT_1, delay=1.0)
        w.key(ESC, delay=1.5)
        asked = refuse_send_if_asked(w)
        screen = screen_text(w)
        report = sanitizer_report(workdir)
        windows = count_windows(w, FILE_NAME) if w.alive() else -1
    assert SANITIZER not in report, report_head(report)
    assert asked, "the Send question never came:\n%s" % screen
    assert windows == 1, "%s is open %d times:\n%s" % (FILE_NAME, windows, screen)
    assert COMPOSER_MARK not in screen, "the composer is still open:\n%s" % screen


# L3b
def test_a_letter_after_the_composers_close_key_goes_to_the_window_under_it(tmp_path):
    """The composer's own close key is a cancel and needs no Esc after it:
    nothing is sent, and the next letter typed is in the window that was
    under the composer."""
    workdir = str(tmp_path)
    trace = os.path.join(workdir, "ai.trace")
    env = composer_env(workdir, trace)
    with WpeSession(workdir, SOURCE, filename=FILE_NAME, env_extra=env,
                    wait=2.0) as w:
        open_composer(w)
        w.key(CTRL_W, delay=1.0)
        w.key("z", delay=1.0)
        report = sanitizer_report(workdir)
        alive = w.alive()
        screen = screen_text(w)
    assert SANITIZER not in report, report_head(report)
    assert alive, "the editor died after the composer's close key:\n%s" % screen
    assert STREAM_START not in read_text(trace), "a request went out"
    assert "z" + SOURCE.strip() in screen, \
        "the letter did not land in the window under the composer:\n%s" % screen


# --- L5: the help key for the other kind, from inside the Help window -------

HELP_FIRST = "editor-help-then-info"
INFO_FIRST = "info-then-editor-help"


def info_top_node(body):
    """An Info file of one node, Top, holding @body: what Help > Info opens."""
    return ("This is xwpe.info.\n%s\nFile: xwpe.info,  Node: Top,  Up: (dir)\n"
            "\n%s\n" % (IFE, body))


# L5
@pytest.mark.parametrize("order", [HELP_FIRST, INFO_FIRST])
def test_the_help_key_for_the_other_kind_from_inside_help(tmp_path, order):
    """The Help window is on top and the help key for the other kind is
    pressed: one Help window, showing the other kind, and no report.

    The kind the window holds is not the kind asked for, so the window is
    ended and another is opened for it; the open reads the desk of the window
    that was ended one statement before, which is the window the key came
    from.  Both orders of the two keys are driven: the editor help first and
    then Info, and Info first and then the editor help."""
    workdir = str(tmp_path)
    infodir = os.path.join(workdir, "info")
    os.makedirs(infodir)
    write_text(os.path.join(infodir, "xwpe.info"),
               info_top_node(INFO_NODE_MARKER))
    # The info folder is the user's own setting: a start folder's xwperc may
    # not set it, so it stands in his own file (the session's HOME is the workdir).
    own = os.path.join(workdir, ".config", "xwpe")
    os.makedirs(own)
    write_text(os.path.join(own, "xwperc"),
               "[General]\nInfoDir : %s\n" % infodir)
    env = sanitizer_env(workdir)
    with WpeSession(workdir, SOURCE, filename="t.c", env_extra=env,
                    wait=2.0) as w:
        if order == HELP_FIRST:
            w.key(F1, delay=1.5)
            assert wait_screen(w, HELP_BAR_MARK, tmo=OPEN_WAIT_S), \
                screen_text(w)
        w.key(ALT.HELP, "i", delay=1.5)
        info_shown = wait_screen(w, INFO_NODE_MARKER, tmo=OPEN_WAIT_S)
        w.key(F1, delay=1.5)
        report = sanitizer_report(workdir)
        alive = w.alive()
        code = w.exit_code()
        screen = screen_text(w)
        helps = -1
        if alive and SANITIZER not in report and HELP_BAR_MARK in screen:
            helps = count_windows(w, "Help")
    assert SANITIZER not in report, \
        "the other kind of help was opened through the Help window the key " \
        "had ended:\n%s" % report_head(report)
    assert alive, \
        "the editor died on the help key for the other kind (exit %r):\n%s" \
        % (code, screen)
    assert info_shown, \
        "Help > Info never showed its node, so the row never reached the kind " \
        "switch:\n%s" % screen
    assert helps == 1, \
        "the window list names %d Help windows, and the Help viewer's own bar " \
        "%s up:\n%s" % (helps, "was" if HELP_BAR_MARK in screen else "was not",
                        screen)


# --- L6: close the window the command found, not the one now on top ---------


def assert_no_sanitizer_report(tmp_path, w):
    """The action left the editor alive and wrote no sanitizer report."""
    report = sanitizer_report(tmp_path)
    assert w.alive(), report_head(report) or screen_text(w)
    assert not report, report_head(report)


# @scenario SC-window-lifetime-L6
@needs("gcc")
def test_make_replaces_the_messages_window_on_top(tmp_path):
    """F9 with Messages above its source ends that Messages window and opens
    the new one through the desk, leaving the source beneath it whole."""
    with WpeSession(str(tmp_path), SOURCE, filename="t.c", wait=1.5,
                    env_extra=sanitizer_env(tmp_path)) as w:
        w.key(F9, delay=0.5)
        assert wait_until(w, lambda: (tmp_path / "t.e").exists(), OPEN_WAIT_S), \
            screen_text(w)
        assert wait_screen(w, "Messages", tmo=OPEN_WAIT_S), screen_text(w)
        w.key(F9, delay=2.0)
        assert_no_sanitizer_report(tmp_path, w)
        assert count_windows(w, "Messages") == 1, screen_text(w)
        assert count_windows(w, "t.c") == 1, screen_text(w)


# @scenario SC-window-lifetime-L6
@needs("gcc", "gdb")
def test_remove_all_watches_from_the_watches_window(tmp_path):
    """Remove All, asked with Watches itself on top, ends that window and
    returns to the source without touching an ended window."""
    with WpeSession(str(tmp_path), SOURCE, filename="t.c", wait=1.5,
                    env_extra=sanitizer_env(tmp_path)) as w:
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("1", ENTER, delay=0.8)
        assert wait_screen(w, "Watches", tmo=OPEN_WAIT_S), screen_text(w)
        w.key(CTRL_G, "a", delay=1.0)
        assert_no_sanitizer_report(tmp_path, w)
        assert count_windows(w, "Watches") == 0, screen_text(w)
        assert count_windows(w, "t.c") == 1, screen_text(w)
        w.menu(ALT.DEBUG, "q", delay=0.5)


# @scenario SC-window-lifetime-L6
def test_clear_desktop_escape_keeps_the_unsaved_window_whole(tmp_path):
    """Escape at the save question stops Clear Desktop: the kept source still
    has its edit, its window is open and no ended window was touched."""
    with WpeSession(str(tmp_path), SOURCE, filename="t.c", wait=1.5,
                    env_extra=sanitizer_env(tmp_path)) as w:
        w.key("Q", delay=0.3)
        w.menu(ALT.SYSTEM, "c", delay=0.8)
        assert wait_screen(w, "NOT saved", tmo=QUESTION_WAIT_S), screen_text(w)
        w.key(ESC, delay=0.8)
        assert_no_sanitizer_report(tmp_path, w)
        assert count_windows(w, "t.c") == 1, screen_text(w)
        assert "Qint main(void)" in screen_text(w), screen_text(w)
        assert read_text(tmp_path / "t.c") == SOURCE


# --- L7: a File Manager and a list ended under a waiting assistant task -----
#
# The assistant's check before a task keeps the window it was asked from and
# repaints its waiting line through it about eight times a second.  A task
# asked from a File Manager or from a project list must be let go of when that
# window ends, as it is for a text window.

FILE_MANAGER = "file-manager"
PROJECT_LIST = "project-list"
BACKLOG = 4
WAITING_LINE = "[AI] "        # the start of a waiting task's pane line
# The key each kind answers its own close with.  The File Manager's name field
# takes a plain key as text, so its own leaving key is Esc; a list closes with
# the key its bottom bar names.
CLOSE_KEYS = {FILE_MANAGER: ESC, PROJECT_LIST: CTRL_W}


class StalledModels(threading.Thread):
    """A loopback server that takes connections and never answers.

    The assistant's check connects and then asks the backend for its models; a
    server that takes the request and says nothing keeps that listing out, so
    the task's waiting line spins while the row ends the window the task was
    asked from.  No reply is ever written, so no request can be answered and
    nothing but the wait is measured."""

    def __init__(self):
        threading.Thread.__init__(self)
        self.daemon = True
        self.taken = 0
        self._held = []
        self._sock = socket.socket()
        self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._sock.bind(("127.0.0.1", 0))
        self._sock.listen(BACKLOG)
        self.url = "http://127.0.0.1:%d" % self._sock.getsockname()[1]

    def run(self):
        while True:
            try:
                conn, _ = self._sock.accept()
            except OSError:
                return
            self._held.append(conn)
            self.taken += 1

    def stop(self):
        """Stop taking connections and let go of the ones still held."""
        try:
            self._sock.close()
        except OSError:
            pass
        for conn in self._held:
            try:
                conn.close()
            except OSError:
                pass


def open_file_manager(w):
    """F3: the File Manager comes to the front."""
    w.key(F3, delay=0.6)
    assert wait_until(w, lambda: markers_up(w, FILE_MANAGER_MARKERS),
                      tmo=OPEN_WAIT_S, what="the File Manager"), screen_text(w)


def open_project_window(w):
    """Alt-P p, Enter (focus Files), Enter (open demo.prj): the project's file
    list comes to the front."""
    w.key(ALT_P, "p", delay=0.8)
    w.key(ENTER, ENTER, delay=1.0)
    assert wait_until(w, lambda: markers_up(w, PROJECT_MARKERS),
                      tmo=OPEN_WAIT_S, what="the project window"), screen_text(w)


def open_the_window_of(kind, w):
    """Open the window of @kind that the row then ends under the task."""
    if kind == FILE_MANAGER:
        open_file_manager(w)
        return FILE_MANAGER_MARKERS
    open_project_window(w)
    return PROJECT_MARKERS


def project_folder(tmp_path, filename):
    """A folder with a source and a demo.prj that lists it."""
    write_text(os.path.join(str(tmp_path), "main.c"), SOURCE)
    write_text(os.path.join(str(tmp_path), PROJECT_FILE), PROJECT)
    return filename


def assistant_env(folder, url, trace):
    """The assistant on a backend whose model listing the row's server never
    answers, so the check before a task waits with its line spinning."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
           "XWPE_AI_ENDPOINT": url, "XWPE_AI_MODEL": "",
           "XWPE_AI_TRACE": str(trace)}
    env.update(sanitizer_env(folder))
    return env


def task_is_waiting(w, server):
    """The task's check is out on the wire and its waiting line is painted.

    From here the task holds the window it was asked from and repaints through
    it several times a second, which is the state the row then ends."""
    return server.taken >= SERVER_TAKEN and WAITING_LINE in screen_text(w)


# L7
@pytest.mark.parametrize("kind", [FILE_MANAGER, PROJECT_LIST])
def test_a_window_ended_over_a_waiting_assistant_task_leaves_the_task_running(
        tmp_path, kind):
    """An assistant task asked from the editor window waits for the backend's
    models; the user opens a File Manager, or a project's file list, over it
    and ends that window with its own close key: the window is gone, the file
    window is still open, the editor takes keys, nothing reports, and the task
    is still waiting with its line repainted, not dropped.

    The task keeps the editor window it was asked from and repaints its
    waiting line through it several times a second.  The end of another window
    tells the assistant to let go of that window only, so the heartbeat
    neither paints through anything gone nor loses a task that is not the
    ended window's."""
    workdir = str(tmp_path)
    trace = os.path.join(workdir, "ai.trace")
    filename = project_folder(tmp_path, "main.c") if kind == PROJECT_LIST \
        else "a.c"
    server = StalledModels()
    server.start()
    try:
        with WpeSession(workdir, SOURCE, filename=filename,
                        env_extra=assistant_env(workdir, server.url, trace),
                        wait=2.0) as w:
            w.key(ALT.AI, delay=0.6)
            w.key("a", delay=1.0)
            assert wait_until(w, lambda: task_is_waiting(w, server),
                              tmo=OPEN_WAIT_S,
                              what="the task's waiting line, with its model "
                                   "listing out on the wire"), screen_text(w)
            markers = open_the_window_of(kind, w)
            w.key(CLOSE_KEYS[kind], delay=1.0)
            w._drain(HEARTBEAT_WATCH_S)
            gone = not markers_up(w, markers)
            still_waiting = wait_until(
                w, lambda: WAITING_LINE in screen_text(w), tmo=OPEN_WAIT_S,
                what="the task's waiting line after the window ended")
            report = sanitizer_report(workdir)
            alive = w.alive()
            code = w.exit_code()
            screen = screen_text(w)
            windows = -1
            if alive and SANITIZER not in report and gone:
                windows = count_windows(w, filename)
    finally:
        server.stop()
    assert SANITIZER not in report, \
        "the waiting task painted through the %s its close had ended:\n%s" \
        % (kind, report_head(report))
    assert alive, \
        "the editor died after the %s closed under the waiting task " \
        "(exit %r):\n%s" % (kind, code, screen)
    assert gone, "the close key did not end the %s:\n%s" % (kind, screen)
    assert still_waiting, \
        "the task did not keep waiting after the %s ended:\n%s" % (kind, screen)
    assert windows == 1, \
        "the window list names %d windows for %s:\n%s" % (windows, filename,
                                                          screen)
