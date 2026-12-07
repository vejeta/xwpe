"""The assistant's own git commands are waited for on the loop, one family at a time.

A review round, a revert, a commit and the check of what a command left each run several gits.  The
editor waits for them in one place that serves the loop, says after a second what it is waiting for, and
lets Esc stop the whole family; a stretch that must not be cut (the end of a commit) holds Esc off.  What
was typed before the box is kept and given back after it.

A slow git is a stand-in first on PATH, beside the workspace, that waits while a file of the row's exists
and otherwise runs the real git; the row decides when it is held and when it is let go, so no row waits
for a clock.  Starts are counted from the editor's own trace (`agent tool pid=`).
"""
import os
import shutil
import stat
import subprocess

import pytest
from host_tools import needs
import gui_owner
from wpe_driver import WpeSession, ALT, wait_until
from test_ai_changeset import _ai_build, _trace_text, _wait_review_settled, _messages_rows, ORIG
from test_ai_contain_git_escapes import _repo, _host
from test_ai_contain_round11 import IDENT_ENV
from test_ai_contain_round13 import _head

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git", "fact:namespaces"),
]

ESC = "\033"
RUN_EDIT = "printf 'int x;\\n' > t.c && echo ok"
RUN_TWO = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"
PID = "agent tool pid="
APPROVED = "agent auto-approve"      # the run's command is about to start; the checkpoint's gits are over
GONE_S = 6
END_S = 10
LATE_REPLY_MS = 4000          # the last turn of the run comes this late, so the row can hold git before the review


class Standin:
    """A git that waits while the row holds it, and otherwise is the real one.

    The script is never rewritten after the editor starts (the editor judges the program it pinned at every
    start).  It lives in a folder beside the workspace that the sandbox is shown.  The hold is a fifo the row
    keeps open for writing: a stand-in that starts blocks reading it, and is let go when the row removes the
    fifo and closes its end.  `match` names one git subcommand to hold on; empty holds every git."""

    SCRIPT = ("#!/bin/sh\n"
              "if [ -p %(fifo)s ]; then\n"
              "  m=$(cat %(match)s 2>/dev/null)\n"
              "  if [ -z \"$m\" ]; then read held < %(fifo)s; else\n"
              "    for a in \"$@\"; do if [ \"$a\" = \"$m\" ]; then read held < %(fifo)s; break; fi; done\n"
              "  fi\n"
              "fi\n"
              "exec %(real)s \"$@\"\n")

    def __init__(self, tmp_path):
        self.dir = tmp_path.parent / (tmp_path.name + ".gbin")
        self.dir.mkdir()
        self.fifo = self.dir / "hold"
        self.match = self.dir / "match"
        self.match.write_text("")
        prog = self.dir / "git"
        prog.write_text(self.SCRIPT % {"fifo": self.fifo, "match": self.match, "real": shutil.which("git")})
        prog.chmod(0o755)
        self.writer = None

    def env(self):
        return {"PATH": str(self.dir) + ":" + os.environ.get("PATH", ""), "XWPE_AI_CONTAIN_READ": str(self.dir)}

    def hold(self, match=""):
        """Hold the gits that come from now (only those of subcommand @match when given)."""
        self.match.write_text(match)
        os.mkfifo(self.fifo)
        self.writer = os.open(self.fifo, os.O_RDWR)

    def release(self):
        if self.writer is None:
            return
        os.unlink(self.fifo)
        os.close(self.writer)
        self.writer = None


def _starts(trace):
    return [l.split("=", 1)[1].strip() for l in _trace_text(trace).splitlines() if l.startswith(PID)]


def _env(tmp_path, standin, command, more=None, late=False):
    """The editor's environment.  With @late the model's replies come LATE_REPLY_MS late, so a row can hold
    git between the run's command and the review."""
    trace = tmp_path / "trace.txt"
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


class Held:
    """A session whose review round is held: the run's last turn comes late, git is held when the run's
    command is done, so the round's first git is the one held.  `self.n0` is the number of starts before it."""

    def __init__(self, tmp_path, command=RUN_EDIT, repo=_repo, more=None):
        self.tmp_path = tmp_path
        self.ws = tmp_path / "ws"
        repo(self.ws)
        self.standin = Standin(tmp_path)
        self.env, self.trace = _env(tmp_path, self.standin, command, more, late=True)
        self.s = None

    def __enter__(self):
        self.s = WpeSession(str(self.ws), ORIG, env_extra=self.env, cols=160, rows=40).__enter__()
        _launch(self.s)
        assert wait_until(self.s, lambda: APPROVED in _trace_text(self.trace), 60, what="the run's command to start"), \
            _trace_text(self.trace)[-500:]
        before = len(_starts(self.trace))
        assert wait_until(self.s, lambda: len(_starts(self.trace)) > before, 30, what="the run's command to be started"), \
            _trace_text(self.trace)[-500:]
        self.n0 = len(_starts(self.trace))          # the run's command is not a git: the next start is the round's
        self.standin.hold()
        return self

    def round_started(self):
        """Wait until the held git of the review round has started."""
        assert wait_until(self.s, lambda: len(_starts(self.trace)) > self.n0, 60, what="the round's first git"), \
            _trace_text(self.trace)[-500:]

    def __exit__(self, *exc):
        self.standin.release()
        return self.s.__exit__(*exc)


# @scenario SC-ai-capture-wait-3
def test_the_box_waits_for_its_quiet_second_and_nothing_is_held_before_it(tmp_path):
    """The round's first git is held: right after it started the screen says nothing and the owner has held
    no key (what is typed stays in the display for whoever reads next); after the second the box is there."""
    with Held(tmp_path) as h:
        h.round_started()
        early = " ".join(_screen(h.s).split())
        assert "reading the changes" not in early, "the box was drawn before the quiet second:\n" + early
        assert not _ui(tmp_path, "keys hold round-wait"), _ui(tmp_path, "keys")
        _wait_words(h.s, "reading the changes", what="the box after the quiet second")
        h.standin.release()


# @scenario SC-ai-capture-wait-7
def test_esc_in_a_review_rounds_wait_stops_the_round(tmp_path):
    """The review's first git is held: after a second the box says what it waits for, one Esc stops the
    round, and not one more git is started."""
    with Held(tmp_path) as h:
        h.round_started()
        held_pid = int(_starts(h.trace)[h.n0])
        _wait_words(h.s, "reading the changes", what="the round's box")
        h.s.key(ESC, delay=0.8)
        assert wait_until(h.s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped"), \
            "Esc did not stop the held git (pid %d)" % held_pid
        assert wait_until(h.s, lambda: "changeset round wait ignored=" in _trace_text(h.trace), GONE_S,
                          what="the box to close")
        assert len(_starts(h.trace)) == h.n0 + 1, "git was started after Esc:\n" + _trace_text(h.trace)[-600:]
        assert "reading the changes" not in " ".join(_screen(h.s).split())
        h.standin.release()


# @scenario SC-ai-capture-wait-3w
def test_keys_typed_before_a_rounds_box_are_kept_and_one_typed_while_it_is_up_is_not(tmp_path):
    """abc typed while the round waits in its quiet second are held when the box opens and given back after
    it: the review's question that comes next drops them as type-ahead and counts exactly three (x, typed
    while the box was up, never arrives).  The round is not stopped."""
    with Held(tmp_path) as h:
        h.round_started()
        h.s.burst("a", "b", "c", delay=0.1)
        _wait_words(h.s, "reading the changes", what="the round's box")
        h.s.key("x", delay=0.6)
        h.standin.release()
        _wait_review_settled(h.s, h.trace)
        h.s.key("a", delay=0.8)
    holds = _ui(tmp_path, "keys hold round-wait")
    assert holds and "kept=3 refused=0 stop=0" in holds[0], _ui(tmp_path, "keys")
    # the box's own turn took the x (counted in "ignored" below), so nothing was left for the release to drop
    assert any("dropped=0 back=3" in l for l in _ui(tmp_path, "keys release round-wait")), _ui(tmp_path, "keys")
    assert "changeset round wait ignored=1" in _trace_text(tmp_path / "trace.txt"), "x was not counted as ignored"
    assert any(l.startswith("ask review dropped=3") for l in _ui(tmp_path, "ask review")), _ui(tmp_path, "ask")


# @scenario SC-ai-capture-wait-3w-esc
def test_an_esc_typed_before_a_rounds_box_stops_it_and_is_not_passed_on(tmp_path):
    """abc and an Esc typed before the box: Esc always means stop, so the round is stopped; the three other
    keys are kept and given back."""
    with Held(tmp_path) as h:
        h.round_started()
        h.s.burst("a", "b", "c", ESC, delay=0.1)
        assert wait_until(h.s, lambda: _ui(tmp_path, "keys hold round-wait"), 15, what="the box's hold")
        assert wait_until(h.s, lambda: "changeset round wait ignored=" in _trace_text(h.trace), GONE_S,
                          what="the round to be stopped")
        h.standin.release()
    holds = _ui(tmp_path, "keys hold round-wait")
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
    standin = Standin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_TWO)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "changeset n=" in _trace_text(trace), 60, what="the review")
        _wait_review_settled(s, trace)
        n0 = len(_starts(trace))
        standin.hold()
        s.key("r", delay=0.5)
        assert wait_until(s, lambda: len(_starts(trace)) > n0, 30, what="the revert's first git")
        held_pid = int(_starts(trace)[n0])
        _wait_words(s, "reverting", what="the revert's box")
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        standin.release()                  # the review is read again, with git free
        assert wait_until(s, lambda: _trace_text(trace).count("changeset n=") >= 2, 30, what="the review again")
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
    standin = Standin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    before = _head(ws, tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "changeset n=" in _trace_text(trace), 60, what="the review")
        _wait_review_settled(s, trace)
        standin.hold("commit-tree")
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
        h.round_started()
        held_pid = int(_starts(h.trace)[h.n0])
        h.s.proc.send_signal(15)
        assert h.s.ended_within(END_S), "the editor outlived SIGTERM while the review's git was held"
        assert wait_until(h.s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to go with the editor")


# @scenario SC-ai-capture-wait-11-commit
def test_sigterm_with_git_held_in_the_commit_ends_the_editor(tmp_path):
    """SIGTERM while the commit's steps wait: the editor ends within the usual bound."""
    ws = tmp_path / "ws"
    _repo(ws)
    standin = Standin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "changeset n=" in _trace_text(trace), 60, what="the review")
        _wait_review_settled(s, trace)
        standin.hold()
        s.key("c", delay=1.2)
        s.key("msg", delay=0.4)
        s.key("\r", delay=0.5)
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
    standin = Standin(tmp_path)
    env, trace = _env(tmp_path, standin, RUN_EDIT)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        assert wait_until(s, lambda: "changeset n=" in _trace_text(trace), 60, what="the review")
        _wait_review_settled(s, trace)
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
        assert wait_until(h.s, lambda: "changeset round wait relaid" in _trace_text(h.trace), GONE_S,
                          what="the box to be laid out again")
        _wait_words(h.s, "reading the changes", what="the box at the new size")
        h.standin.release()


