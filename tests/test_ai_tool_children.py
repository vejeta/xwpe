"""The assistant's children run beside the editor, and end when they should.

An agent's tool command runs on the editor's loop: the editor takes keys
while it runs, Esc ends it with the task, and one that outlives AIToolTimeout
gets SIGTERM, then SIGKILL after the children's grace, so a command that
ignores SIGTERM still ends and nothing of it is left.  It used to run inside
a wait of its own, so the editor took no key, Esc included, until the command
was over or its bound and grace had passed.

The command-line backend reads its prompt from stdin.  The prompt used to be
written with a blocking loop, so the editor froze while `claude -p` was slow
to read it, and a write interrupted by a signal cut it short without a word.
It now goes through the editor's writer, and the end of file follows its
last byte.

The hosted engine is one of the editor's children too: the editor's own end
ends it, as it ends a debugger or a build.

Stand-ins only: the mock backend for the agent, a fake `claude` on PATH that
holds at the gate until the row lets it read, and a fake hosted engine that
ignores SIGTERM.  Every process a test starts is named by the PID file it
writes, and only that PID or its group is checked or ended.
"""
import os
import re
import signal
import time

from build_config import requires
import gui_owner
import procinfo
import program_gate
from wpe_driver import (WpeSession, ALT, WAIT_SCALE,
                        wait_command, wait_review_answerable, wait_screen, wait_trace, wait_until)

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
ESC = "\033"
TOOL_TIMEOUT_S = 2
CHILD_GRACE_S = 2              # the children's owner: SIGTERM, then SIGKILL after this
FROZEN_LIMIT_S = 1.5           # longer than this without the menu reads as a frozen editor
MENU_ROW = "Ask (chat)"        # a row of the Alt-A menu
MENU_WAIT_S = 12               # seconds the menu has to appear, idle machine
MENU_LOOK_S = 0.1              # how often the wait looks: the menu's time is measured
# The trace line of the pane's "timed out" report: the pane itself is halved
# by the end-of-run review and wraps the line, the trace does not.
TIMED_OUT_TRACE = "agent tool timed out:"
# Seconds on an idle machine: the owner's waits stretch what they are handed.
START_LIMIT_S = 8
GONE_LIMIT_S = CHILD_GRACE_S + 3
# The latest a child may be gone after its end began: the product's grace as
# it is, and only the slack stretched.  The owner's wait stretches the sum, so
# _gone_within holds the product's grace to this itself.
GONE_LATEST_S = CHILD_GRACE_S + 3 * WAIT_SCALE


# ---------------------------------------------------------------- helpers --

def _trace(path):
    return path.read_text() if path.exists() else ""


def _wait_trace(s, path, needle, limit):
    """True once the trace at @path holds @needle; @limit is the seconds the
    wait takes on an idle machine, which the owner stretches."""
    return wait_trace(s, str(path), needle, limit)


def _wait_file(s, path, limit):
    """True once the file at @path holds text; @limit as for _wait_trace."""
    def holds_text():
        return path.exists() and bool(path.read_text().strip())
    return wait_until(s, holds_text, limit, what="%s to hold text" % path.name)


HOST_STAND_IN_FILE = "host_stand_in.py"


def _host_engine(editor_pid):
    """The host PID and host group of the hosted stand-in, read from the host
    side: the descendant of the editor whose command line names the stand-in's
    file.  (None, None) when there is none.

    The stand-in's own `os.getpid()`, written to its PID file, is a number of
    the PID namespace it runs in (its group there is 1): a test that signals
    it signals another process, and killpg(1, ...) is kill(-1, ...).  The
    file only tells the row that the stand-in has started."""
    for pid in procinfo.descendants(editor_pid):
        if HOST_STAND_IN_FILE in (procinfo.command_line(pid) or ""):
            return pid, os.getpgid(pid)
    return None, None


def _tool_pid(path):
    """The host PID of the process the editor started for the tool command: the
    number in the trace line `agent tool pid=` of the command's own start (the
    checkpoint's git is traced the same way, earlier).

    A tool command runs in a sandbox with a PID namespace of its own, so the
    `$$` it writes names another process (inside a namespace the shell is
    number 2, and 2 on the host is the kernel's thread daemon): a test that
    signals or asks about a PID a sandbox wrote would be talking about the
    wrong process.  The editor's trace names the one it started, which leads
    the command's session and ends with it."""
    start = gui_owner.command_start(path)
    return start.pid if start is not None else None


def _alive(pid):
    """Is the process `pid` running?  Only ever asked for a PID a stand-in
    wrote.  An ended process pytest has adopted and not yet collected (a
    zombie) is gone, though kill(pid, 0) still finds it."""
    return gui_owner.process_running(pid)


def _group_alive(pgid):
    """Has the group `pgid` any member still running?  Asked only for a
    stand-in's group.  A member that ended and awaits its collection by
    pytest (the subreaper) is gone, though killpg(pgid, 0) still finds it."""
    return gui_owner.group_running(pgid)


def _gone_within(s, pid, limit):
    """True when the process @pid and its group are gone within @limit seconds
    (what the wait takes on an idle machine, stretched once by the owner).  A
    limit that holds the product's grace is also held to GONE_LATEST_S, so a
    child that outlives its grace by the scale does not pass."""
    started = time.monotonic()
    gone = gui_owner.holds_within(
        lambda: not _alive(pid) and not _group_alive(pid),
        "process %d and its group to be gone" % pid, limit, poll=0.1)
    if limit != GONE_LIMIT_S:
        return gone
    return gone and time.monotonic() - started <= GONE_LATEST_S


def _end_group(pgid):
    """Clean up after a red run: SIGKILL to the group the stand-in leads.  The
    PGID must be a host one (the editor's trace, or the process table); the
    owner refuses one that is not a group this run started."""
    if _group_alive(pgid):
        procinfo.end_group(pgid, why="test_ai_tool_children cleanup")


def _seconds_until_shown(s, key, words):
    """Type @key; the seconds until @words are on the screen.  The wait looks often: the turns of a wait that
    looks seldom would be counted as the editor's time, and at a wait scale of 3 they alone take 3.7 s.  For the
    same reason nobody goes to the review the end of a run opens: that key and its drain took 1.1 s at scale 1."""
    s.goes_to_questions = False
    s._drain(0.1)
    t0 = time.time()
    os.write(s.master_fd, key.encode())
    def words_are_shown():
        return words in "\n".join(s.display(drain=0))

    shown = wait_until(s, words_are_shown, MENU_WAIT_S,
                       what="%r on the screen" % words, turn_s=MENU_LOOK_S)
    if shown:
        return time.time() - t0
    return MENU_WAIT_S


def _seconds_until_menu(s):
    """Type Alt-A; the seconds until its menu is on the screen."""
    return _seconds_until_shown(s, ALT.AI, MENU_ROW)


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _tool_limit_line():
    """The xwperc line that gives a tool command TOOL_TIMEOUT_S seconds of a
    machine at scale 1, stretched by the owner (a slow runner starts the
    command later, and the same limit would end it before it ran)."""
    return gui_owner.product_option_line("AIToolTimeout", TOOL_TIMEOUT_S).strip()


def _tool_limit_s():
    """The whole seconds the editor is given by _tool_limit_line: what it
    traces and tells the model, and what the command's end is measured from."""
    return gui_owner.product_option_seconds("AIToolTimeout", TOOL_TIMEOUT_S)


def _timeout_result():
    """The words the model is told when the command outlives its limit."""
    return "TOOL ERROR: timed out after %d s" % _tool_limit_s()


def _agent_env(tmp_path, reply):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


def _stay_cmd(gate, pidf):
    """A tool command that traps SIGTERM and waits at the gate's stay."""
    return ("trap '' TERM; echo $$ > %s; %s"
            % (pidf, gate.stay_line("sh")))


# ------------------------------------------------------- the tool command --

# @scenario SC-ai-runtime-25
def test_a_tool_command_that_ignores_sigterm_ends_at_the_deadline_plus_the_grace(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "cmd.pid"
    trace = tmp_path / "ai.trace"
    _seed_xwperc(tmp_path, [_tool_limit_line()])
    # The command is a gate stay (tests/program_gate.py): it waits at the gate,
    # so its own clock never races the row's wait.
    reply = ("TOOL run_command %s"
             "@@TURN@@DONE gave up waiting" % _stay_cmd(gate, str(pidf)))
    pid = None
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_agent_env(tmp_path, reply)) as s:
            s.key(ALT.AI); s.key("g")
            s.key("wait for it")
            s.key("\r", delay=0.2)
            started = _wait_file(s, pidf, START_LIMIT_S)
            pid = _tool_pid(trace) if started else None
            menu_s = _seconds_until_menu(s)
            s.key(ESC, delay=0.4)                      # closes the menu, not the run
            told = _wait_trace(s, trace, TIMED_OUT_TRACE,
                               TOOL_TIMEOUT_S + CHILD_GRACE_S + 10)
            gone = pid is not None and _gone_within(s, pid, 1.0)
            s._drain(1.0)
            txt = _trace(trace)
            ladders = gui_owner.tool_end_ladders(trace)
    finally:
        if pid:
            _end_group(pid)
    assert started, "the command never ran:\n" + _trace(trace)
    assert menu_s < FROZEN_LIMIT_S, \
        "Alt-A took %.1fs to open while the tool command ran" % menu_s
    assert told, "the command was never reported timed out:\n" + txt
    # The grace is the editor's own measure: its instant of the deadline that
    # sent SIGTERM and its instant of the end SIGKILL brought, both on its
    # monotonic clock.  A clock of the row would also hold the time its own
    # waits and polls took, which a loaded runner or a sanitizer lengthens.
    assert ladders, "the editor traced no deadline and end of its own:\n" + txt
    assert ladders[-1].grace_s >= CHILD_GRACE_S, \
        "the command was given no grace after SIGTERM (%.3fs of %.1fs)" % (
            ladders[-1].grace_s, CHILD_GRACE_S)
    assert _timeout_result() in txt, "the model was not told:\n" + txt
    assert "agent done" in txt, "the run did not go on after the timeout:\n" + txt
    assert gone, "the command (pid %d) or its group outlived the deadline" % pid


# @scenario SC-ai-runtime-26
def test_esc_during_a_tool_command_ends_it_and_the_turn(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "cmd.pid"
    trace = tmp_path / "ai.trace"
    reply = ("TOOL run_command %s"
             "@@TURN@@DONE the second turn must never start"
             % _stay_cmd(gate, str(pidf)))
    pid = None
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_agent_env(tmp_path, reply)) as s:
            s.key(ALT.AI); s.key("g")
            s.key("wait for it"); s.key("\r", delay=0.2)
            started = _wait_file(s, pidf, START_LIMIT_S)
            pid = _tool_pid(trace) if started else None
            menu_s = _seconds_until_menu(s)
            s.key(ESC, delay=0.4)                      # closes the menu
            s._drain(0.2)
            cancel_s = _seconds_until_shown(s, ESC, "[AI] cancelled")        # ends the run
            gone = pid is not None and _gone_within(s, pid, GONE_LIMIT_S)
            s._drain(1.0)
            txt = _trace(trace)
    finally:
        if pid:
            _end_group(pid)
    assert started, "the command never ran:\n" + _trace(trace)
    assert menu_s < FROZEN_LIMIT_S, \
        "Alt-A took %.1fs to open while the tool command ran" % menu_s
    assert cancel_s < FROZEN_LIMIT_S, \
        "Esc did not end the run while its command ran (%.1fs)" % cancel_s
    assert gone, "the command (pid %d) or its group outlived Esc" % pid
    assert "agent done" not in txt, "the run went on after Esc:\n" + txt
    assert txt.count("stream start backend=mock") == 1, \
        "a second turn started after Esc:\n" + txt


# A command that floods its output for FLOOD_S seconds.  The editor must stay
# usable meanwhile: it reads a bounded amount of the output per turn of its
# loop, so a key typed as it floods is served before the command ends.
FLOOD_S = TOOL_TIMEOUT_S
FLOOD_READS_PER_WAKE = 16      # the capture's bound: chunks one wake may take


FLOOD_DONE = "agent tool done"


def _after_flood_approval(trace):
    """The trace from the flood command's start on. The checkpoint's gits
    ran as captures before it and left their own "agent tool done" lines, which
    say nothing about the flood."""
    return gui_owner.after_command_start(trace)


def _flood_menu_before_end(s, trace):
    """Open the Alt-A menu as the flood runs; True when the menu is on the
    screen while the flood's own run has no "agent tool done" yet."""
    os.write(s.master_fd, ALT.AI.encode())

    def menu_or_end():
        return (MENU_ROW in "\n".join(s.display(drain=0))
                or FLOOD_DONE in _after_flood_approval(trace))

    assert wait_until(s, menu_or_end, FLOOD_S + 3, "the menu while a command floods"), \
        "neither the menu nor the end of the flood:\n" + "\n".join(s.display(drain=0))
    return (FLOOD_DONE not in _after_flood_approval(trace)
            and MENU_ROW in "\n".join(s.display(drain=0)))


def _wait_flood_end(s, trace, limit):
    """True once the flood command's own end is in the trace; @limit as for
    _wait_trace."""
    def flood_ended():
        return FLOOD_DONE in _after_flood_approval(trace)
    return wait_until(s, flood_ended, limit, "the flood command to end")


# @scenario SC-ai-runtime-45
def test_a_tool_command_that_floods_its_output_does_not_hold_the_editor(tmp_path):
    trace = tmp_path / "ai.trace"
    # `yes` writes until the tool limit ends it (the sandbox's PATH has no
    # `timeout`), so the flood lasts FLOOD_S seconds plus the end's grace.
    _seed_xwperc(tmp_path, [_tool_limit_line()])
    reply = "TOOL run_command yes@@TURN@@DONE the flood is over"
    with WpeSession(str(tmp_path), SEED, env_extra=_agent_env(tmp_path, reply)) as s:
        s.key(ALT.AI); s.key("g")
        s.key("flood"); s.key("\r", delay=0.2)
        started = wait_command(s, trace, START_LIMIT_S)
        served = started and _flood_menu_before_end(s, trace)
        s.key(ESC, delay=0.4)                          # closes the menu, not the run
        ended = _wait_flood_end(s, trace, FLOOD_S + 6)
        txt = _trace(trace)
        flood_txt = _after_flood_approval(trace)
    assert started, "the command never ran:\n" + txt
    assert served, "the menu waited for the flood to end:\n" + txt
    assert ended, "the command never ended:\n" + txt
    m = re.search(r"agent tool done status=\d+ timed_out=\d+ most_reads=(\d+)", flood_txt)
    assert m, "the end of the run did not say how much one wake took:\n" + txt
    assert int(m.group(1)) == FLOOD_READS_PER_WAKE, \
        "one wake took %s chunks, not the bound of %d:\n%s" % (
            m.group(1), FLOOD_READS_PER_WAKE, txt)


# ------------------------------------------------- the command-line backend --

# How long the row waits for the CLI's answer on an idle machine.
CLI_ANSWER_LIMIT_S = 12
# The instructions file, near the 65536 bytes the prompt may carry of it, so
# with the rest of the prompt more than a pipe holds (64 KiB on Linux).
PROMPT_FILE_BYTES = 65000
PROMPT_END_MARK = "PROMPT-END-MARK-7Q"
CLI_ANSWER = "DONE got the prompt"


def _gated_claude(bindir, received, gate):
    """A fake `claude` that holds at the gate until the row lets it read its
    whole stdin into `received`."""
    bindir.mkdir()
    fake = bindir / "claude"
    fake.write_text(gate.fill_markers(
        "#!/bin/sh\n"
        "@@GATE@@\n"
        "cat > %s\n"
        "echo '{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,"
        "\"result\":\"%s\"}'\n" % (received, CLI_ANSWER), "sh"))
    fake.chmod(0o755)


def _long_instructions(tmp_path):
    """A project instructions file that makes the prompt longer than a pipe."""
    line = "keep every line of this file in the prompt, it is a test.\n"
    body = line * (PROMPT_FILE_BYTES // len(line))
    (tmp_path / ".xwpe-ai.md").write_text(body + PROMPT_END_MARK + "\n")


# @scenario SC-ai-runtime-27
def test_a_long_prompt_reaches_the_cli_whole(tmp_path):
    received = tmp_path / "received.txt"
    trace = tmp_path / "ai.trace"
    gate = program_gate.ProgramGate(tmp_path)
    _gated_claude(tmp_path / "bin", received, gate)
    _long_instructions(tmp_path)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli",
           "XWPE_AI_MODEL": "default", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(trace),
           "XWPE_AI_PROJECT_INSTRUCTIONS_MAX": "65536",
           "PATH": str(tmp_path / "bin") + ":" + os.environ.get("PATH", ""),
           # The stand-in lives in the workspace, which an engine's PATH does
           # not trust: the seam names the one folder this row runs it from.
           "XWPE_AI_CONTAIN_PATH_ALLOW": str(tmp_path / "bin")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)           # the agent folds the instructions in
        s.key("follow the instructions"); s.key("\r", delay=0.3)
        held = gate.arrived(s, 1)
        menu_s = _seconds_until_menu(s)
        s.key(ESC, delay=0.4)                          # closes the menu, not the run
        written = _wait_trace(s, trace, "claudecli prompt bytes=", CLI_ANSWER_LIMIT_S)
        gate.open(1)
        answered = _wait_trace(s, trace, "agent done", CLI_ANSWER_LIMIT_S)
        txt = _trace(trace)
    got = received.read_text() if received.exists() else ""
    m = re.search(r"claudecli prompt bytes=(\d+)", txt)
    assert held, "the CLI never waited at the gate"
    assert menu_s < FROZEN_LIMIT_S, \
        "Alt-A took %.1fs to open while the CLI was slow to read its prompt" % menu_s
    assert written, "the trace never showed the prompt bytes written"
    assert answered, "the CLI's answer never reached the pane"
    assert PROMPT_END_MARK in got, \
        "the prompt was cut: %d bytes reached the CLI" % len(got.encode())
    assert m and int(m.group(1)) == len(got.encode()), \
        "the CLI read %d bytes of a prompt the trace sized as %s" % (
            len(got.encode()), m.group(1) if m else "?")


# ------------------------------------------------------- the hosted engine --

HOST_STAND_IN = '''\
import json, os, signal, sys, time
signal.signal(signal.SIGTERM, signal.SIG_IGN)
signal.signal(signal.SIGHUP, signal.SIG_IGN)
with open(%r + ".self", "w") as fh:
    fh.write("%%d %%d\\n" %% (os.getpid(), os.getpgid(0)))   # the namespace's numbers
with open(%r, "w") as fh:
    fh.write("started\\n")   # the row's signal that the stand-in runs
for line in sys.stdin:
    sys.stdout.write(json.dumps({"type": "result", "subtype": "success",
                                 "is_error": False, "result": "HOST-ANSWERED"}) + "\\n")
    sys.stdout.flush()
# wait at gate: no clock of our own
def stay():
@@STAY@@
stay()
'''


def _host_env(tmp_path, pidf, gate):
    stand = tmp_path / "host_stand_in.py"
    stand.write_text(gate.fill_markers(HOST_STAND_IN % (str(pidf), str(pidf)), "py"))
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
            "XWPE_AI_HOST_CMD": "exec python3 %s" % stand,
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}



def _start_host_turn(s, pidf):
    s.key(ALT.AI); s.key("g", delay=0.5)
    s.key("hello"); s.key("\r", delay=0.3)
    return _wait_file(s, pidf, START_LIMIT_S)


# @scenario SC-ai-runtime-28
@requires("enable-ai-agent-host")
def test_the_editors_end_leaves_no_hosted_engine(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "host.pid"
    pid = pgid = None
    gone = False
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_host_env(tmp_path, pidf, gate),
                        filename="t.c") as s:
            started = _start_host_turn(s, pidf)
            if started:
                pid, pgid = _host_engine(s.proc.pid)
            os.kill(s.proc.pid, signal.SIGTERM)        # the editor, by its own PID
            gone = pid is not None and _gone_within(s, pgid, GONE_LIMIT_S)
            if gone:
                s.proc.wait(timeout=GONE_LIMIT_S)      # its own end, which clears its folder, is under way
    finally:
        if pgid:
            _end_group(pgid)
    assert started, "the hosted engine never started"
    assert pid is not None, "no descendant of the editor ran the hosted stand-in"
    assert gone, "the hosted engine (pid %d) outlived the editor" % pid


# @scenario SC-ai-runtime-29
@requires("enable-ai-agent-host")
def test_ending_a_hosted_session_ends_an_engine_deaf_to_sigterm(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "host.pid"
    trace = tmp_path / "ai.trace"
    pid = pgid = None
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_host_env(tmp_path, pidf, gate),
                        filename="t.c") as s:
            started = _start_host_turn(s, pidf)
            if started:
                pid, pgid = _host_engine(s.proc.pid)
            answered = wait_screen(s, "turn complete", 8)
            looked = wait_trace(s, trace, "changeset looked n=", 20)
            files = re.findall(r"changeset looked n=(\d+)", _trace(trace))
            s.key(ALT.AI); s.key("g", delay=0.8)
            s.key("\r", delay=0.8)                     # an empty task ends the session
            # The review came by itself: the user opens it, then keeps everything.
            wait_review_answerable(s, trace, he_opens_it=True)
            s.key("a", delay=0.5)
            # Read where the editor notes what it said: under a long folder name the review's own
            # lines are more, and that line is no longer among those the pane shows.
            ended = wait_trace(s, trace, " session ended\n", 4)
            gone = pid is not None and _gone_within(s, pgid, GONE_LIMIT_S)
            txt = _trace(trace)
    finally:
        if pgid:
            _end_group(pgid)
    assert started, "the hosted engine never started"
    assert pid is not None, "no descendant of the editor ran the hosted stand-in"
    assert answered, "the engine's turn never completed:\n" + txt
    assert looked and int(files[0]) >= 2, "the two files it wrote at its start are not in the review:\n" + txt
    assert ended, "the pane never said the session ended:\n" + txt
    assert gone, "an engine deaf to SIGTERM (pid %d) outlived its session" % pid


@requires("enable-ai-agent-host")
def test_the_hosted_engine_is_named_from_the_host_side(tmp_path):
    """The pid and group a row signals come from the process table, never from
    the numbers the stand-in reports from inside its PID namespace (group 1
    there: killpg(1, ...) is kill(-1, ...))."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "host.pid"
    pid = pgid = None
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_host_env(tmp_path, pidf, gate),
                        filename="t.c") as s:
            started = _start_host_turn(s, pidf)
            if started:
                pid, pgid = _host_engine(s.proc.pid)
                told_pid, told_pgid = [int(w) for w in
                                       (tmp_path / "host.pid.self").read_text().split()]
                below = procinfo.descendants(s.proc.pid)
    finally:
        if pgid:
            _end_group(pgid)
    assert started, "the hosted engine never started"
    assert pid is not None, "no descendant of the editor ran the hosted stand-in"
    assert pid in below, "pid %d is no descendant of the editor" % pid
    assert pgid >= procinfo.FIRST_USER_PID, \
        "the group %d the row would signal is not a user group" % pgid
    if told_pgid < procinfo.FIRST_USER_PID:
        assert pgid != told_pgid, \
            "the row took the stand-in's own group %d, a namespace number" % told_pgid
