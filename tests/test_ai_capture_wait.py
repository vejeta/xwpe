"""The assistant's own git commands are waited for on the loop, one family at a time.

A review round, a revert, a commit and the check of what a command left each run several gits.  The
editor waits for them in one place that serves the loop, says after a second what it is waiting for, and
lets Esc stop the whole family; a stretch that must not be cut (the end of a commit) holds Esc off.  What
was typed before the box is kept and given back after it.

A slow git is a stand-in first on PATH, beside the workspace, that waits while the row holds it and
otherwise runs the real git.  What a row holds is a family of commands, the one the editor is waiting for:
the editor says the family of every command it starts in its own trace, so the hold is armed before the
editor starts and the row waits at that line, never for a clock and never for a count of the starts.
"""
import errno
import os
import re
import shutil
import stat

from host_tools import needs
import gui_owner
from git_standin import GitStandin
import host_git
from wpe_driver import (OwnWaySession, WpeSession, ALT, ENDS_WITH_WINDOW, wait_until, wait_box_keys, wait_trace, pane_logical_lines,
                        pane_rows_if_drawn, read_pane, wait_pane_words, rows_without_a_side)
from build_config import requires
from test_ai_changeset import _trace_text, _messages_rows, ORIG
from test_ai_contain_git_escapes import _repo, _host, _git

from test_ai_contain_round11 import IDENT_ENV
from test_ai_contain_round13 import _head

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ESC = "\033"
HOOKS_RUNNING = "changeset hooks run=1"     # the commit's steps began: written by the editor whether or not a box opens
RUN_EDIT ="printf 'int x;\\n' > t.c && echo ok"
RUN_TWO = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"
APPROVED = "agent step covered by the checkpoint"      # the run's command is about to start; the checkpoint's gits are over
GONE_S = 6
END_S = 10
LATE_REPLY_MS = 4000          # the last turn of the run comes this late, so the row can hold git before the review


def _env(tmp_path, standin, command, more=None, late=False):
    """The editor's environment.  With @late the model's replies come LATE_REPLY_MS late, so a row can hold
    git between the run's command and the review.  The trace is the stand-in's own file when it has one: the
    stand-in reads the family of each start the editor writes there, so the row and the stand-in read one
    file."""
    trace = standin.trace_path if hasattr(standin, "trace_path") else tmp_path / "trace.txt"
    reply = "@@TURN@@".join(["TOOL run_command %s" % command, "DONE ran it"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(tmp_path / "state"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
    if late:
        env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_REPLY_MS))
    env.update(IDENT_ENV)
    env.update(standin.env())
    env.update(more or {})
    return env, trace


def _ui(tmp_path, needle):
    p = tmp_path / "ui.trace"
    return [l for l in (p.read_text().splitlines() if p.exists() else []) if needle in l]


def _launch(s):
    """Ask the assistant for the run."""
    s.key(ALT.AI)
    s.key("g")
    s.key("run it")
    s.key("\r", delay=0.8)


def _screen(s):
    return "\n".join(r.rstrip() for r in s.display(drain=0))


def _wait_words(s, text, tmo=15, what=None):
    assert wait_until(s, lambda: text in " ".join(_screen(s).split()), tmo, what=what or text), \
        "no %r on the screen:\n%s" % (text, _screen(s))


QUIET_MS = 1000                              # WPE_AI_WAIT_QUIET_MS: a wait shorter than this says nothing


def _open_after_ms(trace, prefix="changeset round"):
    """The box of the family whose trace lines start with @prefix opened this many ms after its level began
    (the editor's "wait open after=" line), or None."""
    found = re.search(re.escape(prefix) + r" wait open after=(-?\d+)", trace)
    return int(found.group(1)) if found else None


QUIET_HELD = gui_owner.box_quiet_held_line(gui_owner.ROUND_BOX)   # the editor's line: the box's quiet second is held until the fifo is written
ROUND_HOLD = gui_owner.box_hold_line(gui_owner.ROUND_BOX)         # the ui line: the keys typed before the box are kept
ROUND_CLOSED = gui_owner.box_closed_line(gui_owner.ROUND_BOX)     # the editor's line: the box closed
ROUND_RELAID = gui_owner.box_relaid_line(gui_owner.ROUND_BOX)     # the editor's line: the box was laid out again


def quiet_hold_fifo(tmp_path):
    """The fifo that holds the round's box in its quiet second (the editor watches it on its loop)."""
    fifo = tmp_path.parent / (tmp_path.name + ".quiet")
    os.mkfifo(fifo)
    return fifo


def quiet_hold_spec(fifo, hold="round-wait"):
    """The XWPE_UI_HOLD entry that holds the quiet second of the box named @hold (the review's round by default)."""
    return "%s-quiet=%s" % (hold, fifo)


def quiet_release(fifo):
    """Let the box's quiet second end: write to the fifo the editor reads.  The row has seen QUIET_HELD first."""
    fd = os.open(fifo, os.O_RDWR)
    try:
        os.write(fd, b"x")
    finally:
        os.close(fd)


class Held:
    """A session whose review round is held.  The look at the run's end is over and the review waits for its
    key when the stand-in is armed with the round's family; then he goes to it with Alt-A O, so the first git
    of the review he opened is the one held and no moment of the row is picked by a clock.  `round_started`
    waits at the editor's own start line and returns the pid the editor named."""

    def __init__(self, tmp_path, command=RUN_EDIT, repo=_repo, more=None, quiet_hold=False):
        self.tmp_path = tmp_path
        self.ws = tmp_path / "ws"
        repo(self.ws)
        self.standin = GitStandin(tmp_path)
        self.quiet_fifo = None
        if quiet_hold:
            self.quiet_fifo = quiet_hold_fifo(tmp_path)
            more = dict(more or {}, XWPE_UI_HOLD=quiet_hold_spec(self.quiet_fifo))
        self.env, self.trace = _env(tmp_path, self.standin, command, more, late=True)
        self.looks = 0                       # the round's starts of the look at the run's end
        self.s = None

    def __enter__(self):
        self.s = OwnWaySession(str(self.ws), ORIG, env_extra=self.env, cols=160, rows=40).__enter__()
        _launch(self.s)
        assert wait_trace(self.s, self.trace, gui_owner.QUESTION_WAITS, 60), _trace_text(self.trace)[-400:]
        self.looks = len(gui_owner.family_starts(self.trace, gui_owner.ROUND_BOX))
        self.standin.hold_family(gui_owner.ROUND_BOX)
        self.s.key(ALT.AI, delay=0.3)
        self.s.key("o", delay=0.0)
        return self

    def round_started(self):
        """Wait until the review round's first git has started and is the git the stand-in holds, and return
        the pid the editor named for it."""
        held = gui_owner.family_started(self.trace, gui_owner.ROUND_BOX, 60, nth=self.looks + 1)
        gui_owner.wait_for(lambda: self.standin.held_under(held), "the round's git to wait on the hold", 30,
                           state_fn=lambda: _trace_text(self.trace)[-400:])
        self.standin.assert_held_under(held)
        return held

    def __exit__(self, *exc):
        self.standin.release()
        return self.s.__exit__(*exc)


# @scenario SC-ai-capture-wait-3
def test_the_box_waits_for_its_quiet_second_and_nothing_is_held_before_it(tmp_path):
    """The round's first git is held: the box opens only after the quiet second, and not before.  The editor's
    own "wait open" line says how long after the level began the box opened (`after=` in ms), so the row holds
    under any load: load only makes it larger, and a quiet time of 0 makes it about 0.  Once it is open the
    owner holds the keys and the box is on the screen."""
    with Held(tmp_path) as h:
        h.round_started()
        assert wait_until(h.s, lambda: _open_after_ms(_trace_text(h.trace)) is not None, 30, what="the box to open"), \
            _trace_text(h.trace)[-400:]
        after = _open_after_ms(_trace_text(h.trace))
        assert after >= QUIET_MS, "the box opened %d ms after the level began, before the quiet second:\n%s" % (after, _trace_text(h.trace)[-400:])
        assert wait_until(h.s, lambda: _ui(tmp_path, ROUND_HOLD), 15, what="the box's hold"), _ui(tmp_path, "keys")
        _wait_words(h.s, "reading the changes", what="the box")
        disp = h.s.display(drain=0)
        row = next(y for y, line in enumerate(disp) if "reading the changes" in line)
        assert rows_without_a_side(disp, row - 1, disp[row].index("reading"), [row]) == [], \
            "the waiting box's row of words has lost a side of the box:\n" + _screen(h.s)
        h.standin.release()


# @scenario SC-ai-capture-wait-7
def test_esc_in_a_review_rounds_wait_stops_the_round(tmp_path):
    """The review's first git is held: after a second the box says what it waits for, one Esc stops the
    round, and not one more git is started."""
    with Held(tmp_path) as h:
        held_pid = h.round_started()
        _wait_words(h.s, "reading the changes", what="the round's box")
        h.s.key(ESC, delay=0.8)
        assert wait_until(h.s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped"), \
            "Esc did not stop the held git (pid %d)" % held_pid
        assert wait_until(h.s, lambda: ROUND_CLOSED in _trace_text(h.trace), GONE_S,
                          what="the box to close")
        assert gui_owner.starts_after(h.trace, held_pid) == [], \
            "git was started after Esc:\n" + _trace_text(h.trace)[-600:]
        assert "reading the changes" not in " ".join(_screen(h.s).split())
        h.standin.release()


def test_a_round_the_user_stopped_says_it_was_stopped_and_never_blames_git(tmp_path):
    """Esc in the round's wait: what the review could not read is said as "you stopped it", in the
    pane and in the note beside the rows, and neither says that git did not answer.

    Red before: both sentences said "git did not answer" over the user's own stop."""
    with Held(tmp_path) as h:
        h.round_started()
        _wait_words(h.s, "reading the changes", what="the round's box")
        h.s.key(ESC, delay=0.8)
        assert wait_until(h.s, lambda: ROUND_CLOSED in _trace_text(h.trace), GONE_S, what="the box to close")
        assert wait_until(h.s, lambda: "changeset note " in _trace_text(h.trace), GONE_S,
                          what="the round's note of what was not read"), _trace_text(h.trace)[-600:]
        trace = _trace_text(h.trace)
        assert "changeset note stopped " in trace, trace[-800:]
        assert "changeset note tool " not in trace, trace[-800:]
        assert "git did not answer" not in " ".join(_screen(h.s).split()), _screen(h.s)
        h.standin.release()


# @scenario SC-ai-capture-wait-3w
def test_keys_typed_before_a_rounds_box_are_kept_and_one_typed_while_it_is_up_is_not(tmp_path):
    # (The name is the old contract's: the key typed while the box is up is kept too, after the others.)
    """abc typed while the round waits in its quiet second are held when the box opens and given back after
    it, and so is the x typed while the box was up, in order: the review's question that comes next counts the
    four as type-ahead, none of them answers it and none is lost.  The round is not stopped.  The quiet second is held by the test
    (the editor's loop watches a fifo), so the keys are typed in it by the order of events, under any load."""
    with Held(tmp_path, quiet_hold=True) as h:
        h.round_started()
        assert wait_until(h.s, lambda: QUIET_HELD in _trace_text(h.trace), 30, what="the quiet second to be held"), \
            _trace_text(h.trace)[-400:]
        h.s.burst("a", "b", "c", delay=0.1)
        assert "changeset round wait open" not in _trace_text(h.trace), "the box opened while its quiet second was held"
        quiet_release(h.quiet_fifo)
        _wait_words(h.s, "reading the changes", what="the round's box")
        h.s.key("x", delay=0.6)
        h.standin.release()
        wait_box_keys(h.s, h.trace, gui_owner.REVIEW_SETTLED)
        h.s.key("a", delay=0.8)
    holds = _ui(tmp_path, ROUND_HOLD)
    assert holds and "kept=3 refused=0 stop=0" in holds[0], _ui(tmp_path, "keys")
    # the box's own turn kept the x after abc (nothing typed under a box is dropped): four keys come back
    assert any("dropped=0 back=4" in l for l in _ui(tmp_path, "keys release round-wait")), _ui(tmp_path, "keys")
    assert "changeset round wait ignored=0" in _trace_text(h.trace), "a key typed under the box was dropped"
    assert any(l.startswith("ask review dropped=4") for l in _ui(tmp_path, "ask review")), _ui(tmp_path, "ask")


# @scenario SC-ai-capture-wait-3w-esc
def test_an_esc_typed_before_a_rounds_box_stops_it_and_is_not_passed_on(tmp_path):
    """abc and an Esc typed before the box: Esc always means stop, so the round is stopped; the three other
    keys are kept and given back.  The quiet second is held by the test (the editor's loop watches a fifo), so
    the keys are typed in it by the order of events, under any load."""
    with Held(tmp_path, quiet_hold=True) as h:
        h.round_started()
        assert wait_until(h.s, lambda: QUIET_HELD in _trace_text(h.trace), 30, what="the quiet second to be held"), \
            _trace_text(h.trace)[-400:]
        h.s.burst("a", "b", "c", ESC, delay=0.1)
        assert "changeset round wait open" not in _trace_text(h.trace), "the box opened while its quiet second was held"
        quiet_release(h.quiet_fifo)
        assert wait_until(h.s, lambda: _ui(tmp_path, ROUND_HOLD), 15, what="the box's hold")
        assert wait_until(h.s, lambda: ROUND_CLOSED in _trace_text(h.trace), GONE_S,
                          what="the round to be stopped")
        h.standin.release()
    holds = _ui(tmp_path, ROUND_HOLD)
    assert holds and "kept=3 refused=0 stop=1" in holds[0], holds


# @scenario SC-ai-capture-wait-8
def test_esc_in_a_reverts_wait_stops_it_and_the_review_is_shown_again(tmp_path):
    """Revert all with git held at the first file: after a second the box says it is reverting, Esc stops
    the loop, no file is touched, one line says how many were not reverted, and the review comes back."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "u.c").write_text("int u;\n")
    _host(ws, tmp_path / "hosthome", "add", "u.c")
    _host(ws, tmp_path / "hosthome", "commit", "-q", "-m", "u", extra=IDENT_ENV)
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_TWO)
    standin.hold_family(gui_owner.REVERT_BOX)       # the revert's own family, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        s.key("r", delay=0.5)
        held_pid = gui_owner.family_started(trace, gui_owner.REVERT_BOX, 30)
        _wait_words(s, "reverting", what="the revert's box")
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        standin.release()                  # the review is read again, with git free
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED, 30, count=2)     # the review again
        s.key("a", delay=0.8)
    text = _trace_text(trace)
    assert "changeset revert all failed=1 kept=0 left=1" in text, text[-700:]     # the stopped file failed, the second was not reached
    assert (ws / "u.c").read_text() == "int u2;\n", "the second file was touched after Esc"


# @scenario SC-ai-capture-wait-9
def test_esc_does_not_cut_the_end_of_a_commit_and_the_box_says_so(tmp_path):
    """The commit line is held at its commit-tree: the box says Esc is held until it is done, Esc changes
    nothing, and once git is let go the commit is whole."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    standin.hold_family(gui_owner.FINISH_BOX, "commit-tree")    # the commit line itself, by its family and its subcommand
    before = _head(ws, tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        s.key("c", delay=1.2)
        s.key("msg", delay=0.4)
        s.key("\r", delay=0.5)
        _wait_words(s, "finishing the commit", what="the commit's box")
        assert "Esc is held" in " ".join(_screen(s).split()), _screen(s)
        s.key(ESC, delay=1.5)
        assert "finishing the commit" in " ".join(_screen(s).split()), "Esc cut the commit's end:\n" + _screen(s)
        standin.release()
        assert wait_until(s, lambda: "changeset commit end" in _trace_text(trace), 60, what="the end of the commit")
        s.key("a", delay=0.8)
    assert _head(ws, tmp_path) != before, "the commit was not made:\n" + _trace_text(trace)[-600:]


# @scenario SC-ai-capture-wait-11
def test_sigterm_with_git_held_in_a_review_round_ends_the_editor_and_leaves_no_git(tmp_path):
    """SIGTERM while the round waits: the editor ends within the usual bound, whatever git was held."""
    with Held(tmp_path) as h:
        held_pid = h.round_started()
        h.s.proc.send_signal(15)
        assert h.s.ended_within(END_S), "the editor outlived SIGTERM while the review's git was held"
        assert wait_until(h.s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to go with the editor")


# @scenario SC-ai-capture-wait-11-commit
def test_sigterm_with_git_held_in_the_commit_ends_the_editor(tmp_path):
    """SIGTERM while the commit's first step waits for a held git: the editor ends within the usual bound."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    standin.hold_family(gui_owner.STAGE_BOX)        # the commit's first step, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        s.key("c", delay=1.2)
        s.key("msg", delay=0.4)
        s.key("\r", delay=0.5)
        gui_owner.family_started(trace, gui_owner.STAGE_BOX, 60)    # a git of the commit is held before the end is asked for
        s.proc.send_signal(15)
        assert s.ended_within(END_S), "the editor outlived SIGTERM while the commit's git was held"
        standin.release()


# @scenario SC-ai-capture-wait-20
def test_the_hooks_question_has_no_waiting_box_over_it(tmp_path):
    """A hook reformats a file, so a question follows the hooks' box: no box of the commit's steps is drawn
    over the question (a scope is left before a question is asked)."""
    from test_ai_contain_round13 import _hooks
    from test_ai_contain_d185_commit import FORMAT_T
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        s.key("c", delay=1.2)
        s.key("msg", delay=0.4)
        s.key("\r", delay=0.5)
        assert wait_until(s, lambda: "box review-hook-apply settled" in _trace_text(trace), 60, what="the hooks' question")
        s._drain(1.5)
        screen = " ".join(_screen(s).split())
        s.key("w", delay=1.0)
        s.key("a", delay=0.8)
    for words in ("preparing the commit", "finishing the commit", "applying your hooks"):
        assert words not in screen, "a waiting box is over the hooks' question: " + words + "\n" + screen


# @scenario SC-ai-capture-wait-14
def test_a_resize_with_the_rounds_box_up_lays_the_box_out_again(tmp_path):
    """The screen is resized while the round's box is up: the box is laid out again and is still there."""
    with Held(tmp_path) as h:
        h.round_started()
        _wait_words(h.s, "reading the changes", what="the round's box")
        h.s.resize(110, 32)
        assert wait_until(h.s, lambda: ROUND_RELAID in _trace_text(h.trace), GONE_S,
                          what="the box to be laid out again")
        _wait_words(h.s, "reading the changes", what="the box at the new size")
        h.standin.release()


# @scenario SC-ai-capture-wait-f1-no-box
def test_esc_stops_hooks_even_when_their_waiting_box_cannot_open(tmp_path):
    """The hooks' box is refused (the test seam: no window, or no memory, on a real machine) while a hook never
    ends: Esc still stops the hooks, no commit is made, the pane says so, and the trace says the box was
    refused and how long after its level began, which is the line a wait with no box on the screen is read
    from.  A level that asked for its box at once holds the keys and reads Esc whether or not a box came up."""
    from test_ai_contain_d185_hooks import HANG
    from test_ai_contain_d185_commit import _session, _press_c, _end_of_commit
    from test_ai_contain_round13 import _hooks
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        assert wait_until(s, lambda: HOOKS_RUNNING in _trace_text(trace), 60, what="the hooks to be running"), _trace_text(trace)[-400:]
        s._drain(0.6)
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps, more={"XWPE_TEST_FAULT": "wait-box:1"})
    assert _head(ws, tmp_path) == before
    assert "changeset hooks stopped" in trace, trace[-600:]
    assert "you stopped your hooks: not committed" in shown, shown
    assert gui_owner.box_refused_line(gui_owner.HOOKS_BOX) in trace, \
        "a box that did not open was not traced, so a wait with no box on a runner has no cause to read:\n" \
        + trace[-600:]


GO_BUILD_LIMIT_S = 120
RUN_NOTE ="printf 'note\\n' > note.txt && echo ok"
CTRL_G = "\x07"
DLV_WAITING = "starting dlv"
GO_SRC = "package main\n\nfunc main() {\n    x := 3\n    _ = x\n}\n"


def _go_repo(ws):
    """A repository that holds one Go package (dlv builds the folder, so no C file may stand in it)."""
    ws.mkdir(parents=True, exist_ok=True)
    (ws.parent / "hosthome").mkdir(exist_ok=True)
    (ws / "go.mod").write_text("module capwait\n\ngo 1.21\n")
    (ws / "main.go").write_text(GO_SRC)
    _git(ws, "init", "-q")
    _git(ws, "add", "go.mod", "main.go")
    _git(ws, "commit", "-q", "-m", "seed")


def _go_env(tmp_path):
    """The environment of a Go debug start: a `dlv` that waits on a fifo of the row's and then is the real one,
    ahead of everything on PATH, and a Go toolchain that keeps to the row's folders.  Return: (env, the fifo)."""
    held = tmp_path / "dlv.hold"
    os.mkfifo(held)
    bindir = tmp_path / "dlvbin"
    bindir.mkdir()
    (bindir / "dlv").write_text("#!/bin/sh\ngo build -gcflags='all=-N -l' -o /dev/null . >/dev/null 2>&1\nread _ < %s\nexec %s \"$@\"\n"
                                  % (held, shutil.which("dlv")))     # the package is built first, so the answer is quick
    (bindir / "dlv").chmod(0o755)
    env = {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""), "GOFLAGS": "-buildvcs=false"}
    return env, held


def _command_at_its_read(s, fifo):
    """Wait until the command is waiting on @fifo and return the end of it the row holds open.  A fifo can be
    opened for writing without blocking only when a reader has it open: the command's own read is the event
    that says it has started, so the row never infers it from how many programs the editor started."""
    found = []

    def open_writer():
        try:
            found.append(os.open(str(fifo), os.O_WRONLY | os.O_NONBLOCK))
        except OSError as e:
            if e.errno != errno.ENXIO:
                raise
        return bool(found)

    assert wait_until(s, open_writer, 30, what="the command to wait on its fifo")
    return found[0]


def _release_command(writer):
    """Let the command that waits on the fifo go on: write its line and close the row's end."""
    try:
        os.write(writer, b"go\n")
    finally:
        os.close(writer)


# @scenario SC-ai-capture-wait-n2-hold-debug-answer
@needs("dlv", "go")
def test_a_debug_answer_held_behind_the_checkpoint_is_replayed_after_it_and_the_task_ends(tmp_path):
    """The hold of a debug start's answer while a wait is up.  The task is launched from the Messages window
    while a debug adapter starts, and git is held at the checkpoint: the adapter's answer arrives during the
    wait, the screen's owner holds it ("debug start answered while the screen is held") and replays it after
    the wait.  It would close the empty Messages window then, but the task works from it: the window stays,
    nobody is asked, and the task goes on to its end.  The mutation `e_d_start_answered` continues at once when the screen is not idle
    (we_debug.c) removes the held line, and under wpe-asan Messages is closed inside the checkpoint."""
    ws = tmp_path / "ws"
    _go_repo(ws)
    standin = GitStandin(tmp_path)
    go_env, dlv_fifo = _go_env(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_NOTE, more=go_env)
    env["PATH"] = go_env["PATH"] + ":" + standin.env()["PATH"]
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), GO_SRC, filename="main.go", env_extra=env, cols=160, rows=40, wait=1.5) as s:
        s.key(CTRL_G, "r", delay=1.5)
        _wait_words(s, DLV_WAITING, what="the debug start's waiting line, in Messages")
        _launch(s)
        gui_owner.family_started(trace, gui_owner.CHECKPOINT_BOX, 30)
        _release_command(_command_at_its_read(s, dlv_fifo))   # a line written before the wrapper opens its end is lost with the pipe: write when it reads
        assert wait_until(s, lambda: _ui(tmp_path, "debug start answered while the screen is held"), 8,
                          what="the adapter's answer, kept behind the wait"), s.process_report()
        standin.release()
        assert wait_until(s, lambda: _ui(tmp_path, "debug start left its empty Messages window"), 30,
                          what="the adapter's answer to leave Messages"), s.process_report()
        assert wait_until(s, lambda: "agent done" in _trace_text(trace), 30, what="the task's own end"), \
            _trace_text(trace)[-400:]
        assert "agent target gone" not in _trace_text(trace) and ENDS_WITH_WINDOW not in "\n".join(s.display())
        assert s.alive(), "the editor ended"


GIT_MARK = "[git] "                  # a command that starts with it is watched, and its look asks git in a SHA-256 repository
LIMIT_S = 3                          # the tool limit of the rows that cut a command or its look
NEAR_END_S = 1.5                     # a command that is let go this long after its start ends well before the limit


def _command_fifo(ws):
    """A fifo in the workspace that a watched command reads before it ends: the row lets it go when it wants,
    so the command's time is the row's and not a sleep's."""
    fifo = ws / "cmd.release"
    os.mkfifo(fifo)
    return fifo


def _sha_repo(ws):
    """A SHA-256 repository: the look at what a watched command left reads its index through git, the one way
    to hold the look with the stand-in git."""
    ws.mkdir(parents=True, exist_ok=True)
    (ws.parent / "hosthome").mkdir(exist_ok=True)
    _git(ws, "init", "-q", "--object-format=sha256")
    (ws / "t.c").write_text(ORIG)
    _git(ws, "add", "t.c")
    _git(ws, "commit", "-q", "-m", "seed")


def _watched_session(tmp_path, command, more=None):
    """Return (env, trace, standin) of a session whose only command is the watched @command, limit LIMIT_S."""
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, GIT_MARK + command,
                      more={**gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LIMIT_S), **(more or {})})
    return env, trace, standin


INDEX_QUESTION = "gitwatch index by git op="      # the editor's line: a look asked git about the index (written before git starts)


def _index_questions(trace):
    """How many questions about the index the looks have asked git so far: the row's own named event for "the
    look's git is the next one", never a count of the gits the editor started."""
    return _trace_text(trace).count(INDEX_QUESTION)


LOOK_HELD_MOST_S = 8                 # the look's git has ten seconds (WPE_AI_FACTS_TIMEOUT_S), on a slow machine too


def _look_held_s(trace):
    """The seconds the look after the command has gone on, as the editor says them beside it; 0 before it does."""
    said = re.findall(re.escape(LOOK_AFTER_WORDS) + r" \((\d+) s\)", _trace_text(trace))
    return int(said[-1]) if said else 0


# @scenario SC-ai-capture-wait-13
def test_a_command_that_ended_before_its_limit_keeps_its_status_when_its_look_is_held_past_it(tmp_path):
    """The command ends half a second before the tool limit and its look (git, held) runs past the limit: the
    model reads the command's own status, not a timeout.

    The look's git has a limit of its own (ten seconds, whatever the machine), so it is held until the command's
    limit is over, by the seconds the editor says beside it, and no longer."""
    ws = tmp_path / "ws"
    _sha_repo(ws)
    fifo = _command_fifo(ws)
    env, trace, standin = _watched_session(tmp_path, "read _ < %s; echo ok > near.txt" % fifo)
    standin.hold_family(gui_owner.LOOK_AFTER_BOX)   # the look after the command, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved"), _trace_text(trace)[-400:]
        reader = _command_at_its_read(s, fifo)      # the command is running: the look before it is over
        limit = gui_owner.armed_bounds(trace, gui_owner.UNSCOPED_FAMILY)[0]
        asked = _index_questions(trace)
        s._drain(NEAR_END_S)                        # the command ends a good while before the limit
        _release_command(reader)
        assert wait_until(s, lambda: (ws / "near.txt").exists(), 30, what="the command to end"), _trace_text(trace)[-400:]
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the look's git"), _trace_text(trace)[-400:]
        held = min(limit - 1, LOOK_HELD_MOST_S)     # with the command's own time this is past its limit
        assert wait_until(s, lambda: _look_held_s(trace) >= held, 30, what="the command's limit to pass"), \
            _trace_text(trace)[-400:]
        assert gui_owner.command_end(trace) is None, "the command was answered while its look was held"
        standin.release()
        assert wait_until(s, lambda: gui_owner.command_end(trace), 60, what="the command's result"), \
            _trace_text(trace)[-600:]
        done = gui_owner.command_end(trace)
        text = _trace_text(trace)
    assert "agent tool timed out" not in text, "the command that ended in time was answered as timed out:\n" + text[-600:]
    assert gui_owner.tool_end_ladders(trace) == [], "the row held the look past the look's own limit:\n" + text[-600:]
    assert (done.status, done.timed_out, done.most_reads) == (0, 0, 0), done


HOST_STUB = "import sys\nsys.exit(0)\n"          # an engine that is gone as soon as it starts
HOST_ENDED = "ended at its start with no word of its own"      # what ends the session of such an engine


# @scenario SC-ai-capture-wait-18
@requires("enable-ai-agent-host")
def test_a_hosted_engine_that_exits_while_the_checkpoint_is_held_ends_the_session_after_it(tmp_path):
    """The hosted engine exits while the session's first checkpoint git is held: the editor goes on waiting for
    git, takes the checkpoint, and only then reads the engine's end and ends the session with its notice (a
    sanitizer build aborts when the end is handled under the wait and the session is used after it).
    The mutation `e_fd_watch` moved before `host_take_checkpoint` leaves it green, plain and under ASan: the
    engine's end is kept behind the wait by the screen's owner, so the order is a second guard."""
    ws = tmp_path / "ws"
    _repo(ws)
    # In the workspace, the one place of the row's folders the engine's sandbox shows: a stub that
    # stays out of it is not run at all, and the session ends for that, not for the engine's exit.
    stub = ws / "engine.py"
    stub.write_text(HOST_STUB)
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT,
                      more={"XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_HOST_CMD": "python3 %s" % stub})
    env.pop("XWPE_AI_BACKEND", None)
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the session's first checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        gui_owner.family_started(trace, gui_owner.CHECKPOINT_BOX, 60)
        s._drain(2.0)                               # the engine is gone long before git is let go
        standin.release()
        _pane_says(s, HOST_ENDED)
        assert s.alive(), "the editor ended"


REPLAY_NOTE = "the editor ended while an assistant command was running in"


def _watch_records(tmp_path):
    """The records of the check of what a command left, in the state folder the rows share."""
    found = []
    for root, _dirs, files in os.walk(str(tmp_path / "state")):
        if os.path.basename(root) == "ai-watch":
            found.extend(os.path.join(root, n) for n in files)
    return found


# @scenario SC-ai-capture-wait-23
def test_sigterm_in_the_look_after_a_command_keeps_its_record_and_the_next_editor_does_the_check(tmp_path):
    """The look after a watched command is held (git) and the editor is ended: it is gone within the usual bound,
    the record of the check is still in the state folder, and the next editor that starts does the check and
    says so before its first command."""
    ws = tmp_path / "ws"
    _sha_repo(ws)
    fifo = _command_fifo(ws)
    env, trace, standin = _watched_session(tmp_path, "read _ < %s; echo ok > left.txt" % fifo)
    standin.hold_family(gui_owner.LOOK_AFTER_BOX)   # the look after the command, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved"), _trace_text(trace)[-400:]
        reader = _command_at_its_read(s, fifo)      # the command is running: the look before it is over
        _release_command(reader)
        gui_owner.family_started(trace, gui_owner.LOOK_AFTER_BOX, 30)       # the look's git is held
        s.proc.send_signal(15)
        assert s.ended_within(END_S), "the editor outlived SIGTERM while the look was held"
        standin.release()
    first_records = _watch_records(tmp_path)           # the ended editor's own: the second editor's command writes one of its own
    assert first_records, "the record of the check was removed unread: %r" % first_records
    trace2 = tmp_path / "trace2.txt"
    env2 = {**env, "XWPE_AI_TRACE": str(trace2), "XWPE_UI_TRACE": str(tmp_path / "ui2.trace")}
    with WpeSession(str(ws), ORIG, env_extra=env2, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "agent tool done" in _trace_text(trace2) and REPLAY_NOTE in _trace_text(trace2), 60,
                          what="the replay's note"), _trace_text(trace2)[-800:]
        # The note is only the check's words; the record is taken away by the caller of the check when it
        # is done, and the second editor's own command (still waiting on its fifo when this editor is
        # ended) keeps a record of its own by design.  So the event is the ended editor's record being gone.
        assert wait_until(s, lambda: not set(first_records) & set(_watch_records(tmp_path)), 30,
                          what="the check's record to be taken away"), \
            "the record was kept after the check was done: %r" % _watch_records(tmp_path)


ALT_K = "\033k"              # Make: runs the folder's makefile
BUILD_SEEN_S = 5
BUILD_FLOOD_LINES = 131072        # 64-byte lines: some eight megabytes
MAKEFILE_FLOOD = ("all:\n\t@echo $$$$ > build.pid\n\t@read _ < go\n"
                  "\t@yes xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx | head -n %d\n"
                  "\t@touch marker\n" % BUILD_FLOOD_LINES)


# @scenario SC-ai-capture-wait-1
def test_a_build_started_before_goes_on_while_the_checkpoints_git_is_held(tmp_path):
    """A build the user started writes more than a pipe holds while the launch's first git is held: the editor
    serves the build's output during the wait, so the build ends (its marker file is there) while the hold is
    still on.  With the wait's call into the loop replaced by a sleep the build still ended and the held git was
    gone, so the row went red for the git's sake and not for the build's: it is a guard of the sequence."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "Makefile").write_text(MAKEFILE_FLOOD)
    os.mkfifo(ws / "go")
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT_K, delay=0.5)
        assert wait_until(s, lambda: (ws / "build.pid").exists(), 30, what="the build to start")
        _launch(s)
        held_pid = gui_owner.family_started(trace, gui_owner.CHECKPOINT_BOX, 60)
        _release_command(_command_at_its_read(s, ws / "go"))
        assert wait_until(s, lambda: (ws / "marker").exists(), BUILD_SEEN_S, what="the build to end during the hold"), \
            "the build was starved while git was held:\n" + _trace_text(trace)[-400:]
        assert not gui_owner.process_gone(held_pid), "git was let go before the build ended"
        standin.release()


# ---- the checkpoint's own wait: its box, its Esc, its limit ------------------------------------------------
# The run's replies carry no command here: the only gits are the checkpoint's, so the first start is the
# checkpoint's first git by the order of events, and a later one would be a git started after the stop.
CK_WORDS = "taking the checkpoint"
CK = gui_owner.CHECKPOINT_BOX.trace          # the prefix of the checkpoint box's trace lines
CK_OPEN = gui_owner.box_open_line(gui_owner.CHECKPOINT_BOX)
CK_HOLD = gui_owner.CHECKPOINT_BOX.hold      # the name a test's XWPE_UI_HOLD gives the box's hold
CK_HOLD_LINE = gui_owner.box_hold_line(gui_owner.CHECKPOINT_BOX)
CK_QUIET_HELD = gui_owner.box_quiet_held_line(gui_owner.CHECKPOINT_BOX)
CK_CLOSED = gui_owner.box_closed_line(gui_owner.CHECKPOINT_BOX)
CK_STOPPED_TRACE = "checkpoint stopped"
STEP_STOPPED = "agent step stopped"          # the editor's line: the run's step that asked for it was cancelled
HOST_STOPPED = "host start stopped"          # the editor's line: the hosted session that asked for it was ended
STOPPED_FIRST_HALF = "stopped while the checkpoint was taken"
NOT_RUN = "the command was not run"
SENTENCE_ESC_COMMAND = "[agent] %s; %s" % (STOPPED_FIRST_HALF, NOT_RUN)
SENTENCE_ESC_WRITE = "[agent] %s; the file was not written" % STOPPED_FIRST_HALF
SENTENCE_ESC_HOST = "[agent] %s; the session was not started" % STOPPED_FIRST_HALF
SENTENCE_LIMIT_COMMAND = "[agent] the checkpoint was not taken: git did not answer in time; %s" % NOT_RUN
CK_LIMIT_S = 2                               # the tool limit of the row that never lets git go
CK_LIMIT_BOUND_S = 4                         # the checkpoint is over this long after the launch at the latest
CHANGES_NOTHING = "TOOL run_command true@@TURN@@DONE nothing to do"     # a first step that can write, and does not
ALT_WINDOW_1 = "\0331"                       # Alt-1: the file's window, where the kept keys went
REVIEW_WAITS = "agent question waits for the user"   # the editor's line: keys were typed during the run, so its review does not open by itself
REVIEW_EMPTY = "changeset empty"           # the editor's line: the run is over and the review has nothing to show; keys reach the text again


def _ck_session_env(tmp_path, standin, more=None):
    """The environment of a run whose only step is a command that changes nothing: the dial is raised, so the
    checkpoint comes before that step."""
    return _env(tmp_path, standin, RUN_EDIT, more={"XWPE_AI_MOCK_REPLY": CHANGES_NOTHING, **(more or {})})


def _ck_seconds(s):
    """The seconds the checkpoint's box shows (`taking the checkpoint (N s)`), or -1 when it is not there."""
    found = re.search(CK_WORDS + r" \((\d+) s\)", " ".join(_screen(s).split()))
    return int(found.group(1)) if found else -1


def _pane_says(s, sentence):
    """Wait until the assistant's pane holds @sentence whole, whatever width the pane wrapped it at."""
    assert wait_pane_words(s, sentence, 15), _screen(s)


def _pane_text(s):
    """Everything the assistant's pane shows now, one line per sentence, whatever width the pane wrapped at."""
    return "\n".join(pane_logical_lines(read_pane(s)))


def _ck_first_git(trace):
    """Wait for the checkpoint's first git and return the pid the editor named for it: the editor says the
    family of every start, so the row waits at that line and never at a count of the starts."""
    return gui_owner.family_started(trace, gui_owner.CHECKPOINT_BOX, 60)


def _stopped_ms(trace, how):
    """The ms the checkpoint's wait lasted when it was stopped (`checkpoint stopped by=<how> after=N`), or None."""
    found = re.search(CK_STOPPED_TRACE + r" by=" + how + r" after=(\d+)", trace)
    return int(found.group(1)) if found else None


def _stall_why(text, prefix=CK):
    """Why the editor says the wait of the family @prefix has gone on with no box
    (`<family> wait stalled after=<ms> why=<words> depth=<N>`), or None while it has said nothing."""
    found = re.search(re.escape(prefix) + r" wait stalled after=(-?\d+) why=(.*?) depth=(\d+)", text)
    return found.group(2) if found else None


def _stall_after_ms(text, prefix=CK):
    """The ms the wait of the family @prefix had gone on with no box when the editor said so, or None."""
    found = re.search(re.escape(prefix) + r" wait stalled after=(-?\d+) why=", text)
    return int(found.group(1)) if found else None


# @scenario SC-ai-capture-wait-2
def test_a_checkpoint_held_past_the_quiet_second_shows_its_box_with_the_seconds(tmp_path):
    """The launch's first git is held: after the quiet second the box says it is taking the checkpoint, with
    the seconds of the clock (a later look says more seconds, never a count of turns)."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin)
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        _ck_first_git(trace)
        assert wait_until(s, lambda: _ck_seconds(s) >= 1, 30, what="the box 'taking the checkpoint (N s)'"), _screen(s)
        after = _open_after_ms(_trace_text(trace), CK)
        assert after is not None and after >= QUIET_MS, "the box opened %r ms after the level began:\n%s" % (after, _trace_text(trace)[-400:])
        assert wait_until(s, lambda: _ck_seconds(s) >= 2, 30, what="the seconds to go on from the clock"), _screen(s)
        standin.release()


CPU_WINDOW_S = 8                 # seconds of the box's own clock the hold is measured over
CPU_SHARE_MAX = 0.01             # the editor's CPU time over the window, as a share of it; measured: a waiting editor 0.000, a wait cut to 1 ms slices about 0.02 (a 1000 Hz wake-up loop), a busy loop far more
STAT_UTIME, STAT_STIME = 11, 12  # fields 14 and 15 of /proc/<pid>/stat, counted from the state (field 3)


def _cpu_seconds(pid):
    """The CPU time (user plus system) the editor @pid has used so far, in seconds, from its own /proc stat."""
    fields = gui_owner._stat_fields(pid)
    assert fields is not None, "the editor %d is gone" % pid
    return (int(fields[STAT_UTIME]) + int(fields[STAT_STIME])) / os.sysconf("SC_CLK_TCK")


# @scenario SC-ai-capture-wait-2-cpu
def test_a_held_wait_uses_no_cpu(tmp_path):
    """The checkpoint's git is held and its box is up: over a few seconds of the box's clock the editor's own CPU
    time stays a small share of the wall time, so a wait that spins on short slices is caught."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin)
    assert "XWPE_TEST_STATE_DUMP" not in env and gui_owner.STATE_DUMP_VAR not in env     # a spinning editor could block on a full dump pipe and look idle
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        _ck_first_git(trace)
        assert wait_until(s, lambda: _ck_seconds(s) >= 1, 30, what="the box 'taking the checkpoint (N s)'"), _screen(s)
        first = _ck_seconds(s)
        cpu0 = _cpu_seconds(s.proc.pid)
        assert wait_until(s, lambda: _ck_seconds(s) >= first + CPU_WINDOW_S, 30, what="the box's clock to run on"), _screen(s)
        used = _cpu_seconds(s.proc.pid) - cpu0
        standin.release()
        print("held wait: editor cpu %.3f s over %d s of the box's clock" % (used, CPU_WINDOW_S))
        assert used <= CPU_SHARE_MAX * CPU_WINDOW_S, \
            "the editor used %.3f s of CPU over %d s of a held wait (limit %.2f s)" % (used, CPU_WINDOW_S, CPU_SHARE_MAX * CPU_WINDOW_S)


# @scenario SC-ai-capture-wait-2-stall
def test_a_wait_whose_box_was_refused_says_why_it_has_no_box(tmp_path):
    """The launch's checkpoint is held and every box is refused (the test seam): the wait goes on with no box,
    and once its quiet time is long past the editor names the wait and why it has no box, so a machine where a
    box never appears is read from one line of its own instead of from a timeout.  A box that speaks only after
    its quiet second reads no key while it has none, so the row lets git go to end the wait."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin, {"XWPE_TEST_FAULT": "wait-box:1"})
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        _ck_first_git(trace)
        assert wait_until(s, lambda: gui_owner.box_refused_line(gui_owner.CHECKPOINT_BOX) in _trace_text(trace), 30,
                          what="the checkpoint's box to be refused"), _trace_text(trace)[-400:]
        assert wait_until(s, lambda: _stall_why(_trace_text(trace)) == "its box was refused", 30,
                          what="the trace to say why the wait has no box"), _trace_text(trace)[-400:]
        assert _stall_after_ms(_trace_text(trace)) >= QUIET_MS, \
            "the wait was said to have no box before its own quiet time was over:\n" + _trace_text(trace)[-400:]
        standin.release()
        assert wait_until(s, lambda: REVIEW_EMPTY in _trace_text(trace), 60, what="the run's end and its empty review"), \
            _trace_text(trace)[-400:]
        assert s.alive(), "the editor ended"


# @scenario SC-ai-capture-wait-3e
def test_every_letter_typed_while_the_checkpoints_box_is_up_is_in_his_file_and_none_goes_to_the_model(tmp_path):
    """The task's checkpoint waits on a git that the test holds (the stand-in waits on a pipe, not on a clock)
    and its box is up while he types his code; when it lets go, every letter is in his file, in order, and
    nothing of it was sent to the model."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin, {})
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    typed = "call_one();"
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        _ck_first_git(trace)
        _wait_words(s, CK_WORDS, what="the checkpoint's box")
        s.burst(*typed, delay=0.1)                   # typed while the box is up
        standin.release()
        assert wait_until(s, lambda: REVIEW_EMPTY in _trace_text(trace), 60, what="the run's end and its empty review"), \
            _trace_text(trace)[-400:]
        s.key(ALT_WINDOW_1, delay=0.6)               # the review left the focus in Messages: the keys went to t.c
        s.save()
        text = s.text()
    sent = [l for l in _trace_text(trace).splitlines() if l.startswith("mock question") and "call_" in l]
    assert not sent, "what he typed went to the model:\n" + "\n".join(sent)
    assert typed in text, "not every letter typed under the box is in his file, in order: %r" % text


# @scenario SC-ai-capture-wait-3c
def test_keys_typed_in_the_checkpoints_quiet_second_are_kept_and_one_typed_while_its_box_is_up_is_not(tmp_path):
    """abc typed while the launch's checkpoint waits in its quiet second (held by the test, through a fifo the
    loop watches) are in the text, in order, after the box closed, and so is a Z typed while the box was up,
    after them (the name is the old contract's)."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    fifo = quiet_hold_fifo(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin, {"XWPE_UI_HOLD": quiet_hold_spec(fifo, CK_HOLD),
                                                     **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_REPLY_MS)})
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: CK_QUIET_HELD in _trace_text(trace), 60, what="the quiet second to be held"), _trace_text(trace)[-400:]
        s.burst("a", "b", "c", delay=0.1)
        assert CK_OPEN not in _trace_text(trace), "the box opened while its quiet second was held"
        quiet_release(fifo)
        _wait_words(s, CK_WORDS, what="the checkpoint's box")
        s.key("Z", delay=0.6)
        standin.release()
        assert wait_until(s, lambda: CK_CLOSED in _trace_text(trace), 30, what="the box to close"), _trace_text(trace)[-400:]
        # The run changed nothing: the look before its end finds nothing to review, so no question waits for
        # the user to open it, whatever was typed, and the run is over.
        assert wait_until(s, lambda: REVIEW_EMPTY in _trace_text(trace), 60, what="the run's end and its empty review"), _trace_text(trace)[-400:]
        assert REVIEW_WAITS not in _trace_text(trace), "a run that changed nothing made its user open an empty review"
        assert "changeset looked n=0 unknown=0" in _trace_text(trace), "the end of the run did not look first"
        s.key(ALT_WINDOW_1, delay=0.6)             # the review left the focus in Messages: the keys went to t.c, so save that window
        s.save()
        text = s.text()
        screen = _screen(s)
    holds = _ui(tmp_path, CK_HOLD_LINE)
    assert holds and "kept=3 refused=0 stop=0" in holds[0], _ui(tmp_path, "keys")
    assert "abc" in text, "the kept keys are not in the text, in order: %r\n%s\n%s" % (text, screen, _ui(tmp_path, ""))
    assert "abcZ" in text, "the key typed while the box was up is not after the kept ones: %r" % text
    assert CK + " wait ignored=0" in _trace_text(trace), "a key typed under the box was dropped"


# @scenario SC-ai-capture-wait-4
def test_esc_in_the_checkpoints_box_stops_it_and_the_command_is_not_run(tmp_path):
    """Esc with the box up before the run's first command: the held git is gone, no later git starts, the command
    is not run, the run ends, and the pane says it was stopped and that the command was not run."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin)
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        held_pid = _ck_first_git(trace)
        _wait_words(s, CK_WORDS, what="the checkpoint's box")
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped"), \
            "Esc did not stop the held git (pid %d)" % held_pid
        assert wait_until(s, lambda: STEP_STOPPED in _trace_text(trace), GONE_S, what="the step to be stopped"), _trace_text(trace)[-400:]
        _pane_says(s, SENTENCE_ESC_COMMAND)
        _pane_says(s, "[AI] cancelled")
        text = _trace_text(trace)
        standin.release()
    assert gui_owner.starts_after(trace, held_pid) == [], "git was started after Esc:\n" + text[-600:]
    assert CK_STOPPED_TRACE in text and "checkpoint snapshot" not in text, text[-600:]
    assert gui_owner.family_starts(trace, gui_owner.UNSCOPED_FAMILY) == [], "the command was run:\n" + text[-600:]
    assert text.count("agent turn=") == 1, "the run went on after Esc:\n" + text[-600:]


# @scenario SC-ai-capture-wait-5
def test_esc_in_the_checkpoint_a_write_asked_for_mid_run_cancels_the_run_and_writes_nothing(tmp_path):
    """The dial is raised while the first reply is out: the write that comes takes the checkpoint first, and
    Esc in its box stops it.  The file is not written, the run is cancelled as an Esc on a run cancels it, and
    the task driver never takes a step under the wait."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    turns = "@@TURN@@".join(["TOOL write_file out.txt\nhello\n@@END", "DONE wrote"])
    env, trace = _env(tmp_path, standin, RUN_EDIT, more={"XWPE_AI_MOCK_REPLY": turns, "XWPE_AI_POLICY": "ask",
                                                          **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 6000)})
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the dial is ask: the run's only git is the checkpoint's
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        s.key(ALT.AI)
        s.key("y", delay=0.8)                       # ask -> edits, while the reply is out
        assert wait_until(s, lambda: "policy set edits" in _trace_text(trace), 15, what="the dial to be raised"), _trace_text(trace)[-400:]
        held_pid = _ck_first_git(trace)
        _wait_words(s, CK_WORDS, what="the checkpoint's box")
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        assert wait_until(s, lambda: STEP_STOPPED in _trace_text(trace), GONE_S, what="the step to be stopped"), _trace_text(trace)[-400:]
        _pane_says(s, SENTENCE_ESC_WRITE)
        _pane_says(s, "[AI] cancelled")
        text = _trace_text(trace)
        standin.release()
    assert not (ws / "out.txt").exists(), "the file was written after the checkpoint was stopped"
    assert "task step under a kept wait" not in text, text[-600:]
    assert gui_owner.starts_after(trace, held_pid) == [], "git was started after Esc:\n" + text[-600:]


HOST_WAITS_STUB = "import sys\nsys.stdin.read()\n"          # an engine that stays until its input is closed


# @scenario SC-ai-capture-wait-6
@requires("enable-ai-agent-host")
def test_esc_in_the_checkpoint_of_a_hosted_sessions_start_ends_the_session_unstarted(tmp_path):
    """Esc in the box of the checkpoint a hosted session takes at its start: the session is ended with the
    sentence that says it was not started, and nothing is sent to the engine."""
    ws = tmp_path / "ws"
    _repo(ws)
    stub = tmp_path / "engine.py"
    stub.write_text(HOST_WAITS_STUB)
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT,
                      more={"XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_HOST_CMD": "python3 %s" % stub})
    env.pop("XWPE_AI_BACKEND", None)
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the session's first checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        held_pid = _ck_first_git(trace)
        _wait_words(s, CK_WORDS, what="the checkpoint's box")
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        assert wait_until(s, lambda: HOST_STOPPED in _trace_text(trace), GONE_S, what="the session to be ended"), _trace_text(trace)[-400:]
        _pane_says(s, SENTENCE_ESC_HOST)
        text = _trace_text(trace)
        assert s.alive(), "the editor ended"
        standin.release()
    assert "host start policy" not in text and "host send" not in text, text[-600:]
    assert gui_owner.starts_after(trace, held_pid) == [], "git was started after Esc:\n" + text[-600:]


# @scenario SC-ai-capture-wait-10
def test_a_checkpoint_whose_git_never_ends_stops_the_run_at_the_tool_limit(tmp_path):
    """The checkpoint's git never answers and the tool limit is two seconds: the pane gives the limit's sentence,
    the command is not run, one git was started, the snapshot is not taken in its place, and the editor's own
    clock says it was over inside the bound."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin, gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", CK_LIMIT_S))
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        held_pid = _ck_first_git(trace)
        assert wait_until(s, lambda: STEP_STOPPED in _trace_text(trace), 60, what="the step to be stopped"), _trace_text(trace)[-400:]
        _pane_says(s, SENTENCE_LIMIT_COMMAND)
        assert gui_owner.family_starts(trace, gui_owner.UNSCOPED_FAMILY) == [], "the command was run"
        text = _trace_text(trace)
        standin.release()
    assert gui_owner.starts_after(trace, held_pid) == [], "a git was started after the limit:\n" + text[-600:]
    assert CK_STOPPED_TRACE in text and "checkpoint snapshot" not in text, text[-600:]
    took = _stopped_ms(text, "limit")
    assert took is not None and took < gui_owner.scaled(CK_LIMIT_BOUND_S) * 1000, "the checkpoint took %r ms:\n%s" % (took, text[-400:])


# @scenario SC-ai-capture-wait-11-launch
def test_sigterm_with_the_launchs_checkpoint_held_ends_the_editor_and_leaves_no_git(tmp_path):
    """SIGTERM while the launch's checkpoint waits for a held git: the editor ends within the usual bound and
    the held git goes with it.

    A guard: the end pipe's callback runs inside any wait that serves the loop and ends every child, so taking
    die_with_editor away alone leaves this green.  It goes red when the end is held off while a wait is up and
    the wait owner's own end check is removed: the checkpoint's wait must give way to the editor's end."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _ck_session_env(tmp_path, standin)
    standin.hold_family(gui_owner.CHECKPOINT_BOX)   # the launch's own checkpoint, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        held_pid = _ck_first_git(trace)
        s.proc.send_signal(15)
        assert s.ended_within(END_S), "the editor outlived SIGTERM while the launch's checkpoint was held"
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to go with the editor")
        standin.release()


# ---- the looks' own voice: the check before a command, the check after it ------------------------------------
# A tool command is watched: git is asked about the index before it starts and again after it ends.  Each of
# those checks is one family for the user: after the quiet second a box says what is being checked, Esc stops
# it, and the tool limit bounds it.  The stand-in git holds the check; the row lets the command go by its own
# fifo, so every moment is picked by an event the editor or the command writes.
LOOK_AFTER_WORDS = "checking what the command left"
LOOK_BEFORE_WORDS = "checking the index before the command"
LOOK_AFTER_OPEN = gui_owner.box_open_line(gui_owner.LOOK_AFTER_BOX)
LOOK_AFTER_CLOSED = gui_owner.box_closed_line(gui_owner.LOOK_AFTER_BOX)
LOOK_BEFORE_OPEN = gui_owner.box_open_line(gui_owner.LOOK_BEFORE_BOX)
LOOK_KEPT_NOTE = "did not finish; it runs when the editor next starts."
LOOK_STOPPED_LINE = "[agent] stopped while the index was checked before the command; the command was not started"
GIT_NOT_STARTED = "git work was not started"    # the pane's line for a git command that could not start for no reason the pane already gave
LOOK_LATE_NOTE ="[AI] not started: the check of the index before the command did not answer in time."
LOOK_LATE_RESULT = "not started: the check of the index before the command did not answer in time"
LOOK_STOPPED_RESULT = "not started: stopped by the user"
LOOK_UNLIMITED_S = 60                # the tool limit of the rows that stop a look by hand: the limit must not come first


def _turns(trace):
    """How many turns the run has asked the model for (`agent turn=` lines): the run went on, or it did not."""
    return _trace_text(trace).count("agent turn=")


def _look_after_held(tmp_path):
    """Return (ws, env, trace, standin, fifo) of a session whose only command is watched and waits for the
    row, with the check of what it leaves held: the hold is that check's own family, armed before the editor
    starts, so it catches the check's git and nothing else."""
    ws = tmp_path / "ws"
    _sha_repo(ws)
    fifo = _command_fifo(ws)
    env, trace, standin = _watched_session(tmp_path, "read _ < %s; echo ok > left.txt" % fifo,
                                           gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LOOK_UNLIMITED_S))
    standin.hold_family(gui_owner.LOOK_AFTER_BOX)
    return ws, env, trace, standin, fifo


# @scenario SC-ai-capture-wait-12
def test_esc_in_the_box_of_the_check_after_a_command_stops_the_check_and_keeps_its_record(tmp_path):
    """The check of what a command left is held (git): after the quiet second the box says what is being
    checked, one Esc stops it, the held git is gone, the check asks git nothing more, and the note says the
    check is kept for the editor's next start (its record is still in the state folder)."""
    ws, env, trace, standin, fifo = _look_after_held(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved"), _trace_text(trace)[-400:]
        reader = _command_at_its_read(s, fifo)      # the command is running: the check before it is over
        asked = _index_questions(trace)
        _release_command(reader)
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the check's git"), _trace_text(trace)[-400:]
        _wait_words(s, LOOK_AFTER_WORDS, what="the box of the check after the command")
        held_pid = gui_owner.family_started(trace, gui_owner.LOOK_AFTER_BOX, 30)
        asked = _index_questions(trace)             # the review that follows the run asks git too, but never about the index
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped"), \
            "Esc did not stop the held git (pid %d)" % held_pid
        _pane_says(s, LOOK_KEPT_NOTE)
        shown = _pane_text(s)
        records = _watch_records(tmp_path)
        text = _trace_text(trace)
        standin.release()
    assert LOOK_NOT_CHECKED not in shown, "the pane says the index could not be read after Esc, as if the check had run:\n" + shown
    assert _index_questions(trace) == asked, "the check asked git again after Esc:\n" + text[-600:]
    assert records, "the record of the check was removed although it did not finish"


SHALLOW_SAID = "the list of commits where git cuts history"   # the watch's line for a changed .git/shallow, found without git


# @scenario SC-ai-capture-wait-12-after-cut
def test_esc_in_the_check_after_a_command_keeps_what_the_check_found_without_git(tmp_path):
    """The command changed .git/shallow, then the check of what it left is held in its question to git about
    the index and Esc stops it.  The checks that need no git still ran and their finding is real: the pane
    says the command changed the list of commits where git cuts history, beside the note that the rest is
    kept.  Only the line that would say the index "could not be read" is the stop's and is left out.  Red when
    every line after the stop is dropped."""
    ws = tmp_path / "ws"
    _sha_repo(ws)
    fifo = _command_fifo(ws)
    env, trace, standin = _watched_session(tmp_path, "git rev-parse HEAD > .git/shallow; read _ < %s; echo ok > left.txt" % fifo,
                                           gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LOOK_UNLIMITED_S))
    standin.hold_family(gui_owner.LOOK_AFTER_BOX)   # the check after the command, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved"), _trace_text(trace)[-400:]
        reader = _command_at_its_read(s, fifo)      # shallow is written; the check before the command is over
        asked = _index_questions(trace)
        _release_command(reader)
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the check's git"), _trace_text(trace)[-400:]
        _wait_words(s, LOOK_AFTER_WORDS, what="the box of the check after the command")
        held_pid = gui_owner.family_started(trace, gui_owner.LOOK_AFTER_BOX, 30)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        _pane_says(s, LOOK_KEPT_NOTE)
        shown = _pane_text(s)
        standin.release()
    assert SHALLOW_SAID in shown, "a finding of the check made before Esc was dropped:\n" + shown
    assert LOOK_NOT_CHECKED not in shown, "the pane says the index could not be read after Esc, as if the check had run:\n" + shown


def _look_before_held(tmp_path, limit_s=LOOK_UNLIMITED_S):
    """Return (ws, env, trace, standin) of a session whose watched command (it makes ran.txt) has the check
    before it held: the hold is that check's own family, armed before the editor starts."""
    ws = tmp_path / "ws"
    _sha_repo(ws)
    env, trace, standin = _watched_session(tmp_path, "echo ok > ran.txt",
                                           gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", limit_s))
    standin.hold_family(gui_owner.LOOK_BEFORE_BOX)
    return ws, env, trace, standin


# @scenario SC-ai-capture-wait-12-before
def test_esc_in_the_box_of_the_check_before_a_command_refuses_the_command_and_ends_the_task(tmp_path):
    """The check of the index before a command is held and Esc stops it: the command never starts (its file is
    not made, no start after the held git), the pane says so and "[AI] cancelled", and the run asks the model
    for no further turn."""
    ws, env, trace, standin = _look_before_held(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: _index_questions(trace) >= 1, 60, what="the check before the command"), _trace_text(trace)[-400:]
        _wait_words(s, LOOK_BEFORE_WORDS, what="the box of the check before the command")
        held_pid = gui_owner.family_started(trace, gui_owner.LOOK_BEFORE_BOX, 30)
        turns = _turns(trace)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        _pane_says(s, LOOK_STOPPED_LINE)
        _pane_says(s, "[AI] cancelled")
        shown = _pane_text(s)
        text = _trace_text(trace)
        standin.release()
    assert GIT_NOT_STARTED not in shown, "the pane gives a second reason for a command Esc had stopped:\n" + shown
    assert not (ws / "ran.txt").exists(), "the command ran after Esc stopped the check before it"
    # The run is over, so the editor looks at what it changed for the review it owes: that git is not the command's.
    after = [st for st in gui_owner.starts_after(trace, held_pid) if st.family != gui_owner.ROUND_BOX.hold]
    assert after == [], "a program was started after Esc:\n" + text[-600:]
    assert _turns(trace) == turns, "the run asked the model again after Esc:\n" + text[-600:]


# @scenario SC-ai-capture-wait-12c
def test_the_limit_in_the_check_before_a_command_refuses_the_command_and_goes_back_to_the_model(tmp_path):
    """The check of the index before a command is held past the tool limit: the command never starts, the pane
    and the model's next turn say that the check did not answer in time, and the run goes on (Esc would have
    ended it)."""
    ws, env, trace, standin = _look_before_held(tmp_path, LIMIT_S)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: _index_questions(trace) >= 1, 60, what="the check before the command"), _trace_text(trace)[-400:]
        turns = _turns(trace)
        assert wait_until(s, lambda: _turns(trace) > turns, 60, what="the run to go back to the model"), _trace_text(trace)[-600:]
        _pane_says(s, LOOK_LATE_NOTE)
        shown = _pane_text(s)
        text = _trace_text(trace)
        screen = _screen(s)
        standin.release()
    assert GIT_NOT_STARTED not in shown, "the pane gives a second reason for a command whose check ran out of time:\n" + shown
    assert not (ws / "ran.txt").exists(), "the command ran although its check did not answer in time"
    assert LOOK_LATE_RESULT in text, "the model was not told why the command was not started:\n" + text[-600:]
    assert "[AI] cancelled" not in screen, "the limit ended the task; only Esc does:\n" + screen
    assert "agent tool timed out" not in text, text[-600:]


# @scenario SC-ai-capture-wait-9b
def test_the_limit_in_the_check_before_a_commit_refuses_the_commit_and_moves_no_ref(tmp_path):
    """An index the editor cannot read itself (SHA-256), and git held at the question before the commit line
    past the tool limit: the commit line is refused, the pane says it was not committed, no ref moved, and the
    review's plan is ended as for a build that failed.  The row does not wait for the review to be read again:
    that read runs under the same 3 s tool limit and is slow under a sanitizer on a loaded host."""
    ws = tmp_path / "ws"
    _sha_repo(ws)
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT, more=gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LIMIT_S))
    standin.hold_family(gui_owner.LOOK_BEFORE_BOX)  # the check before the commit line, armed before the editor starts
    before = _head(ws, tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        asked = _index_questions(trace)
        s.key("c", delay=1.2)
        s.key("msg", delay=0.4)
        s.key("\r", delay=0.5)
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the check before the commit"), _trace_text(trace)[-400:]
        _pane_says(s, LOOK_LATE_NOTE)
        _wait_words(s, "[AI] not committed (the pane says why)", what="the line in Messages")
        text = _trace_text(trace)
        standin.release()
    assert _head(ws, tmp_path) == before, "a commit was made although its check did not answer in time:\n" + text[-600:]


# @scenario SC-ai-capture-wait-11-look
def test_sigterm_with_the_check_before_a_command_held_ends_the_editor_and_leaves_no_git(tmp_path):
    """SIGTERM while the check of the index before a command waits for a held git: the editor ends within the
    usual bound, the held git goes with it and the command never starts.

    A guard, as 11-launch is: the end pipe's callback ends every child inside any wait that serves the loop, so
    it is red only when the end is held off while a wait is up and the wait owner's own end check is removed."""
    ws, env, trace, standin = _look_before_held(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: _index_questions(trace) >= 1, 60, what="the check before the command"), _trace_text(trace)[-400:]
        _wait_words(s, LOOK_BEFORE_WORDS, what="the box of the check before the command")
        held_pid = gui_owner.family_started(trace, gui_owner.LOOK_BEFORE_BOX, 30)
        s.proc.send_signal(15)
        assert s.ended_within(END_S), "the editor outlived SIGTERM while the check before the command was held"
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to go with the editor")
        standin.release()
    assert not (ws / "ran.txt").exists(), "the command ran while the editor ended"


WRITE_FACTS_WORDS = "checking what git reads and runs"
WRITE_FACTS_OPEN = gui_owner.box_open_line(gui_owner.WRITE_FACTS_BOX)
WRITE_BOX_OPEN = "box diff-box open"            # the editor's line: the approval box of a write is on the screen
WRITE_BOX_SETTLED = gui_owner.box_settled("diff-box")   # the editor's line: that box reads keys
WRITE_FACTS_COULD_NOT ="gitfacts for the edit tool: git could not be asked"
WRITE_FACTS_GIVEN_UP = "was stopped: every write there asks you until this task ends."   # the pane's line after Esc in that box


# @scenario SC-ai-capture-wait-12w
def test_esc_in_the_box_of_the_question_a_write_asks_git_stops_it_and_keeps_nothing(tmp_path):
    """The agent's write asks git what it reads and runs in the repository (a hook, a config file).  With the
    family of that question held the box says so after the quiet second, Esc stops it, nothing is kept for the
    next write and the held git is gone.  Without a level around these questions every session that writes
    would fail the driver's check of waits that belong to no family (row 17)."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    turns = "@@TURN@@".join(["TOOL write_file out.txt\nhello\n@@END", "DONE wrote"])
    env, trace = _env(tmp_path, standin, RUN_EDIT, more={"XWPE_AI_MOCK_REPLY": turns,
                                                          **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_REPLY_MS)})
    standin.hold_family(gui_owner.WRITE_FACTS_BOX)  # the write's question to git, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "stream start backend=mock" in _trace_text(trace), 60, what="the first request, after the checkpoint"), \
            _trace_text(trace)[-400:]
        assert wait_until(s, lambda: "agent tool=write_file" in _trace_text(trace), 60, what="the write"), _trace_text(trace)[-400:]
        _wait_words(s, WRITE_FACTS_WORDS, what="the box of the write's question to git")
        held_pid = gui_owner.family_started(trace, gui_owner.WRITE_FACTS_BOX, 30)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        assert wait_until(s, lambda: WRITE_FACTS_COULD_NOT in _trace_text(trace), GONE_S, what="the question to be given up"), \
            _trace_text(trace)[-400:]
        assert wait_until(s, lambda: WRITE_BOX_OPEN in _trace_text(trace), 30, what="the write's own approval box"), \
            _trace_text(trace)[-600:]                # git is still held: a second question would have opened its box again by now
        before_box = _trace_text(trace).split(WRITE_BOX_OPEN)[0]
        standin.release()
    assert before_box.count(WRITE_FACTS_OPEN) == 1, "one Esc did not end the write's questions to git:\n" + before_box[-600:]


# @scenario SC-ai-capture-wait-12w-twice
def test_one_esc_in_the_write_facts_box_ends_the_git_questions_of_the_writes_that_follow(tmp_path):
    """Esc stops the question a write asks git; the user answers that write's own box; the model's next write
    in the same repository, with git still held, goes straight to its own box: the stopped question is not
    asked again (the box "checking what git reads and runs" opened once for the whole run).  Mutation: the
    answerer without its memory of the stop (ws_ask_git_about_write) asks again and the second write waits
    in a second facts box."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    turns = "@@TURN@@".join(["TOOL write_file out.txt\nhello\n@@END", "TOOL write_file out2.txt\nhello\n@@END", "DONE wrote"])
    env, trace = _env(tmp_path, standin, RUN_EDIT, more={"XWPE_AI_MOCK_REPLY": turns,
                                                          **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_REPLY_MS)})
    standin.hold_family(gui_owner.WRITE_FACTS_BOX)  # the writes' question to git, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "stream start backend=mock" in _trace_text(trace), 60, what="the first request, after the checkpoint"), \
            _trace_text(trace)[-400:]
        _wait_words(s, WRITE_FACTS_WORDS, what="the box of the first write's question to git")
        held_pid = gui_owner.family_started(trace, gui_owner.WRITE_FACTS_BOX, 30)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        wait_box_keys(s, trace, WRITE_BOX_SETTLED, 30)
        s.key("n", delay=0.8)
        wait_box_keys(s, trace, WRITE_BOX_SETTLED, 60, count=2)   # git is still held: a second question would hold the box back
        text = _trace_text(trace)
        s.key("n", delay=0.8)
        standin.release()
    assert text.count(WRITE_FACTS_OPEN) == 1, "the stopped question was asked again:\n" + text[-800:]


# @scenario SC-ai-capture-wait-12w-next-run
def test_an_esc_in_the_write_facts_box_does_not_reach_the_next_run_under_ask(tmp_path):
    """Under ask a run takes no checkpoint.  Esc stops the question the first run's write asks git; the run
    ends; the next task's write in the same repository asks git again (its box "checking what git reads and
    runs" opens a second time): one Esc ends the questions of its own run, never of a later task.  Red when
    the memory of the stop lives until a checkpoint only an edits or auto run takes."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = GitStandin(tmp_path)
    turns = "@@TURN@@".join(["TOOL write_file out.txt\nhello\n@@END", "DONE wrote",
                             "TOOL write_file out2.txt\nhello\n@@END", "DONE wrote"])
    env, trace = _env(tmp_path, standin, RUN_EDIT, more={"XWPE_AI_MOCK_REPLY": turns, "XWPE_AI_POLICY": "ask",
                                                          **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_REPLY_MS)})
    standin.hold_family(gui_owner.WRITE_FACTS_BOX)  # both runs' questions to git, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "stream start backend=mock" in _trace_text(trace), 60, what="the first request"), \
            _trace_text(trace)[-400:]
        _wait_words(s, WRITE_FACTS_WORDS, what="the box of the first run's question to git")
        held_pid = gui_owner.family_started(trace, gui_owner.WRITE_FACTS_BOX, 30)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        wait_box_keys(s, trace, WRITE_BOX_SETTLED, 30)
        s.key("n", delay=0.8)
        assert wait_until(s, lambda: "agent end reason=" in _trace_text(trace), 60, what="the first run's end"), \
            _trace_text(trace)[-600:]
        _pane_says(s, WRITE_FACTS_GIVEN_UP)
        streams =_trace_text(trace).count("stream start backend=mock")
        _launch(s)
        assert wait_until(s, lambda: _trace_text(trace).count("stream start backend=mock") > streams, 60,
                          what="the second run's request"), _trace_text(trace)[-400:]
        assert wait_until(s, lambda: _trace_text(trace).count(WRITE_FACTS_OPEN) >= 2 or
                          _trace_text(trace).count(WRITE_BOX_SETTLED) >= 2, 60, what="the second run's write"), \
            _trace_text(trace)[-600:]
        text = _trace_text(trace)
        standin.release()
    assert text.count(WRITE_FACTS_OPEN) == 2, "the second task did not ask git about its write:\n" + text[-800:]


LOOK_REPLAY_WORDS ="checking what an earlier session left"
LOOK_REPLAY_KEPT = "the check of what an earlier session left did not finish; it runs when the editor next starts."
LOOK_REPLAY_RAN = "Its check ran now"
LOOK_NOT_CHECKED = "they were not checked"      # the watch's line for an index git could not list: after Esc, the kept note says it all


# @scenario SC-ai-capture-wait-12r
def test_esc_in_the_box_of_the_check_of_an_earlier_editors_record_keeps_the_record_and_says_so(tmp_path):
    """An editor ended in the look after a command and left its record.  The next editor checks that record
    when the assistant is first opened; git is held, the box says what is being checked, Esc stops the check:
    the record stays in the state folder and the editor says that it does."""
    ws, env, trace, standin, fifo = _look_after_held(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved"), _trace_text(trace)[-400:]
        reader = _command_at_its_read(s, fifo)
        asked = _index_questions(trace)
        _release_command(reader)
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the look's git"), _trace_text(trace)[-400:]
        s.proc.send_signal(15)
        assert s.ended_within(END_S), "the editor outlived SIGTERM while the look was held"
        standin.release()
    assert _watch_records(tmp_path), "the first editor left no record"
    asked = _index_questions(trace)                 # the second editor writes the trace the stand-in reads, so the row counts on from here
    env2 = {**env, "XWPE_UI_TRACE": str(tmp_path / "ui2.trace")}
    os.unlink(fifo)
    os.mkfifo(fifo)
    standin.hold_family(gui_owner.LOOK_REPLAY_BOX)  # the check of the earlier session's record, armed before the editor starts
    with WpeSession(str(ws), ORIG, env_extra=env2, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")                                  # no task and no Enter: they would be kept under the box and start a run
        assert wait_until(s, lambda: _index_questions(trace) > asked, 60, what="the check of the record"), _trace_text(trace)[-400:]
        _wait_words(s, LOOK_REPLAY_WORDS, what="the box of the check of an earlier session's record")
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: LOOK_REPLAY_KEPT in _trace_text(trace), 30, what="the note that the check is kept"), \
            _trace_text(trace)[-600:]
        s.key(ESC, delay=0.8)                       # the prompt of the launch still covers the pane: cancel it to read what the check said
        _pane_says(s, LOOK_REPLAY_KEPT)
        shown = _pane_text(s)
        records = _watch_records(tmp_path)
        standin.release()
    assert records, "the record was removed although its check did not finish"
    assert LOOK_REPLAY_RAN not in shown, "the pane says the earlier session's check ran, after Esc stopped it:\n" + shown
    assert LOOK_NOT_CHECKED not in shown, "the pane says the index could not be read after Esc, as if the check had run:\n" + shown


MENU_ROWS = 12                      # the rows of the File menu's drop-down, from the top of the screen
MENU_COLS = 30


def _menu_cells(s):
    """The cells the open File menu covers: its rows, its columns."""
    return [r[:MENU_COLS] for r in _screen(s).splitlines()[:MENU_ROWS]]


# @scenario SC-ai-capture-wait-19
def test_a_menu_open_while_the_check_after_a_command_is_held_is_whole_after_the_box_closes(tmp_path):
    """The File menu is open when a command ends and the check of what it left is held past the quiet second:
    the box is drawn over the menu and removed again by the owner of the screen, so the trace has no
    `paint stray under` line and the menu's cells are the ones they were."""
    ws, env, trace, standin, fifo = _look_after_held(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved"), _trace_text(trace)[-400:]
        reader = _command_at_its_read(s, fifo)      # the command is running: the check before it is over
        s.key(ALT.FILE, delay=0.6)
        menu = _menu_cells(s)
        asked = _index_questions(trace)
        _release_command(reader)
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the check's git"), _trace_text(trace)[-400:]
        _wait_words(s, LOOK_AFTER_WORDS, what="the box over the menu")
        standin.release()
        assert wait_until(s, lambda: LOOK_AFTER_WORDS not in " ".join(_screen(s).split()), 30, what="the box to close"), _screen(s)
        after = _menu_cells(s)
    assert not _ui(tmp_path, "paint stray"), _ui(tmp_path, "paint stray")
    assert after == menu, "the menu was left changed by the box:\n" + "\n".join(menu) + "\n--\n" + "\n".join(after)


# @scenario SC-ai-capture-wait-17
def test_the_driver_judges_a_trace_that_says_a_wait_had_no_scope_or_a_step_ran_under_one(tmp_path):
    """The driver reads the editor's traces when it ends the editor and fails the row on `kept wait outside a
    scope`, `task step under a kept wait` or `keys hold left open`; a clean trace passes.  The row that guards
    the editor's side is every other row of this file: take the scope away from a wait and the row of that
    wait fails at its close."""
    import types

    def judged(ai_text, ui_text):
        ai, ui = tmp_path / "ai.trace", tmp_path / "ui.trace"
        ai.write_text(ai_text)
        ui.write_text(ui_text)
        fake = types.SimpleNamespace(env={"XWPE_AI_TRACE": str(ai), "XWPE_UI_TRACE": str(ui)}, label="row",
                                     trace_starts={"XWPE_AI_TRACE": 0, "XWPE_UI_TRACE": 0})
        return gui_owner.OwnedProcess.trace_fault_error(fake)

    assert judged("agent done\n", "keys hold x\n") is None
    assert isinstance(judged("kept wait outside a scope\n", ""), gui_owner.WaitOutsideScope)
    assert isinstance(judged("task step under a kept wait\n", ""), gui_owner.TaskStepUnderWait)
    assert isinstance(judged("", "keys hold left open\n"), gui_owner.KeysHoldLeftOpen)
