"""The stand-in git holds a family the editor names, and a row reads where the editor is from its trace.

The editor writes `agent tool start n=K family=F` at the last point before it forks a command the
assistant starts, and `agent tool pid=P n=K` when it ran (tests/gui_owner.py reads them).  The stand-in
(tests/git_standin.py) holds only the starts of the family a row names, so a hold can be armed before the
editor starts and no row waits for "the right moment".

The first rows need no editor: they feed the owner's readers and the stand-in script written traces.  The
last ones run the real editor and prove what a written trace cannot: that the stand-in reads the file the
editor appends to from inside the sandbox, and that a start made inside another start (the look before a
command runs a git of its own) is paired with its own family.
"""
import os
import subprocess

import pytest

import gui_owner
import procinfo
from git_standin import GitStandin, HoldOnAnotherStart
from gui_owner import (ROUND_BOX, CHECKPOINT_BOX, LOOK_BEFORE_BOX, UNSCOPED_FAMILY, OwnerTimeout,
                       StartLinesUnpaired, family_started, family_starts, first_start_after,
                       starts_after, tool_starts)
from host_tools import needs
from build_config import requires
from wpe_driver import WpeSession, wait_until, wait_box_keys

pytestmark = [needs("git")]

HOLD_ARGS = ["--version"]            # a git that answers at once, so a hold is the only reason it waits
REAL_ANSWER = "git version"
DEADLINE_S = 20


def _write_trace(tmp_path, *lines):
    path = tmp_path / "written.trace"
    path.write_text("".join(line + "\n" for line in lines))
    return path


_start = gui_owner.start_line
_pid = gui_owner.pid_line


# @scenario SC-ai-capture-wait-start-lines
def test_tool_starts_pairs_each_pid_line_with_the_family_line_of_its_serial(tmp_path):
    """Two starts, the second made inside the first's look: the lines are nested (start, start, pid, pid) and
    each pid still gets the family of its own start."""
    path = _write_trace(tmp_path, _start(1, "round-wait"), _start(2, "look-before"), _pid(20, 2), _pid(10, 1))
    starts = tool_starts(path)
    assert [(s.serial, s.family, s.pid) for s in starts] == [(1, "round-wait", 10), (2, "look-before", 20)]
    assert family_starts(path, ROUND_BOX) == [10]
    assert family_starts(path, LOOK_BEFORE_BOX) == [20]


# @scenario SC-ai-capture-wait-start-lines
def test_a_start_with_no_pid_line_did_not_run(tmp_path):
    """A start whose fork failed has its family line and no pid line: it is a start that never ran, not an
    error, and the next start pairs with its own pid."""
    path = _write_trace(tmp_path, _start(1, "checkpoint-wait"), _start(2, "round-wait"), _pid(7, 2))
    starts = tool_starts(path)
    assert [(s.serial, s.pid) for s in starts] == [(1, None), (2, 7)]
    assert family_starts(path, CHECKPOINT_BOX) == []


# @scenario SC-ai-capture-wait-start-lines
def test_a_pid_line_with_no_start_line_is_named_and_never_guessed(tmp_path):
    """A pid line whose serial no start line owns is a trace that does not pair: the owner raises and names
    the line, so no row says which start is which from lines that do not agree."""
    path = _write_trace(tmp_path, _start(1, "round-wait"), _pid(10, 1), _pid(11, 2))
    with pytest.raises(StartLinesUnpaired) as caught:
        tool_starts(path)
    assert "n=2" in str(caught.value), str(caught.value)


# @scenario SC-ai-capture-wait-start-lines
def test_a_serial_said_twice_is_named(tmp_path):
    """Two start lines with one serial cannot both own a pid line: the owner raises instead of choosing."""
    path = _write_trace(tmp_path, _start(1, "round-wait"), _start(1, "look-before"))
    with pytest.raises(StartLinesUnpaired):
        tool_starts(path)


# @scenario SC-ai-capture-wait-start-lines
def test_a_commands_end_is_not_the_end_of_a_look_made_inside_it(tmp_path):
    """The looks before and after a command write end lines of their own: the command's end is the one that no later
    start took, and there is none while its look is still going on."""
    def done(status):
        return "agent tool done status=%d timed_out=0 most_reads=0 at_ms=5" % status
    lines = [_start(1, "look-before"), _pid(5, 1), done(1), _start(2, UNSCOPED_FAMILY), _pid(6, 2),
             _start(3, "look-after"), _start(4, "look-after"), _pid(8, 4), done(2)]        # start 3 never ran
    assert gui_owner.command_end(_write_trace(tmp_path, *lines)) is None
    path = _write_trace(tmp_path, *lines, done(3), _start(5, "history-wait"), _pid(9, 5), done(4))
    assert gui_owner.command_end(path).status == 3
    assert gui_owner.command_end(path, nth=2) is None


# @scenario SC-ai-capture-wait-start-lines
def test_starts_after_a_pid_and_the_first_start_after_a_line(tmp_path):
    """What a row asks after it stopped a git ("nothing was started after Esc") and after a line of the
    editor's ("the first start after the box opened")."""
    path = _write_trace(tmp_path, _start(1, "checkpoint-wait"), _pid(5, 1), "box open",
                        _start(2, "round-wait"), _pid(6, 2), _start(3, "round-wait"), _pid(8, 3))
    assert [s.pid for s in starts_after(path, 5)] == [6, 8]
    assert starts_after(path, 8) == []
    assert first_start_after(path, "box open").pid == 6
    assert first_start_after(path, "no such line") is None
    with pytest.raises(ValueError):
        starts_after(path, 99)


# @scenario SC-ai-capture-wait-start-lines
def test_family_started_fails_at_its_deadline_with_the_tail_of_the_trace(tmp_path):
    """The start of a family that never came ends the wait at its deadline and says what the trace held."""
    path = _write_trace(tmp_path, _start(1, "checkpoint-wait"), _pid(5, 1))
    assert family_started(path, CHECKPOINT_BOX, 1) == 5
    with pytest.raises(OwnerTimeout) as caught:
        family_started(path, ROUND_BOX, 0.2)
    assert "round-wait" in str(caught.value) and "checkpoint-wait" in str(caught.value), str(caught.value)


def _owned(argv, stdio=gui_owner.PIPES_MERGED, text=True):
    """Start @argv through the owner, its output (stderr too) on a pipe, and
    return the process: the row's end finds it ended, or ends it."""
    owner = gui_owner.current()
    home = owner.tool_home()
    return owner.launch(argv, gui_owner.tool_env(), home, home, "tool",
                        os.path.basename(argv[0]), stdio=stdio, text=text).proc


def _run_standin(standin, *args):
    """Start the stand-in git with @args, its output on a pipe."""
    return _owned([str(standin.dir / "git"), *args])


def _answers(proc):
    """The output of @proc once it ended, or fail when it does not end within the deadline."""
    try:
        out, _ = proc.communicate(timeout=gui_owner.scaled(DEADLINE_S))
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.communicate()
        pytest.fail("the stand-in held a git that was not of the held family")
    return out


def _armed(tmp_path, family, last_family, match=""):
    """A stand-in holding @family whose trace says the last start was of @last_family."""
    standin = GitStandin(tmp_path)
    standin.trace_path.write_text("%s\n" % _start(1, last_family))
    standin.hold_family(family, match)
    return standin


# @scenario SC-ai-capture-wait-start-lines
@needs("fact:file-holders")
def test_the_stand_in_holds_the_family_it_is_told_and_lets_go_on_release(tmp_path):
    """A git whose last start line names the held family waits (the held process is found by what it holds
    open, no sleep), and runs the real git once the row releases."""
    standin = _armed(tmp_path, ROUND_BOX, ROUND_BOX.hold)
    proc = _run_standin(standin, *HOLD_ARGS)
    try:
        gui_owner.wait_for(standin.held_pids, "the stand-in to wait on the hold", DEADLINE_S)
        assert proc.poll() is None, "the git ended although its family is held"
    finally:
        standin.release()
    assert REAL_ANSWER in _answers(proc)


# @scenario SC-ai-capture-wait-start-lines
def test_a_held_git_is_found_where_no_table_says_who_holds_the_fifo(tmp_path, monkeypatch):
    """A system with no /proc, whose lsof names no holder of a fifo (macOS): the stand-in's own word finds the git
    that waits, under the start the row meant, and a git that was ended is held no more."""
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    monkeypatch.setattr(procinfo, "holders_of", lambda path: [])
    standin = _armed(tmp_path, ROUND_BOX, ROUND_BOX.hold)
    proc = _run_standin(standin, *HOLD_ARGS)
    try:
        gui_owner.wait_for(standin.held_pids, "the stand-in to wait on the hold", DEADLINE_S)
        assert standin.held_pids() == [proc.pid]
        proc.kill()
        proc.wait()
        assert standin.held_pids() == []
    finally:
        standin.release()
        proc.communicate()


# @scenario SC-ai-capture-wait-start-lines
@needs("fact:file-holders")
def test_the_stand_in_does_not_hold_another_family(tmp_path):
    """The checkpoint's git is not the round's: with the round held, a git whose last start line names the
    checkpoint runs at once."""
    standin = _armed(tmp_path, ROUND_BOX, CHECKPOINT_BOX.hold)
    try:
        assert REAL_ANSWER in _answers(_run_standin(standin, *HOLD_ARGS))
        assert standin.held_pids() == []
    finally:
        standin.release()


# @scenario SC-ai-capture-wait-start-lines
@needs("fact:file-holders")
def test_the_stand_in_reads_the_last_start_line_and_a_match_inside_the_family(tmp_path):
    """The last start line decides (an older start of the held family does not), and a match holds only the
    git that has that argument."""
    standin = _armed(tmp_path, ROUND_BOX, ROUND_BOX.hold, match="--exec-path")
    standin.trace_path.write_text("%s\n%s\n" % (_start(1, ROUND_BOX.hold), _start(2, CHECKPOINT_BOX.hold)))
    try:
        assert REAL_ANSWER in _answers(_run_standin(standin, *HOLD_ARGS)), "an older start line held the git"
        standin.trace_path.write_text("%s\n" % _start(3, ROUND_BOX.hold))
        assert REAL_ANSWER in _answers(_run_standin(standin, *HOLD_ARGS)), "the match did not narrow the hold"
        proc = _run_standin(standin, "--exec-path")
        gui_owner.wait_for(standin.held_pids, "the matching git to wait", DEADLINE_S)
    finally:
        standin.release()
    assert _answers(proc).strip(), "the matching git did not run after the release"


# @scenario SC-ai-capture-wait-start-lines
@needs("fact:file-holders")
def test_a_held_git_that_is_not_under_the_start_the_row_meant_is_named(tmp_path):
    """The check of a hold: the git that waits must descend from the leader the editor said it started.  One
    that does not (the stand-in read the line of another start) is a named failure, not a wrong pass."""
    standin = _armed(tmp_path, ROUND_BOX, ROUND_BOX.hold)
    leader = _owned(["/bin/sh", "-c", "%s --version; true" % (standin.dir / "git")])
    other = _owned(["cat"], text=False)
    try:
        gui_owner.wait_for(standin.held_pids, "the stand-in to wait on the hold", DEADLINE_S)
        standin.assert_held_under(leader.pid)
        with pytest.raises(HoldOnAnotherStart):
            standin.assert_held_under(other.pid)
    finally:
        standin.release()
        other.communicate(b"")
        leader.communicate()


# @scenario SC-ai-capture-wait-start-lines
@needs("fact:file-holders")
def test_no_git_held_is_named_when_the_row_asks_who_holds(tmp_path):
    standin = _armed(tmp_path, ROUND_BOX, CHECKPOINT_BOX.hold)
    try:
        with pytest.raises(HoldOnAnotherStart):
            standin.assert_held_under(os.getpid())
    finally:
        standin.release()


# ---- the real editor ---------------------------------------------------------------------------------

def _session(tmp_path, command, repo, more=None):
    """(env, trace, standin, ws) of a session whose assistant runs @command in the repository @repo makes."""
    from test_ai_capture_wait import _env
    ws = tmp_path / "ws"
    repo(ws)
    standin = GitStandin(tmp_path)
    env, _unused = _env(tmp_path, standin, command, more)
    return env, standin.trace_path, standin, ws


def _lines(trace):
    return gui_owner.trace_text(trace).splitlines()


def _nested_free(trace):
    """(the starts of @trace, those whose pid line is not the very next line): a start made between a start
    line and its fork breaks the adjacency."""
    starts = tool_starts(trace)
    return starts, [s for s in starts if s.pid is not None and s.pid_at != s.at + 1]


@requires("enable-ai")
@needs("fact:namespaces")
# @scenario SC-ai-capture-wait-start-lines-round
def test_a_review_rounds_gits_say_round_wait_and_each_pid_line_follows_its_family_line(tmp_path):
    """A normal run: the checkpoint's gits, the assistant's command and the review's gits.  Every pid line is
    the line right after the family line of its start, the round's gits say the round's word, the checkpoint's
    say theirs, and the command nobody waits for says it belongs to no family."""
    from test_ai_capture_wait import RUN_EDIT, _launch
    from test_ai_changeset import ORIG
    from test_ai_contain_git_escapes import _repo
    env, trace, standin, ws = _session(tmp_path, RUN_EDIT, _repo)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
    starts, unpaired = _nested_free(trace)
    assert unpaired == [], "a start was made between a family line and its fork:\n" + "\n".join(_lines(trace)[-30:])
    assert family_starts(trace, ROUND_BOX), "no start said it belongs to the round:\n" + "\n".join(_lines(trace)[-30:])
    assert family_starts(trace, CHECKPOINT_BOX), "no start said it belongs to the checkpoint"
    assert family_starts(trace, UNSCOPED_FAMILY), "the command nobody waits for did not say so:\n" + "\n".join(_lines(trace)[-30:])
    assert all(s.pid is not None for s in starts)


@requires("enable-ai")
@needs("fact:namespaces")
# @scenario SC-ai-capture-wait-start-lines-hold
def test_the_stand_in_inside_the_sandbox_holds_the_rounds_first_git_and_not_the_checkpoints(tmp_path):
    """The hold of the round is armed before the editor starts.  The checkpoint's gits run (the editor went on
    to the run), the round's first git is held by the stand-in that the sandbox shows (it reads the trace the
    editor appends to), it is under the leader the editor named, and the round's box says what it waits for."""
    from test_ai_capture_wait import RUN_EDIT, _launch, _wait_words
    from test_ai_changeset import ORIG
    from test_ai_contain_git_escapes import _repo
    env, trace, standin, ws = _session(tmp_path, RUN_EDIT, _repo)
    standin.hold_family(ROUND_BOX)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        try:
            _launch(s)
            held = family_started(trace, ROUND_BOX, 60)
            gui_owner.wait_for(lambda: standin.held_under(held), "the round's git to wait on the hold", 30,
                               state_fn=lambda: "\n".join(_lines(trace)[-20:]))
            standin.assert_held_under(held)
            _wait_words(s, "reading the changes", what="the round's box")
            assert family_starts(trace, CHECKPOINT_BOX), "the checkpoint's gits did not run before the round"
            assert all(gui_owner.process_gone(p) for p in family_starts(trace, CHECKPOINT_BOX)), \
                "a checkpoint git is still alive: the hold took the wrong family"
        finally:
            standin.release()


@requires("enable-ai")
@needs("fact:namespaces")
# @scenario SC-ai-capture-wait-start-lines-nested
def test_a_start_made_inside_another_start_is_held_by_its_own_family_and_pairs(tmp_path):
    """A watched command in a SHA-256 repository: before the command starts, the editor's look asks git about
    the index (a start of its own, inside the command's start).  The look's git is held by its family and
    nothing else is: the command has not started, it starts when the row releases, and the lines read
    start, pid of the look and then start, pid of the command: no start between a family line and its fork."""
    from test_ai_capture_wait import (GIT_MARK, LOOK_UNLIMITED_S, _launch, _sha_repo, _wait_words,
                                      LOOK_BEFORE_WORDS)
    from test_ai_changeset import ORIG
    more = gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LOOK_UNLIMITED_S)
    env, trace, standin, ws = _session(tmp_path, GIT_MARK + "echo ok > ran.txt", _sha_repo, more)
    standin.hold_family(LOOK_BEFORE_BOX)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        try:
            _launch(s)
            held = family_started(trace, LOOK_BEFORE_BOX, 60)
            gui_owner.wait_for(lambda: standin.held_under(held), "the look's git to wait on the hold", 30,
                               state_fn=lambda: "\n".join(_lines(trace)[-20:]))
            standin.assert_held_under(held)
            _wait_words(s, LOOK_BEFORE_WORDS, what="the box of the check before the command")
            assert not (ws / "ran.txt").exists(), "the command ran while the check before it was held"
        finally:
            standin.release()
        assert wait_until(s, lambda: (ws / "ran.txt").exists(), 60, what="the command to run after the release"), \
            "\n".join(_lines(trace)[-20:])
        assert wait_until(s, lambda: UNSCOPED_FAMILY in family_text(trace), 30, what="the command's start"), \
            "\n".join(_lines(trace)[-20:])
    starts, unpaired = _nested_free(trace)
    assert unpaired == [], "a start was made between a family line and its fork:\n" + "\n".join(_lines(trace)[-30:])
    look = next(i for i, st in enumerate(starts) if st.family == LOOK_BEFORE_BOX.hold)
    command = next(i for i, st in enumerate(starts) if st.family == UNSCOPED_FAMILY and i > look)
    assert starts[look].pid_at < starts[command].at, "the command's start line came before the look's git ran"


def family_text(trace):
    """The families the trace's starts name, as one text, for a wait."""
    return " ".join(st.family for st in tool_starts(trace))
