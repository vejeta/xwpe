"""The assistant's own git waits under X11/Xft: the box's quiet second, Esc, kept keys, the commit's end.

The terminal rows are in tests/test_ai_capture_wait.py; these are their twins for the graphical editor, and
the same module runs under the native Wayland backend through tests/wayland/test_ai_capture_wait.py.  The
stand-in git (a git that waits while the row holds it) is the terminal file's own class, loaded from there.

A graphical row cannot read the screen, so what the terminal rows read from the box's words is read here from
the editor's traces: "changeset round wait open" is written when the box is on the screen (and not before its
quiet second), "changeset round wait ignored=N" when it closes, and the owner's "keys hold" / "keys release"
lines say what was kept.  The editor's own trace files, the stand-in and the state folder sit beside the row's
folder, which is the editor's workspace: a file the editor wrote inside it would be seen by the review as a
change of the run.

Declared terminal-only, with the reason: the box's words ("reading the changes", "Esc is held") and its
re-layout on a resize are read from the screen; a graphical row would need a pixel search for them.  The
wait's opening and closing are proved here by the trace lines the same code writes when it draws and removes
the box.  Self-skips if the graphical harness or --enable-ai is missing.
"""
import errno
import importlib.util
import os
import pathlib
import subprocess

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner
import host_git
from git_standin import GitStandin
from test_ai_contain_git_escapes import SEED

_TESTS_DIR = pathlib.Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location("terminal_capture_wait", str(_TESTS_DIR / "test_ai_capture_wait.py"))
terminal = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(terminal)

IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
WAIT_S = 60
GONE_S = 6
STATE_TAIL = 1500              # the bytes of each trace a timed-out wait prints
STOP_QUIET_S = 1.5              # how long a key that must change nothing is given to do it
LATE_MS = 4000                  # the run's last turn comes this late, so git can be held before the review
RUN_EDIT = terminal.RUN_EDIT
APPROVED = terminal.APPROVED
ROUND_OPEN = gui_owner.box_open_line(gui_owner.ROUND_BOX)
ROUND_CLOSED = gui_owner.box_closed_line(gui_owner.ROUND_BOX)
ROUND_HOLD = gui_owner.box_hold_line(gui_owner.ROUND_BOX)
FINISH_OPEN = gui_owner.box_open_line(gui_owner.FINISH_BOX)
FINISH_CLOSED = gui_owner.box_closed_line(gui_owner.FINISH_BOX)
REVIEW_ASKED = "ask review dropped="         # the ui trace: the review's question settled
DIALOG_PLACED = "layout placed a dialog"     # the ui trace: a dialog is on the screen (the commit message's)


class Rig:
    """What a row needs from its own folder before the editor starts: the stand-in git, the traces and the
    state folder beside the workspace.  The fixture calls it with the row's folder (XWPE_TEST_ENV_FOR)."""

    def __init__(self, late, quiet_hold=False, reply=None, hold="round-wait", extra=None):
        self.extra = extra or {}      # more of the editor's environment (the tool limit of a row that stops a look by hand)
        self.late = late
        self.quiet_hold = quiet_hold
        self.reply = reply            # the model's whole reply, "@@TURN@@" between turns; the run's command and its end by default
        self.hold = hold              # the name of the box whose quiet second the test holds
        self.quiet_fifo = None
        self.standin = None
        self.ai_path = None
        self.ui_path = None

    def __call__(self, tmp_path):
        self.standin = GitStandin(tmp_path)
        beside = tmp_path.parent / tmp_path.name
        self.ai_path = self.standin.trace_path
        self.ui_path = beside.with_name(tmp_path.name + ".ui.trace")
        reply = self.reply or "@@TURN@@".join(["TOOL run_command %s" % RUN_EDIT, "DONE ran it"])
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
               "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(self.ai_path), "XWPE_UI_TRACE": str(self.ui_path),
               "XDG_STATE_HOME": str(beside.with_name(tmp_path.name + ".state"))}
        if self.late:
            env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_MS))
        env.update(IDENT)
        env.update(self.standin.env())
        env.update(self.extra)
        if self.quiet_hold:
            self.quiet_fifo = terminal.quiet_hold_fifo(beside.with_name(tmp_path.name + ".qh"))
            env["XWPE_UI_HOLD"] = terminal.quiet_hold_spec(self.quiet_fifo, self.hold)
        return env

    def ai(self):
        return self.ai_path.read_text() if self.ai_path.exists() else ""

    def state(self):
        """What the editor did, for a wait that ran out: the tail of its assistant trace and of its ui trace, so
        a timeout on a runner says whether the box was refused, lost or never asked for."""
        ui = self.ui_path.read_text() if self.ui_path and self.ui_path.exists() else ""
        return "assistant trace tail:\n%s\nui trace tail:\n%s" % (self.ai()[-STATE_TAIL:], ui[-STATE_TAIL:])

    def ui_lines(self, needle):
        text = self.ui_path.read_text() if self.ui_path.exists() else ""
        return [line for line in text.splitlines() if needle in line]

    def dialog_after_review_question(self):
        """True once the editor placed a dialog after the review's question settled: the commit message's."""
        lines = self.ui_path.read_text().splitlines() if self.ui_path.exists() else []
        asked = [i for i, line in enumerate(lines) if line.startswith(REVIEW_ASKED)]
        if not asked:
            return False
        return any(line.startswith(DIALOG_PLACED) for line in lines[asked[0]:])


def _rig_of(request):
    return request.node.callspec.params["xwpe"]["XWPE_TEST_ENV_FOR"]


def _param(late):
    """A late model keeps the chat's waiting line turning (a spinner and the seconds) for LATE_MS, so such a
    row declares that its frame streams: the native Wayland settle after its first keys must not raise."""
    return {"XWPE_TEST_ENV_FOR": Rig(late), "XWPE_TEST_SOURCE": SEED, "XWPE_TEST_STREAMING": late}


def _host(folder, *args):
    """Run the user's git on the host in @folder as the row's author, with its own home."""
    return host_git.run(["-C", str(folder), *args], home=folder.parent / "hosthome",
                        extra=IDENT, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout


def _seed_repo(xwpe):
    """The row's folder as a repository with t.c committed; the files the harness keeps there are not added."""
    folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
    (folder.parent / "hosthome").mkdir(exist_ok=True)
    _host(folder, "init", "-q")
    _host(folder, "add", "t.c")
    _host(folder, "commit", "-q", "-m", "seed")
    return folder


def _launch(xwpe):
    """Ask the assistant for the run."""
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=0.8)


def _round_held(xwpe, rig):
    """The first git of the review he goes to with Alt-A O is held, by its family; returns the pid the editor
    named for that start.  The look at the end of the run is over by then: it says so on the status row, with no
    box, for a user who is in his file."""
    _seed_repo(xwpe)
    _launch(xwpe)
    wait_for(lambda: gui_owner.QUESTION_WAITS in rig.ai(), "the review to wait for its key", WAIT_S, state_fn=rig.state)
    before = len(gui_owner.family_starts(rig.ai_path, gui_owner.ROUND_BOX))
    rig.standin.hold_family(gui_owner.ROUND_BOX)
    xwpe.key("alt+a")
    xwpe.key("o", delay=0.0)
    return gui_owner.family_started(rig.ai_path, gui_owner.ROUND_BOX, WAIT_S, nth=before + 1)


def _release_and_settle(xwpe, rig):
    """Let git go and wait for the review's question to be asking for keys."""
    rig.standin.release()
    wait_for(lambda: gui_owner.REVIEW_SETTLED in rig.ai(), "the review, with its question asked", WAIT_S, state_fn=rig.state)


def _close_review(xwpe, rig):
    xwpe.key("a", delay=0.8)


# @scenario SC-ai-capture-wait-3-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_param(late=True)], indirect=True)
def test_the_box_waits_for_its_quiet_second_and_nothing_is_held_before_it_under_x11(xwpe, request):
    """The round's first git is held: the box opens only after the quiet second.  The editor's "wait open" line
    says how long after the level began the box opened (`after=` in ms), so the row holds under any load: load
    only makes it larger, and a quiet time of 0 makes it about 0.  Once it is open the owner holds the keys."""
    rig = _rig_of(request)
    _round_held(xwpe, rig)
    wait_for(lambda: terminal._open_after_ms(rig.ai()) is not None, "the box to open", WAIT_S, state_fn=rig.state)
    after = terminal._open_after_ms(rig.ai())
    assert after >= terminal.QUIET_MS, "the box opened %d ms after the level began, before the quiet second:\n%s" % (after, rig.ai()[-600:])
    wait_for(lambda: rig.ui_lines(ROUND_HOLD), "the box's hold", WAIT_S, state_fn=rig.state)
    _release_and_settle(xwpe, rig)
    _close_review(xwpe, rig)


# @scenario SC-ai-capture-wait-7-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_param(late=True)], indirect=True)
def test_esc_in_a_review_rounds_wait_stops_the_round_under_x11(xwpe, request):
    """The review's first git is held: once the box is open one Esc stops the round (the held git ends,
    the box closes) and not one more git is started."""
    rig = _rig_of(request)
    held_pid = _round_held(xwpe, rig)
    wait_for(lambda: ROUND_OPEN in rig.ai(), "the round's box", WAIT_S, state_fn=rig.state)
    xwpe.key("Escape", delay=0.8)
    wait_for(lambda: gui_owner.process_gone(held_pid), "the held git to be stopped", GONE_S, state_fn=rig.state)
    wait_for(lambda: ROUND_CLOSED in rig.ai(), "the box to close", GONE_S, state_fn=rig.state)
    assert gui_owner.starts_after(rig.ai_path, held_pid) == [], \
        "git was started after Esc:\n" + rig.ai()[-600:]
    rig.standin.release()


# @scenario SC-ai-capture-wait-3w-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(late=True, quiet_hold=True), "XWPE_TEST_SOURCE": SEED,
                                   "XWPE_TEST_STREAMING": True}], indirect=True)
def test_keys_typed_before_a_rounds_box_are_kept_and_one_typed_while_it_is_up_is_not_under_x11(xwpe, request):
    """abc typed while the round waits in its quiet second are held when the box opens and given back after
    it: the review's question drops them as type-ahead and counts exactly three (x, typed while the box was
    up, never arrives).  The round is not stopped.  The test holds the quiet second (the editor's loop
    watches a fifo), so abc is typed in it by the order of events, under any load."""
    rig = _rig_of(request)
    _round_held(xwpe, rig)
    wait_for(lambda: terminal.QUIET_HELD in rig.ai(), "the quiet second to be held", WAIT_S, state_fn=rig.state)
    xwpe.type("abc", delay=0.0)
    assert ROUND_OPEN not in rig.ai(), "the box opened while its quiet second was held"
    terminal.quiet_release(rig.quiet_fifo)
    wait_for(lambda: ROUND_OPEN in rig.ai(), "the round's box", WAIT_S, state_fn=rig.state)
    xwpe.key("x", delay=0.6)
    _release_and_settle(xwpe, rig)
    _close_review(xwpe, rig)
    holds = rig.ui_lines(ROUND_HOLD)
    assert holds and "kept=3 refused=0 stop=0" in holds[0], rig.ui_lines("keys")
    assert any("dropped=0 back=4" in line for line in rig.ui_lines("keys release round-wait")), rig.ui_lines("keys")
    assert "changeset round wait ignored=0" in rig.ai(), "a key typed under the box was dropped"
    assert any(line.startswith("ask review dropped=4") for line in rig.ui_lines("ask review")), rig.ui_lines("ask")


# @scenario SC-ai-capture-wait-9-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_param(late=False)], indirect=True)
def test_esc_does_not_cut_the_end_of_a_commit_under_x11(xwpe, request):
    """The commit line is held at its first git (`rev-parse --absolute-git-dir`, before the ten that follow it): the commit's
    box is open, Esc changes nothing (the box is still open and the commit not ended), and once git is let go
    the commit is whole.  The hold is armed once the message's dialog is up, so no git before the commit line
    is held; the first git of the line is the one the box waits on."""
    rig = _rig_of(request)
    folder = _seed_repo(xwpe)
    before = _host(folder, "rev-parse", "HEAD").strip()
    _launch(xwpe)
    gui_owner.go_to_the_review(xwpe, rig.ai, WAIT_S, rig.state)
    xwpe.key_now("c")
    wait_for(rig.dialog_after_review_question, "the commit message's dialog", WAIT_S, state_fn=rig.state)
    rig.standin.hold_family(gui_owner.FINISH_BOX, "commit-tree")   # the commit line itself, by its family and subcommand
    xwpe.type("msg", delay=0.0)
    xwpe.key("Return", delay=0.5)
    wait_for(lambda: FINISH_OPEN in rig.ai(), "the commit's box", WAIT_S, state_fn=rig.state)
    xwpe.key("Escape", delay=STOP_QUIET_S)
    assert FINISH_CLOSED not in rig.ai(), "Esc cut the commit's end:\n" + rig.ai()[-600:]
    assert "changeset commit end" not in rig.ai(), rig.ai()[-600:]
    rig.standin.release()
    wait_for(lambda: "changeset commit end" in rig.ai(), "the end of the commit", WAIT_S, state_fn=rig.state)
    xwpe.key("a", delay=0.8)
    assert _host(folder, "rev-parse", "HEAD").strip() != before, "the commit was not made:\n" + rig.ai()[-600:]


def _ck_param(**kwargs):
    """The row's parameter for a launch whose run has nothing to run: the checkpoint is its first step."""
    return {"XWPE_TEST_ENV_FOR": Rig(reply=terminal.CHANGES_NOTHING, **kwargs), "XWPE_TEST_SOURCE": SEED,
            "XWPE_TEST_STREAMING": bool(kwargs.get("late"))}


def _ck_held(xwpe, rig):
    """The launch's checkpoint git is held, armed before the editor starts by its family; returns the pid
    the editor named for that start."""
    _seed_repo(xwpe)
    rig.standin.hold_family(gui_owner.CHECKPOINT_BOX)
    _launch(xwpe)
    return gui_owner.family_started(rig.ai_path, gui_owner.CHECKPOINT_BOX, WAIT_S)


# @scenario SC-ai-capture-wait-2-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_ck_param(late=False)], indirect=True)
def test_a_checkpoint_held_past_the_quiet_second_opens_its_box_under_x11(xwpe, request):
    """The launch's first git is held: the checkpoint's box opens only after the quiet second (the seconds it
    shows are read from the screen in the terminal row; here the editor's own line says how long it waited)."""
    rig = _rig_of(request)
    _ck_held(xwpe, rig)
    wait_for(lambda: terminal.CK_OPEN in rig.ai(), "the checkpoint's box", WAIT_S, state_fn=rig.state)
    after = terminal._open_after_ms(rig.ai(), terminal.CK)
    assert after is not None and after >= terminal.QUIET_MS, "the box opened %r ms after the level began:\n%s" % (after, rig.ai()[-600:])
    wait_for(lambda: rig.ui_lines(gui_owner.box_hold_line(gui_owner.CHECKPOINT_BOX)), "the box's hold", WAIT_S, state_fn=rig.state)
    rig.standin.release()


# @scenario SC-ai-capture-wait-3c-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_ck_param(late=True, quiet_hold=True, hold=terminal.CK_HOLD)], indirect=True)
def test_keys_typed_in_the_checkpoints_quiet_second_are_kept_and_one_typed_while_its_box_is_up_is_not_under_x11(xwpe, request):
    """abc typed while the launch's checkpoint waits in its quiet second (held by the test) are in the text, in
    order, after the box closed; a Z typed while the box was up is not."""
    rig = _rig_of(request)
    _ck_held(xwpe, rig)
    wait_for(lambda: terminal.CK_QUIET_HELD in rig.ai(), "the quiet second to be held", WAIT_S, state_fn=rig.state)
    xwpe.type("abc", delay=0.0)
    assert terminal.CK_OPEN not in rig.ai(), "the box opened while its quiet second was held"
    terminal.quiet_release(rig.quiet_fifo)
    wait_for(lambda: terminal.CK_OPEN in rig.ai(), "the checkpoint's box", WAIT_S, state_fn=rig.state)
    xwpe.key("z", delay=0.6)
    rig.standin.release()
    wait_for(lambda: terminal.CK_CLOSED in rig.ai(), "the box to close", WAIT_S, state_fn=rig.state)
    # The run changed nothing: it is over by itself, whatever was typed, and no question waits for the user.
    wait_for(lambda: terminal.REVIEW_EMPTY in rig.ai(), "the run's end and its empty review", WAIT_S, state_fn=rig.state)
    assert terminal.REVIEW_WAITS not in rig.ai(), "a run that changed nothing made its user open an empty review"
    xwpe.key("alt+1", delay=0.6)                 # the review left the focus in Messages: the keys went to the file's window
    xwpe.save()
    text = xwpe.saved_text()
    holds = rig.ui_lines(gui_owner.box_hold_line(gui_owner.CHECKPOINT_BOX))
    assert holds and "kept=3 refused=0 stop=0" in holds[0], rig.ui_lines("keys")
    assert "abc" in text, "the kept keys are not in the text, in order: %r" % text
    assert "abcz" in text, "the key typed while the box was up is not after the kept ones: %r" % text
    assert terminal.CK + " wait ignored=0" in rig.ai(), "a key typed under the box was dropped"


# @scenario SC-ai-capture-wait-4-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_ck_param(late=False)], indirect=True)
def test_esc_in_the_checkpoints_box_stops_it_and_the_command_is_not_run_under_x11(xwpe, request):
    """Esc with the box up before the run's first command: the held git is gone, no later git starts, the command
    is not run and the editor says so."""
    rig = _rig_of(request)
    held_pid = _ck_held(xwpe, rig)
    wait_for(lambda: terminal.CK_OPEN in rig.ai(), "the checkpoint's box", WAIT_S, state_fn=rig.state)
    xwpe.key("Escape", delay=0.8)
    wait_for(lambda: gui_owner.process_gone(held_pid), "the held git to be stopped", GONE_S, state_fn=rig.state)
    wait_for(lambda: terminal.STEP_STOPPED in rig.ai(), "the step to be stopped", GONE_S, state_fn=rig.state)
    text = rig.ai()
    assert terminal.SENTENCE_ESC_COMMAND in text, text[-600:]
    assert gui_owner.starts_after(rig.ai_path, held_pid) == [], \
        "git was started after Esc:\n" + text[-600:]
    assert terminal.CK_STOPPED_TRACE in text and "checkpoint snapshot" not in text, text[-600:]
    assert gui_owner.family_starts(rig.ai_path, gui_owner.UNSCOPED_FAMILY) == [], "the command was run:\n" + text[-600:]
    rig.standin.release()


# ---- the looks' own voice under the graphical editor ----------------------------------------------------------
# The check of what a watched command left is held (the SHA-256 index is read by git, so the stand-in holds it).
# The box's words are read from the screen in the terminal rows; here the editor's own lines say when it was
# opened (`look after wait open`) and which questions git was asked.
LOOK_REPLY = "@@TURN@@".join(["TOOL run_command %sread _ < cmd.release; echo ok > left.txt" % terminal.GIT_MARK, "DONE ran it"])
INDEX_QUESTION = terminal.INDEX_QUESTION
LOOK_UNLIMITED = gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", terminal.LOOK_UNLIMITED_S)


def _look_param():
    """The row's parameter for a run whose only command is watched, waits on a fifo of the row's and has no
    tool limit that could come before the row's Esc."""
    return {"XWPE_TEST_ENV_FOR": Rig(late=False, reply=LOOK_REPLY, extra=LOOK_UNLIMITED), "XWPE_TEST_SOURCE": SEED}


def _seed_sha_repo(xwpe):
    """The row's folder as a SHA-256 repository with t.c committed, and the fifo the command waits on."""
    folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
    (folder.parent / "hosthome").mkdir(exist_ok=True)
    _host(folder, "init", "-q", "--object-format=sha256")
    _host(folder, "add", "t.c")
    _host(folder, "commit", "-q", "-m", "seed")
    os.mkfifo(folder / "cmd.release")
    return folder


def _command_reader_ready(fifo):
    """Wait until the command waits on @fifo and return the end of it the row holds open (the command's own
    read is the event that says it started, as in the terminal rows)."""
    found = []

    def open_writer():
        try:
            found.append(os.open(str(fifo), os.O_WRONLY | os.O_NONBLOCK))
        except OSError as e:
            if e.errno != errno.ENXIO:
                raise
        return bool(found)

    wait_for(open_writer, "the command to wait on its fifo", WAIT_S)
    return found[0]


def _look_after_held(xwpe, rig):
    """Run the command to the end with the check of what it left held; returns (the check's git pid, the
    number of questions git has been asked about the index)."""
    folder = _seed_sha_repo(xwpe)
    rig.standin.hold_family(gui_owner.LOOK_AFTER_BOX)   # the look after the command, armed before the editor starts
    _launch(xwpe)
    wait_for(lambda: APPROVED in rig.ai(), "the run's command to start", WAIT_S, state_fn=rig.state)
    writer = _command_reader_ready(folder / "cmd.release")
    asked = rig.ai().count(INDEX_QUESTION)
    terminal._release_command(writer)
    wait_for(lambda: rig.ai().count(INDEX_QUESTION) > asked, "the check's git", WAIT_S, state_fn=rig.state)
    wait_for(lambda: terminal.LOOK_AFTER_OPEN in rig.ai(), "the box of the check after the command", WAIT_S, state_fn=rig.state)
    held = gui_owner.family_started(rig.ai_path, gui_owner.LOOK_AFTER_BOX, WAIT_S)
    return held, rig.ai().count(INDEX_QUESTION)


# @scenario SC-ai-capture-wait-12-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_look_param()], indirect=True)
def test_esc_in_the_box_of_the_check_after_a_command_stops_the_check_under_x11(xwpe, request):
    """The check after a command is held: its box opens after the quiet second, Esc stops the held git and the
    check asks git nothing more."""
    rig = _rig_of(request)
    held_pid, asked = _look_after_held(xwpe, rig)
    after = terminal._open_after_ms(rig.ai(), gui_owner.LOOK_AFTER_BOX.trace)
    assert after is not None and after >= terminal.QUIET_MS, "the box opened %r ms after the check began:\n%s" % (after, rig.ai()[-600:])
    xwpe.key("Escape", delay=0.8)
    wait_for(lambda: gui_owner.process_gone(held_pid), "the held git to be stopped", GONE_S, state_fn=rig.state)
    wait_for(lambda: terminal.LOOK_AFTER_CLOSED in rig.ai(), "the box to close", GONE_S, state_fn=rig.state)
    assert rig.ai().count(INDEX_QUESTION) == asked, "the check asked git again after Esc:\n" + rig.ai()[-600:]
    rig.standin.release()


# @scenario SC-ai-capture-wait-19-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_look_param()], indirect=True)
def test_a_menu_open_while_the_check_after_a_command_is_held_has_no_stray_paint_under_x11(xwpe, request):
    """The File menu is open when the command ends and its check is held: the box is drawn and removed by the
    owner of the screen, so no `paint stray under` line is written.  The menu's cells are compared in the
    terminal row; a graphical row has no cells to read."""
    rig = _rig_of(request)
    folder = _seed_sha_repo(xwpe)
    rig.standin.hold_family(gui_owner.LOOK_AFTER_BOX)   # the look after the command, armed before the editor starts
    _launch(xwpe)
    wait_for(lambda: APPROVED in rig.ai(), "the run's command to start", WAIT_S, state_fn=rig.state)
    writer = _command_reader_ready(folder / "cmd.release")
    xwpe.key("alt+f", delay=0.6)
    terminal._release_command(writer)
    wait_for(lambda: terminal.LOOK_AFTER_OPEN in rig.ai(), "the box over the menu", WAIT_S, state_fn=rig.state)
    rig.standin.release()
    wait_for(lambda: terminal.LOOK_AFTER_CLOSED in rig.ai(), "the box to close", WAIT_S, state_fn=rig.state)
    assert not rig.ui_lines("paint stray"), rig.ui_lines("paint stray")
