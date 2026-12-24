"""The question before a start is asked at the user's key, never inside a callback.

Run and the debugger build first and start afterwards.  The build ends in a
callback of the loop, and the box that asks before a folder's own command is
started used to open there: after the wait, over the dialog the user had opened
meanwhile, while he was typing.  Now what is known at the key is asked at the
key, before the build begins, and No builds nothing.  What is only known after
the build is asked at the key loop's turn, between two keys and under no
dialog.  A question asked where no turn can come is answered no: nothing starts,
and a notice says so.

The compiler here is a stub named gcc on PATH: it notes that it was started,
waits until the row lets it go on, and becomes the real one.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_start_question.py
"""
import os
import shutil

import pytest

import program_gate
from host_tools import needs
from test_debugger_ends import RUSTC_PID_FILE, _read_pid, _slow_rustc_env, adapter_answered
from test_startplan import Folder, _screen, _wait
from test_startplan_run import (ALT_L, ARGS_PROGRAM, CTRL_F9, ESC, INSTALL_PROJECT, RUN_IT, RUN_WAIT, RUST_SEED,
                                SETTLE, _args_out, _executable, _open_project)
from test_child_ends import _open_file
from wpe_driver import ALT, release_fifo_hold, wait_screen, wait_trace

pytestmark = needs("gcc")

BOX_WAIT = 12
NO_BOX_S = 1.5             # a box that was going to open has opened by then
CTRL_G = "\x07"            # the debugger's prefix; r is Run
F4 = "\033OS"              # Search > Find: a dialog
ASKED = "Command from ./xwperc"
ASKED_GDBINIT = "Command from ./.gdbinit"
ALT_1 = "\0331"            # the file's window
CTRL_W = "\x17"            # close the window on top
UNDER_CALLBACK = "modal under a callback"
UNDER_REPLAY = "modal under a paint replay"
WAITS = "The start waits for your answer"
GONE = "t.c is not open any more: nothing was started"
PROJECT_GONE = "The project is not open any more"
FOLDER_ARGS = "from-the-folder"
FROM_THE_FOLDER = "[Programming]\nArguments : %s\n" % FOLDER_ARGS
GDB_AUTOLOAD = "set auto-load safe-path /\n"
SEAM_SAID = "test callback says kind=12"
NOT_STARTED = "Not started"


class Gate:
    """A gcc on PATH that waits for the row before it compiles."""

    def __init__(self, folder, then=""):
        self.started = folder.tmp / "gcc.started"
        self.go = folder.tmp / "gcc.go"
        bindir = folder.tmp / "gate-bin"
        bindir.mkdir()
        os.mkfifo(self.go)
        # The first call holds on the row's fifo until open() writes to it, and says it was let go; the
        # calls after it (the link) go on at once.  The stand-in polls nothing.
        passed = folder.tmp / "gcc.passed"
        _executable(bindir / "gcc",
                    "#!/bin/sh\necho x >> '%s'\n"
                    "if [ ! -e '%s' ]; then read go < '%s'; echo x > '%s'; fi\n%s\nexec %s \"$@\"\n"
                    % (self.started, passed, self.go, passed, then, shutil.which("gcc")))
        self.env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}

    def is_reached(self):
        return self.started.exists()

    def open(self):
        release_fifo_hold(str(self.go))


def _run_folder(tmp_path):
    folder = Folder(tmp_path)
    folder.xwperc(FROM_THE_FOLDER)
    return folder, Gate(folder)


# @scenario SC-compile-31
def test_install_asks_before_the_build(tmp_path):
    """Alt-L in a project whose install lines nobody agreed to: the box is up
    before the compiler starts; after Run it the build runs, then the lines, and
    nothing more is asked."""
    folder = Folder(tmp_path)
    (folder.ws / "demo.prj").write_text(INSTALL_PROJECT)
    gate = Gate(folder)
    last = folder.ws / "installed.two"
    with folder.session(filename="main.c", env=gate.env) as s:
        _open_project(s)
        s.key(ALT_L, delay=0.8)
        asked = wait_screen(s, "Command from demo.prj", tmo=BOX_WAIT)
        early = gate.is_reached()
        s.key(RUN_IT, delay=0.5)
        built = _wait(s, gate.is_reached, RUN_WAIT)
        gate.open()
        ran = _wait(s, last.exists, RUN_WAIT)
        s._drain(SETTLE)
        screen = _screen(s)
    assert asked, "no question at the key:\n" + screen
    assert not early, "the compiler was started before the question"
    assert built and ran, "the install lines did not run:\n" + screen
    assert folder.traced().count("startcmd answer ") == 1, "the user was asked twice"


# @scenario SC-compile-31
def test_run_asks_before_the_build_and_no_builds_nothing(tmp_path):
    """Ctrl-F9 in a folder that sets the Arguments: the box is up before the
    compiler starts, and after Esc it never starts."""
    folder, gate = _run_folder(tmp_path)
    with folder.session(seed=ARGS_PROGRAM, env=gate.env) as s:
        s.key(CTRL_F9, delay=0.8)
        asked = wait_screen(s, ASKED, tmo=BOX_WAIT)
        early = gate.is_reached()
        s.key(ESC, delay=0.8)
        s._drain(SETTLE)
        screen = _screen(s)
    assert asked, "no question at the key:\n" + screen
    assert not early, "the compiler was started before the question"
    assert not gate.is_reached(), "the build ran after No"
    assert _args_out(folder) is None, "the program ran after No"


# @scenario SC-compile-31
def test_run_answered_at_the_key_asks_nothing_when_the_build_ends(tmp_path):
    """Run it at the key, then the user types while the build runs and ends:
    the program runs with the folder's Arguments and no second box opens."""
    folder, gate = _run_folder(tmp_path)
    with folder.session(seed=ARGS_PROGRAM, env=gate.env) as s:
        s.key(CTRL_F9, delay=0.8)
        assert wait_screen(s, ASKED, tmo=BOX_WAIT), _screen(s)
        s.key(RUN_IT, delay=0.5)
        assert _wait(s, gate.is_reached, RUN_WAIT), "the build did not start:\n" + _screen(s)
        s.key("y", "r", delay=0.2)
        gate.open()
        s.key("y", "r", delay=0.2)
        ran = _wait(s, lambda: _args_out(folder) is not None, RUN_WAIT)
        s._drain(SETTLE)
        screen = _screen(s)
    assert ran, "the program did not run:\n" + screen
    assert _args_out(folder) == "[%s]" % FOLDER_ARGS
    assert folder.traced().count("startcmd answer ") == 1, "the user was asked twice"
    assert UNDER_CALLBACK not in folder.traced()


def _debug_folder(tmp_path, then):
    folder = Folder(tmp_path)
    (folder.home / ".gdbinit").write_text(GDB_AUTOLOAD)
    return folder, Gate(folder, then)


# @scenario SC-compile-32
@needs("gdb")
def test_the_debugger_asks_before_the_build(tmp_path):
    """Ctrl-G R in a folder with a .gdbinit: the box is up before the compiler
    starts, and Esc builds nothing."""
    folder, gate = _debug_folder(tmp_path, "")
    (folder.ws / ".gdbinit").write_text("echo hello\\n\n")
    with folder.session(env=gate.env) as s:
        s.key(CTRL_G, "r", delay=0.8)
        asked = wait_screen(s, ASKED_GDBINIT, tmo=BOX_WAIT)
        early = gate.is_reached()
        s.key(ESC, delay=0.8)
        s._drain(SETTLE)
        screen = _screen(s)
    assert asked, "no question at the key:\n" + screen
    assert not early, "the compiler was started before the question"
    assert not gate.is_reached(), "the build ran after No"


# @scenario SC-compile-33
@needs("gdb")
@pytest.mark.parametrize("dialog", [False, True], ids=["typing", "in-a-dialog"])
def test_a_question_only_the_build_brings_waits_for_the_turn(tmp_path, dialog):
    """The .gdbinit appears during the build, so nothing could be asked at the
    key.  The user types y and r while the build ends, or has the Find dialog
    open: the question opens neither in the build's callback nor over the dialog,
    no letter answers it, the bottom row says that the start waits, and No starts
    no debugger."""
    folder, gate = _debug_folder(tmp_path, "echo 'shell touch gdb.ran' > .gdbinit")
    with folder.session(env=gate.env) as s:
        s.key(CTRL_G, "r", delay=0.8)
        assert _wait(s, gate.is_reached, RUN_WAIT), "the build did not start:\n" + _screen(s)
        over_dialog = ""
        if dialog:
            s.key(F4, delay=0.6)
            assert wait_screen(s, "Text to Find", tmo=BOX_WAIT), _screen(s)
        gate.open()
        for letter in "yryryr":
            s.key(letter, delay=0.25)
        if dialog:
            s._drain(NO_BOX_S)
            over_dialog = _screen(s)
            s.key(ESC, delay=0.5)
        asked = wait_screen(s, ASKED_GDBINIT, tmo=RUN_WAIT)
        box = _screen(s)
        answered = "startcmd answer" in folder.traced()
        s.key(ESC, delay=0.8)
        s._drain(SETTLE)
        screen = _screen(s)
    trace = folder.traced()
    assert "Command from" not in over_dialog, "the question opened over the dialog:\n" + over_dialog
    assert asked, "the question never came:\n" + screen
    assert not answered, "a letter answered the question"
    assert WAITS in box, "the bottom row does not say what waits:\n" + box
    assert not (folder.ws / "gdb.ran").exists(), "the debugger ran the folder's start-up file"
    assert UNDER_CALLBACK not in trace and UNDER_REPLAY not in trace, trace[-1500:]


# @scenario SC-compile-31
@pytest.mark.parametrize("command", ["run", pytest.param("debugger", marks=needs("gdb"))])
def test_an_answer_the_store_cannot_keep_holds_for_its_build(tmp_path, command):
    """The store of answers cannot be written (a folder stands in its place): Run
    it at the key holds for that build, whose end asks nothing; the next one asks
    again, as the row says."""
    folder, gate = _run_folder(tmp_path)
    folder.store.mkdir(parents=True)
    keys = (CTRL_F9,)
    title = ASKED
    if command == "debugger":
        (folder.ws / "xwperc").unlink()
        (folder.home / ".gdbinit").write_text(GDB_AUTOLOAD)
        (folder.ws / ".gdbinit").write_text("shell touch gdb.ran\n")
        keys, title = (CTRL_G, "r"), ASKED_GDBINIT

    def goes_on():
        return _args_out(folder) is not None or (folder.ws / "gdb.ran").exists()

    with folder.session(seed=ARGS_PROGRAM, env=gate.env) as s:
        s.key(*keys, delay=0.8)
        assert wait_screen(s, title, tmo=BOX_WAIT), _screen(s)
        s.key(RUN_IT, delay=0.5)
        gate.open()
        went = _wait(s, goes_on, RUN_WAIT)
        s._drain(SETTLE)
        screen = _screen(s)
    assert went, "nothing started after Run it:\n" + screen
    assert folder.traced().count("startcmd answer ") == 1, "the user was asked twice"


# @scenario SC-compile-35
def test_a_project_closed_during_its_build_is_not_installed_and_the_row_says_so(tmp_path):
    """Project > Close Project while Alt-L builds: its install lines do not run
    when the build ends, and he is told why."""
    folder = Folder(tmp_path)
    (folder.ws / "demo.prj").write_text(INSTALL_PROJECT)
    gate = Gate(folder)
    with folder.session(filename="main.c", env=gate.env) as s:
        _open_project(s)
        s.key(ALT_L, delay=0.8)
        assert wait_screen(s, "Command from demo.prj", tmo=BOX_WAIT), _screen(s)
        s.key(RUN_IT, delay=0.5)
        assert _wait(s, gate.is_reached, RUN_WAIT), "the build did not start:\n" + _screen(s)
        s.key(ALT.PROJECT, "c", delay=1.0)
        gate.open()
        told = wait_screen(s, PROJECT_GONE, tmo=RUN_WAIT)
        s._drain(SETTLE)
        screen = _screen(s)
        assert s.alive(), screen
    assert not (folder.ws / "installed.one").exists(), "a closed project was installed:\n" + screen
    assert told, "nothing said why it was not installed:\n" + screen


# @scenario SC-compile-37
def test_another_file_opened_during_the_build_is_not_taken_for_it(tmp_path):
    """The user opens other.c while Ctrl-F9 builds t.c: t.c is linked and run,
    never other.c in its place."""
    folder = Folder(tmp_path)
    folder.own_config("[Programming]\nArguments : mine\n")
    (folder.ws / "other.c").write_text("int main(void){return 3;}\n")
    gate = Gate(folder)
    with folder.session(seed=ARGS_PROGRAM, env=gate.env) as s:
        s.key(CTRL_F9, delay=0.8)
        assert _wait(s, gate.is_reached, RUN_WAIT), "the build did not start:\n" + _screen(s)
        _open_file(s, "other.c")
        gate.open()
        ran = _wait(s, lambda: _args_out(folder) is not None, RUN_WAIT)
        s._drain(SETTLE)
        screen = _screen(s)
    assert ran, "t.c did not run:\n" + screen
    assert _args_out(folder) == "[mine]", _args_out(folder)
    assert not (folder.ws / "other.e").exists(), "other.c was linked in its place"


# @scenario SC-compile-36
@pytest.mark.parametrize("answer", ["no", "run-it"])
def test_an_adapter_is_asked_about_at_the_turn_after_its_compile(tmp_path, answer):
    """A Rust file is compiled first and then debugged by gdb as an adapter, and
    its folder holds a .gdbinit.  The user types y and r while the compile ends,
    or has the Find dialog open: the question opens at the key loop's turn, no
    letter answers it, and the adapter starts after Run it only.  The compiler
    and the adapter are stand-ins, so nothing needs to be installed."""
    folder = Folder(tmp_path)
    gate = program_gate.ProgramGate(tmp_path)
    env = _slow_rustc_env(tmp_path, gate)
    (folder.home / ".gdbinit").write_text(GDB_AUTOLOAD)
    (folder.ws / ".gdbinit").write_text("echo hello\n")
    over_dialog = ""
    with folder.session(filename="main.rs", seed=RUST_SEED, env=env) as s:
        s.key(CTRL_G, "r", delay=0.5)
        assert _wait(s, lambda: _read_pid(tmp_path / RUSTC_PID_FILE), RUN_WAIT), \
            "the compiler did not start:\n" + _screen(s)
        early = "startcmd ask" in folder.traced()
        if answer == "run-it":
            s.key(F4, delay=0.6)
            assert wait_screen(s, "Text to Find", tmo=BOX_WAIT), _screen(s)
        gate.open(1)
        for letter in "yryryr":
            s.key(letter, delay=0.25)
        if answer == "run-it":
            s._drain(NO_BOX_S)
            over_dialog = _screen(s)
            s.key(ESC, delay=0.5)
        asked = wait_screen(s, ASKED_GDBINIT, tmo=RUN_WAIT)
        box = _screen(s)
        started_unasked = "startcmd answer" in folder.traced() or adapter_answered(tmp_path, "initialize")
        s.key({"no": ESC, "run-it": RUN_IT}[answer], delay=0.8)
        started = _wait(s, lambda: adapter_answered(tmp_path, "launch"),
                        {"no": NO_BOX_S, "run-it": RUN_WAIT}[answer])
        screen = _screen(s)
    trace = folder.traced()
    assert not early, "asked before the compile: the row no longer meets the turn"
    assert "Command from" not in over_dialog, "the question opened over the dialog:\n" + over_dialog
    assert asked, "the question never came:\n" + screen
    assert UNDER_CALLBACK not in trace and UNDER_REPLAY not in trace, trace[-1500:]
    assert not started_unasked, "a letter answered the question"
    assert bool(started) == (answer == "run-it"), "the adapter started=%s after %s:\n%s" % (started, answer, screen)
    assert WAITS in box, "the bottom row does not say what waits:\n" + box


# @scenario SC-compile-35
def test_a_file_closed_during_its_build_is_not_run_and_the_row_says_so(tmp_path):
    """The user closes the file while Ctrl-F9 builds it: nothing of it is run
    when the build ends, and he is told why."""
    folder = Folder(tmp_path)
    folder.own_config("[Programming]\nArguments : mine\n")
    gate = Gate(folder)
    with folder.session(seed=ARGS_PROGRAM, env=gate.env) as s:
        s.key(CTRL_F9, delay=0.8)
        assert _wait(s, gate.is_reached, RUN_WAIT), "the build did not start:\n" + _screen(s)
        s.key(ALT_1, delay=0.5)
        s.key(CTRL_W, delay=0.8)
        gate.open()
        told = wait_screen(s, GONE, tmo=RUN_WAIT)
        s._drain(SETTLE)
        screen = _screen(s)
        assert s.alive(), screen
    assert _args_out(folder) is None, "the program of a closed file ran:\n" + screen
    assert told, "nothing said why it was not run:\n" + screen


# @scenario SC-compile-34
def test_a_question_asked_inside_a_callback_starts_nothing_and_says_so(tmp_path):
    """A start asked for by a timer, where no turn can be waited for: no box
    opens in the callback, the answer is no, and a notice says that nothing was
    started and how to start it."""
    folder = Folder(tmp_path)
    with folder.session(env={"XWPE_TEST_FAULT": "callback-says:12@1"}) as s:
        assert wait_trace(s, str(folder.trace), SEAM_SAID, tmo=BOX_WAIT), folder.traced()[-800:]
        told = wait_screen(s, NOT_STARTED, tmo=BOX_WAIT)
        screen = _screen(s)
        s.key(ESC, delay=0.5)
    trace = folder.traced()
    assert SEAM_SAID + " answer=cancel" in trace, trace[-800:]
    assert "Command from" not in screen, screen
    assert told, "nothing said that it was not started:\n" + screen
    assert UNDER_CALLBACK not in trace, trace[-800:]
