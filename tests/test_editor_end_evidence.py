"""What the editor does with pending work when it ends: the evidence.

Each row asks the tree one question about its own end and asserts the answer
a user should get.  A row the tree does not answer yet is recorded as an
incoherence, so the suite stays green while the answer is missing and the
review queue names it; `--runxfail` shows what the tree does instead.

The questions:

1. Quit with a debug session stopped and one unsaved file, Esc at the save
   question: is the session still there?  (`e_quit` ends the debugger before
   any question is asked, we_fl_fkt.c.)
2. Quit with three unsaved files, Esc at the second question: how many
   windows are left?  (the close loop closes from the top and returns at the
   first window that stays.)
3. Quit during a turn, a command of the assistant, a build, a program run:
   is the work named, and is every process gone after the exit?
4. Quit with a review of the assistant's changes owed: is it named, and is
   it offered at the next start?
5. Is the conversation on disk after a quit in the middle of a turn?
6. SIGTERM and SIGHUP with an unsaved file, a build and a command pending:
   what do the terminal lines say, what is on disk, what is left running?
7. The wastebasket question, answered with Cancel, after every window was
   closed.
9. Are the breakpoints of a project kept across a restart?

The close button of a graphical window while a box is open (8) is asked in
the X11 layer's own file, tests/x11/test_editor_end_evidence.py.

Run: tests/.venv/bin/python -m pytest -q tests/test_editor_end_evidence.py
"""
import os
import signal

import pytest

import gui_owner
import program_gate
from build_config import requires
from wpe_driver import (ALT, WpeSession, incoherence, title_row, wait_screen,
                        wait_until)
from test_ai_agent_run_contracts import _start_agent
from test_ai_changeset import (REVIEW_KEY_ROW, _review_missing,
                               _wait_review)
from test_child_ends import _open_file, _read_pid, _write_executable
from test_debugger_ends import _end_if_left, _gone, _wait_gone
from test_legacy_debuggers import (_session, _start_session, _wait_for,
                                   C_BREAK_LINE)
from test_signal_save import wait_for_exit

ESC = "\033"
ENTER = "\r"
ALT_C = "\033c"                   # Compile: the build of one file
CTRL_F9 = "\033[20;5~"            # Run the program of this file
CTRL_G = "\x07"                   # the debugger's prefix
END_LINE = "End of Debugging"     # what a debug session's end says
# What a question before the end says, today and as the one box will: a row
# waits for any of them, so the same keys work before and after the change.
QUESTION_WORDS = ("NOT saved", "unsaved changes", "Quit xwpe?")
# The words of the one box, whichever kinds it lists.
QUIT_BOX_WORDS = ["Quit xwpe?", "assistant is working"]
SEED_C = "int main(void){return 0;}\n"
# How long a row waits for the one question a quit asks, and for the screen
# to show what the answer did (seconds, stretched by the wait scale).
ASK_S = 12
SETTLED_S = 6
EDITOR_END_S = 15
BUILD_START_S = 20
STUB_PID_FILE = "stub.pid"
BUILD_PID_FILE = "build.pid"
RUN_PID_FILE = "run.pid"


class PremiseFailed(Exception):
    """A row could not start the situation it asks about.  Not an
    AssertionError: the marker of a known incoherence names AssertionError
    only, so a premise that fails fails the run instead of hiding behind it."""


def _premise(condition, text):
    """Raise PremiseFailed with @text unless @condition holds."""
    if not condition:
        raise PremiseFailed(text)


def _blob(w):
    """The screen as one text."""
    return "\n".join(w.display(drain=0))


def _line_naming(said, *words):
    """True when one line of @said holds every one of @words: what the
    terminal says of one kind of work by that kind's own words, so a line
    about another kind never stands for it."""
    for line in said.lower().splitlines():
        if all(word in line for word in words):
            return True
    return False


def _text_of(path):
    """The text of @path, or why it cannot be read."""
    try:
        with open(str(path)) as fh:
            return fh.read()
    except OSError as exc:
        return "<%s: %s>" % (path, exc.strerror)


def _said_after(w, before):
    """What the editor printed after the point @before of its output, with
    the terminal's control bytes left out: the lines a user reads once the
    editor gave the terminal back."""
    said = bytes(w.raw[before:])
    return "".join(chr(c) for c in said if c >= 0x20 or c == 0x0a)


def _ask_or_end(w, needles, tmo=ASK_S):
    """Read the editor until one of @needles is on screen or it has ended.

    Returns (the needle found, or None; the exit code, or None while it
    runs).  A quit that asks nothing ends the editor at once, so a row that
    waits only for a question would wait its whole length for nothing.
    """
    found = []

    def answered():
        blob = _blob(w)
        for needle in needles:
            if needle in blob:
                found.append(needle)
        return bool(found) or not w.alive()

    reached = wait_until(w, answered, tmo,
                         what="a quit question or the editor's end")
    if not reached:
        answered()          # the deadline passed: one last look at the screen
    return (found[0] if found else None), w.exit_code()


def _windows_open(w, names):
    """The names of @names whose window title is still on screen."""
    disp = w.display(drain=0)
    return [name for name in names if title_row(disp, name) >= 0]


def _question(w, tmo=ASK_S):
    """True once a question the editor asks before it ends is on screen."""
    return wait_until(w,
                      lambda: any(word in _blob(w) for word in QUESTION_WORDS),
                      tmo, what="a question before the end")


# ---- 1. a debug session and an unsaved file -------------------------------


# @scenario SC-editor-end-60
@incoherence("a quit ends the debug session before the save question is asked",
            strict=True)
def test_quit_esc_keeps_a_stopped_debug_session(tmp_path):
    """Quit with a debug session stopped at its breakpoint and one unsaved
    file, Esc at the save question: the session is still there, stopped where
    it was.  Nothing may be ended before the user has answered."""
    pid = 0
    try:
        with _session(tmp_path, "sdb",
                      extra={"XWPE_STUB_PID_FILE":
                             str(tmp_path / STUB_PID_FILE)}) as w:
            _start_session(w, tmp_path, "sdb")
            pid = _read_pid(str(tmp_path / STUB_PID_FILE))
            _premise(pid, "the debugger stand-in wrote no PID")
            _premise(not _gone(pid),
                     "the debugger stand-in (pid %d) ended before the quit" % pid)
            w.key("x", delay=0.4)             # the source window is unsaved
            w.menu(ALT.FILE, "q", delay=0.0)
            assert _question(w), \
                "the save question never came:\n%s" % _blob(w)
            w.key(ESC, delay=0.4)
            blob = _blob(w)
            alive = w.alive()
            mark = w.mark_line()
            assert alive and mark == C_BREAK_LINE and not _gone(pid) \
                and END_LINE not in blob, (
                    "Esc at the save question should leave the session as it "
                    "was: editor alive=%s, the stop's mark on line %r (it was "
                    "%d), %r on screen=%s, the debugger stand-in (pid %d) "
                    "gone=%s\n%s"
                    % (alive, mark, C_BREAK_LINE, END_LINE,
                       END_LINE in blob, pid, _gone(pid), blob))
    finally:
        _end_if_left(pid)


# ---- 2. three unsaved files, Esc at the second question -------------------

# The three windows the row opens, and the seed each holds on disk: a quit
# that is not agreed to writes none of them.
THREE_SEEDS = (("a.c", "int a;\n", "1"), ("b.c", "int b;\n", "2"),
               ("c.c", "int c;\n", "3"))


def _file_text(folder, name):
    with open(os.path.join(str(folder), name)) as fh:
        return fh.read()


def _written(folder):
    """The names of the three whose file on disk is no longer its seed."""
    return [name for name, seed, _key in THREE_SEEDS
            if _file_text(folder, name) != seed]


# @scenario SC-editor-end-61
@incoherence("a quit closes every window above the one that answered Esc",
            strict=True)
def test_quit_esc_keeps_every_unsaved_window(tmp_path):
    """Three unsaved files, Quit, the first question given up and Esc at the
    next: all three windows are still open and none of the files was written.
    Nothing may be closed before the user agreed to end the session; today
    the window above the one that answered Esc is already gone."""
    for name, seed, _key in THREE_SEEDS[1:]:
        (tmp_path / name).write_text(seed)
    names = tuple(name for name, _seed, _key in THREE_SEEDS)
    with WpeSession(str(tmp_path), THREE_SEEDS[0][1], filename=names[0],
                    wait=1.5) as w:
        for name, _seed, key in THREE_SEEDS:
            if name != names[0]:
                _open_file(w, name)
            w.key(key, delay=0.4)
        _premise(_windows_open(w, names) == list(names),
                 "the row needs three open windows:\n%s" % _blob(w))
        w.menu(ALT.FILE, "q", delay=0.0)
        _premise(_question(w), "the first question never came:\n%s" % _blob(w))
        w.key("n", delay=0.4)                 # today: the top window is given up
        asked_again = _question(w, tmo=SETTLED_S)   # today: the next window asks
        w.key(ESC, delay=0.4)                 # and this one stays
        left = _windows_open(w, names)
        written = _written(tmp_path)
        assert left == list(names) and not written, (
            "Esc should leave every window open and write nothing: still "
            "open %r of %r, written %r, a second question asked=%s, the "
            "editor alive=%s\n%s"
            % (left, list(names), written, asked_again, w.alive(), _blob(w)))


# ---- 7. the wastebasket question ------------------------------------------

WASTEBASKET = ".wastebasket"      # below the editor's home folder
DELETE_BOX = "Delete Directory"
WASTEBASKET_LINE = "Empty the wastebasket"   # the check box of the one box


# @scenario SC-editor-end-62
@incoherence("the wastebasket question comes after every window was closed",
            strict=True)
def test_quit_with_a_wastebasket_question_keeps_the_window(tmp_path):
    """Quit with entries in the wastebasket and its question on: Cancel in
    the "Delete Directory" box leaves the window that was open still open.
    Today the question comes after every window was closed and the options
    were written, so Cancel leaves an empty desk."""
    basket = tmp_path / WASTEBASKET
    basket.mkdir()
    (basket / "old.txt").write_text("gone\n")
    with WpeSession(str(tmp_path), SEED_C, wait=1.5) as w:
        w.menu(ALT.FILE, "q", delay=0.0)
        # Today the question is the "Delete Directory" box after every window
        # was closed; once the wastebasket is a check box of the one box, it
        # is that box.  The row takes either form.
        asked, _code = _ask_or_end(w, [DELETE_BOX, WASTEBASKET_LINE])
        before = _blob(w)
        _premise(asked, "the wastebasket question never came:\n%s" % before)
        w.key(ESC, delay=0.4)                 # Cancel
        left = _windows_open(w, ("t.c",))
        assert w.alive() and left, (
            "Cancel in the wastebasket question should leave the window "
            "open: alive=%s, windows %r, the entries %r\n%s"
            % (w.alive(), left, sorted(os.listdir(str(basket))), _blob(w)))


# ---- 3. a build, and a program that runs ----------------------------------

# A compiler that names its PID and holds at the row's gate, so the build is
# still running when the row quits.
HOLDING_COMPILER = """#!/bin/sh
echo $$ > "$BUILD_PID"
@@STAY@@
"""

# A program that does the same, run with Ctrl-F9 in a window of its own.
HOLDING_PROGRAM = """#!/bin/sh
echo $$ > "$RUN_PID"
@@STAY@@
"""


def _holding_env(tmp_path, gate, script, name, pid_file, var):
    """A PATH with @script as the compiler it holds, and the file the
    stand-in writes its PID into."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    _write_executable(str(bindir / name), gate.fill_markers(script, "sh"))
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            var: str(tmp_path / pid_file)}


# @scenario SC-editor-end-63
@incoherence("a quit ends a running build without a word", strict=True)
def test_quit_names_a_running_build(tmp_path):
    """Quit while a build runs: one question names the build, and Esc leaves
    it running.  Today no question comes and the build is ended by the exit."""
    gate = program_gate.ProgramGate(tmp_path)
    env = _holding_env(tmp_path, gate, HOLDING_COMPILER, "gcc",
                       BUILD_PID_FILE, "BUILD_PID")
    pid = 0
    try:
        with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
            w.key(ALT_C, delay=0.4)
            _premise(_wait_for(w, lambda: _read_pid(str(tmp_path / BUILD_PID_FILE)),
                               BUILD_START_S),
                     "the compiler stand-in did not start:\n%s" % _blob(w))
            pid = _read_pid(str(tmp_path / BUILD_PID_FILE))
            w.menu(ALT.FILE, "q", delay=0.0)
            asked, code = _ask_or_end(w, ["A build is running"])
            gone = _gone(pid)
            assert asked == "A build is running", (
                "the quit should ask one question naming the build: asked=%r, "
                "the editor's exit code=%r, the compiler (pid %d) gone=%s\n%s"
                % (asked, code, pid, gone, _blob(w)))
            w.key(ESC, delay=0.4)
            assert not _gone(pid), \
                "Esc should leave the build running (pid %d)" % pid
            assert w.alive(), "Esc at the question should keep the editor"
    finally:
        gate.close()
        _end_if_left(pid)


# @scenario SC-editor-end-64
def test_a_running_program_takes_the_quit_key_and_ends_with_the_editor(tmp_path):
    """Ctrl-F9 on a program that holds: every key but Ctrl-C goes to the
    program, so the quit key never reaches the editor and no question can be
    asked.  The evidence this row takes is what the tree does with the
    program when the editor is ended from outside: it is gone with the
    editor.  This is the tree's answer today and the row keeps it."""
    gate = program_gate.ProgramGate(tmp_path)
    script = gate.fill_markers(HOLDING_PROGRAM, "sh")
    path = tmp_path / "r.sh"
    path.write_text(script)
    os.chmod(str(path), 0o755)
    env = {"RUN_PID": str(tmp_path / RUN_PID_FILE)}
    pid = 0
    try:
        with WpeSession(str(tmp_path), script, filename="r.sh", wait=1.5,
                        env_extra=env) as w:
            w.key(CTRL_F9, delay=0.4)
            assert _wait_for(w, lambda: _read_pid(str(tmp_path / RUN_PID_FILE)),
                             BUILD_START_S), \
                "the program did not start:\n%s" % _blob(w)
            pid = _read_pid(str(tmp_path / RUN_PID_FILE))
            w.key(ALT.FILE, "q", delay=0.4)   # the program takes these keys
            asked, code = _ask_or_end(w, ["is running"], tmo=SETTLED_S)
            assert asked is None and code is None, (
                "the quit keys should reach the program, not the editor: "
                "asked=%r, exit code=%r\n%s" % (asked, code, _blob(w)))
            os.kill(w.proc.pid, signal.SIGTERM)
            assert wait_for_exit(w, EDITOR_END_S) is not None, \
                "the editor is still running after SIGTERM"
            assert _wait_gone(pid), \
                "the program (pid %d) outlived the editor" % pid
    finally:
        gate.close()
        _end_if_left(pid)


# ---- 3, 4 and 5. the assistant's turn, its command and its review ---------

AI_TRACE = "ai.trace"
WORKING_LINE = "[agent] working"
TURN_START_S = 30
COMMAND_PID_FILE = "command.pid"
TASK = "say what you mean"
LATE_REPLY = "DONE the answer came"
# A command of the assistant that names its PID and holds at the row's gate.
# The PID's file is in the script's own text: the environment a command of
# the assistant runs in is the editor's choice, not the row's.
HOLDING_COMMAND = """#!/bin/sh
echo $$ > %s
@@STAY@@
"""
WRITE_REPLY = "TOOL write_file out.txt\nhello\n@@END@@TURN@@DONE wrote"


def _ai_env(tmp_path, reply, policy="auto", **more):
    """The mock backend's environment: its reply, the policy and the trace
    the row reads.  A row whose assistant changes files in the folder moves
    the trace out of it, so the change list does not hold the trace."""
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": policy,
        "XWPE_AI_CONTAIN": "off",
        "XWPE_AI_TRACE": str(tmp_path / AI_TRACE),
    }
    env.update(more)
    return env


def _state_below(folder):
    """Every path the editor left below its own places in @folder (its home
    folder for the row), as names relative to it: where the state of a
    session lives, and what is left of it."""
    found = []
    for own in (".local", ".config", ".xwpe", ".wastebasket"):
        root = os.path.join(str(folder), own)
        for dirpath, _dirs, files in os.walk(root):
            for name in files:
                found.append(os.path.relpath(os.path.join(dirpath, name),
                                             str(folder)))
    return sorted(found)


def _command_env(tmp_path, gate):
    """The environment of a row whose assistant command holds at @gate: the
    stand-in the reply runs, written with the file it names its PID in."""
    standin = tmp_path / "standin"
    standin.write_text(gate.fill_markers(
        HOLDING_COMMAND % str(tmp_path / COMMAND_PID_FILE), "sh"))
    os.chmod(str(standin), 0o755)
    return _ai_env(tmp_path, "TOOL run_command ./standin@@TURN@@DONE ran")


def _conversation_files(folder):
    """Every conversation file below @folder: the editor's state folder is
    below the home folder the row gave it."""
    found = []
    for root, _dirs, files in os.walk(str(folder)):
        for name in files:
            if name.endswith(".session"):
                found.append(os.path.join(root, name))
    return found


# @scenario SC-editor-end-65
@requires("enable-ai")
@incoherence("a quit ends a turn of the assistant without a word", strict=True)
def test_quit_names_a_running_turn(tmp_path):
    """Quit while the assistant works on a request: one question names the
    turn, and Esc leaves it running until its reply comes."""
    env = _ai_env(tmp_path, LATE_REPLY,
                  **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 8000))
    with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
        _start_agent(w, TASK, delay=0.6)
        _premise(wait_screen(w, WORKING_LINE, TURN_START_S),
                 "the turn never started:\n%s" % _blob(w))
        w.menu(ALT.FILE, "q", delay=0.0)
        asked, code = _ask_or_end(w, ["assistant is working"])
        assert asked == "assistant is working", (
            "the quit should ask one question naming the turn: asked=%r, the "
            "editor's exit code=%r\n%s" % (asked, code, _blob(w)))
        w.key(ESC, delay=0.4)
        assert w.alive() and WORKING_LINE in _blob(w), (
            "Esc should leave the turn running: alive=%s\n%s"
            % (w.alive(), _blob(w)))


# @scenario SC-editor-end-66
@requires("enable-ai")
@incoherence("a quit ends a command of the assistant without a word",
            strict=True)
def test_quit_names_a_running_command_of_the_assistant(tmp_path):
    """Quit while a command of the assistant runs: one question names it, Esc
    leaves it running, and the quitting button leaves no process behind."""
    gate = program_gate.ProgramGate(tmp_path)
    env = _command_env(tmp_path, gate)
    pid = 0
    try:
        with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
            _start_agent(w, TASK, delay=0.6)
            _premise(_wait_for(w, lambda: _read_pid(str(tmp_path / COMMAND_PID_FILE)),
                               TURN_START_S),
                     "the command never started:\n%s\n%s"
                     % (_blob(w), _text_of(tmp_path / AI_TRACE)))
            pid = _read_pid(str(tmp_path / COMMAND_PID_FILE))
            w.menu(ALT.FILE, "q", delay=0.0)
            asked, code = _ask_or_end(w, ["command of the assistant"])
            gone = _gone(pid)
            assert asked == "command of the assistant", (
                "the quit should ask one question naming the command: "
                "asked=%r, the editor's exit code=%r, the command (pid %d) "
                "gone=%s\n%s" % (asked, code, pid, gone, _blob(w)))
            w.key(ESC, delay=0.4)
            assert not _gone(pid), \
                "Esc should leave the command running (pid %d)" % pid
    finally:
        gate.close()
        _end_if_left(pid)


# @scenario SC-editor-end-67
@requires("enable-ai")
def test_an_owed_review_is_lost_at_the_end_and_the_changes_stay(tmp_path):
    """The editor ends from outside while a review of the assistant's changes
    is owed: the changed file holds the assistant's text, the before images
    are still below the state folder, and the next start in the folder offers
    no review.  The review is lost and the changes stay in the files, which is
    what the one box will say.  The quit key does not reach the editor with the
    review open (it holds the keys), so the row ends it by signal.  A plain
    row: it records what is true today and what the box must keep telling."""
    trace = gui_owner.beside_row(tmp_path, ".ai-trace")
    env = _ai_env(tmp_path, WRITE_REPLY, XWPE_AI_TRACE=trace)
    with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
        _start_agent(w, TASK, delay=0.6)
        _premise(_wait_review(w), _review_missing(w))
        _premise((tmp_path / "out.txt").exists(),
                 "the row needs a change to review:\n%s" % _text_of(trace))
        os.kill(w.proc.pid, signal.SIGTERM)
        ended = wait_for_exit(w, EDITOR_END_S)
    left = _state_below(tmp_path)
    before_images = [name for name in left if "/checkpoints/" in name]
    changed = _text_of(tmp_path / "out.txt")
    with WpeSession(str(tmp_path), SEED_C, filename="again.c", wait=1.5,
                    env_extra=_ai_env(tmp_path, LATE_REPLY)) as w:
        offered = wait_screen(w, REVIEW_KEY_ROW, SETTLED_S)
        again = _blob(w)
    assert ended is not None and "hello" in changed and before_images \
        and not offered, (
            "the end by signal should leave the assistant's text in the file "
            "and its before images below checkpoints/, and the next start "
            "should offer no review: the editor ended=%r, the file holds %r, "
            "the before images are %r, the next start offered a review=%s\n%s"
            % (ended, changed, before_images, offered, again))


# @scenario SC-editor-end-68
@requires("enable-ai")
@incoherence("a quit in the middle of a turn keeps no conversation", strict=True)
def test_a_quit_in_a_turn_keeps_the_conversation(tmp_path):
    """Quit while the assistant works: the conversation is on disk and holds
    the user's message, so the next start can go on from it.  Today the quit
    ends the editor at once; once the quit asks, the row answers the box with
    the quitting button."""
    env = _ai_env(tmp_path, LATE_REPLY,
                  **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 8000))
    with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
        _start_agent(w, TASK, delay=0.6)
        _premise(wait_screen(w, WORKING_LINE, TURN_START_S),
                 "the turn never started:\n%s" % _blob(w))
        w.menu(ALT.FILE, "q", delay=0.0)
        asked, _code = _ask_or_end(w, QUIT_BOX_WORDS)
        if asked:
            w.key("q", delay=0.4)             # the quitting button
        assert wait_for_exit(w, EDITOR_END_S) is not None, \
            "the editor is still running after the quit"
    found = _conversation_files(tmp_path)
    held = [(path, _text_of(path)) for path in found]
    assert any(TASK in text for _path, text in held), (
        "the conversation of the turn should be on disk with the user's "
        "message %r: the files below the folder are %r" % (TASK, held))


# ---- 6. an end nobody was asked about -------------------------------------

TYPED = "hello pending work"
# The past-tense form the report of an end nobody was asked about uses for
# what it stopped; a window's work is named by its .ESV file instead.
REPORT_STOPPED = "stopped"
BOTH_SIGNALS = [signal.SIGTERM, signal.SIGHUP]


def _signal_and_said(w, sig):
    """Send @sig to the editor, wait for its end, and return (the exit code,
    what it printed from the signal on)."""
    before = len(w.raw)
    os.kill(w.proc.pid, sig)
    return wait_for_exit(w, EDITOR_END_S), _said_after(w, before)


# @scenario SC-editor-end-69
@pytest.mark.parametrize("sig", BOTH_SIGNALS)
def test_a_signal_names_the_unsaved_window_it_kept(tmp_path, sig):
    """A signal with one unsaved window: the work is in its .ESV file and the
    lines printed after the terminal was given back name that file."""
    with WpeSession(str(tmp_path), "", wait=1.5) as w:
        w.key(TYPED, delay=0.6)
        assert TYPED in _blob(w), \
            "the typed text never reached the buffer:\n%s" % _blob(w)
        code, said = _signal_and_said(w, sig)
        saved = tmp_path / "t.c.ESV"
        assert code is not None and saved.exists() \
            and TYPED in _text_of(saved) and saved.name in said, (
                "the report should name the file it kept: exit code=%r, the "
                "files %r, the lines after the signal %r"
                % (code, sorted(os.listdir(str(tmp_path))), said))


# @scenario SC-editor-end-70
@pytest.mark.parametrize("sig", BOTH_SIGNALS)
@incoherence("the end a signal makes does not name the build it stopped",
            strict=True)
def test_a_signal_names_the_build_it_stopped(tmp_path, sig):
    """A signal while a build runs: the build is gone and one line printed
    after the terminal was given back says that a build was stopped (a line
    that names the build itself, never one about another kind of work)."""
    gate = program_gate.ProgramGate(tmp_path)
    env = _holding_env(tmp_path, gate, HOLDING_COMPILER, "gcc",
                       BUILD_PID_FILE, "BUILD_PID")
    pid = 0
    try:
        with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
            w.key(ALT_C, delay=0.4)
            _premise(_wait_for(w, lambda: _read_pid(str(tmp_path / BUILD_PID_FILE)),
                               BUILD_START_S),
                     "the compiler stand-in did not start:\n%s" % _blob(w))
            pid = _read_pid(str(tmp_path / BUILD_PID_FILE))
            code, said = _signal_and_said(w, sig)
            gone = _wait_gone(pid)
            assert code is not None and gone \
                    and _line_naming(said, "build", REPORT_STOPPED), (
                "the report should say the build was stopped: exit code=%r, "
                "the compiler (pid %d) gone=%s, the lines after the signal %r"
                % (code, pid, gone, said))
    finally:
        gate.close()
        _end_if_left(pid)


# @scenario SC-editor-end-71
@pytest.mark.parametrize("sig", BOTH_SIGNALS)
@incoherence("the end a signal makes does not name the command it stopped",
            strict=True)
def test_a_signal_names_the_command_of_the_assistant_it_stopped(tmp_path, sig):
    """A signal while a command of the assistant runs: the command is gone and
    one line printed after the terminal was given back says a command was
    stopped (a line that names the command, not one about the turn alone)."""
    gate = program_gate.ProgramGate(tmp_path)
    env = _command_env(tmp_path, gate)
    pid = 0
    try:
        with WpeSession(str(tmp_path), SEED_C, wait=1.5, env_extra=env) as w:
            _start_agent(w, TASK, delay=0.6)
            _premise(_wait_for(w, lambda: _read_pid(str(tmp_path / COMMAND_PID_FILE)),
                               TURN_START_S),
                     "the command never started:\n%s\n%s"
                     % (_blob(w), _text_of(tmp_path / AI_TRACE)))
            pid = _read_pid(str(tmp_path / COMMAND_PID_FILE))
            code, said = _signal_and_said(w, sig)
            gone = _wait_gone(pid)
            assert code is not None and gone \
                    and _line_naming(said, "command", REPORT_STOPPED), (
                "the report should say the command was stopped: exit code=%r, "
                "the command (pid %d) gone=%s, the lines after the signal %r"
                % (code, pid, gone, said))
    finally:
        gate.close()
        _end_if_left(pid)


# ---- 9. the breakpoints of a project across a restart ---------------------

PROJECT_FILE = "p.prj"
PROJECT_TEXT = ("#\n# xwpe - project-file: p.prj\n#\nCMP=\tgcc\nCMPFLAGS=\t-g\n"
                "LDFLAGS=\t\nEXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tp.c \n\n")
PROGRAM_C = ("#include <stdio.h>\n"
             "int main(void)\n"
             "{\n"
             "  int x = 3;\n"
             "  printf(\"%d\\n\", x);\n"
             "  return 0;\n"
             "}\n")
BREAK_LINE = 4                    # the source line the margin marks
DOWN = "\033OB"
SELECT_PROJECT = "Select Project"


def _editor_with_the_project(tmp_path):
    """An editor on p.c with the project open and p.c on top again, its
    cursor on BREAK_LINE."""
    w = WpeSession(str(tmp_path), PROGRAM_C, filename="p.c", wait=1.5)
    w.key(ALT.PROJECT, "p", delay=0.4)
    assert wait_screen(w, SELECT_PROJECT, ASK_S), \
        "Project > Open Project did not ask:\n%s" % _blob(w)
    w.key(ENTER, ENTER, delay=0.6)
    _open_file(w, "p.c")
    for _ in range(BREAK_LINE - 1):
        w.key(DOWN, delay=0.1)
    return w


# @scenario SC-editor-end-72
def test_the_breakpoints_of_a_project_are_kept_across_a_restart(tmp_path):
    """A breakpoint set with a project open is written into the project when
    the editor quits, and the next start shows it in the margin again: the
    debug kind may promise the user its breakpoints."""
    (tmp_path / PROJECT_FILE).write_text(PROJECT_TEXT)
    w = _editor_with_the_project(tmp_path)
    try:
        w.key(CTRL_G, "b", delay=0.6)
        marked = w.breakpoint_lines()
        assert BREAK_LINE in marked, \
            "the margin never marked line %d: %r\n%s" \
            % (BREAK_LINE, marked, _blob(w))
        w.menu(ALT.FILE, "q", delay=0.0)
        if wait_for_exit(w, SETTLED_S) is None:
            w.key(ENTER, delay=0.4)       # the project list is written
            assert wait_for_exit(w, EDITOR_END_S) is not None, \
                "the editor is still running after the quit:\n%s" % _blob(w)
    finally:
        w.close()
    held = _text_of(tmp_path / PROJECT_FILE)
    second = _editor_with_the_project(tmp_path)
    try:
        again = second.breakpoint_lines()
    finally:
        second.close()
    assert "BREAKPOINTS=" in held and BREAK_LINE in again, (
        "the breakpoint should survive the restart: the project file's last "
        "lines are %r and the next start marks %r (it should mark line %d)"
        % (held.splitlines()[-3:], again, BREAK_LINE))
