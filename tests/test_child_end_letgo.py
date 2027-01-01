"""What a program the editor let go of leaves running, and what ends it.

A program leads a process group, and a member of its group may run on after
the program itself has ended.  The editor decides what becomes of that
leftover by who chose the program:

- a command the assistant ran keeps its background job until the editor
  ends (or until an end of the command is asked: the step's deadline, Esc),
  and says so once on the status row;
- a helper the editor runs for its own use (the post-edit hook, git) leaves
  nothing behind: the leftover is ended at the helper's end;
- the user's own program (Run, a build) leaves what it leaves to the user,
  said once on the status row.

Stand-ins only: the mock backend, scripts the row writes, and members that
hold at the row's gate (tests/program_gate.py).  Every process is named by
the PID file its stand-in writes, and only that PID is looked at or ended.
"""
import os
import signal
import sys

import pytest

import gui_owner
import procinfo
import program_gate
from build_config import requires
from wpe_driver import WpeSession, ALT,wait_until

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
ESC = "\033"
KEY_ALT_X = ESC + "x"
CTRL_F9 = "\033[20;5~"            # Run
TOOL_TIMEOUT_S = 2
GRACE_S = 2                       # the children's owner: polite signal, then SIGKILL after this
KILL_GRACE_S = 1
KEPT_WATCH_S = GRACE_S + KILL_GRACE_S + 1   # longer than any ladder: a kept job is still there
EDITOR_END_BOUND_S = 5 + 3        # the editor's bound for the children it ends, and a margin
START_S = 15
MORE_THAN_A_PIPE = 48                   # blocks of 64 KiB: also of a pipe made as large as a user may
MANY_HOLDERS = 36                       # the editor counts 32 descriptors for itself
GONE_S = 10
TYPED = "unsaved-words"
ASKED_AGAIN_AFTER_S = 1.2         # later than the second in which a signal is the same request
BETWEEN_SIGNALS_S = 0.1
DONE_TRACE = "agent tool done status=0 timed_out=0"
TIMEOUT_TRACE = "agent tool timed out:"
KEEP_ALL_TRACE = "changeset keep all"
REVIEW_PROMPT = "answer the review first:"
KEPT_SAID = "the tool command left programs running; they end with the editor"
USERS_SAID = "the program left programs running; they are yours to end"
ENDED_SAID = "the edit hook left programs running: ended"
RETURN_LINE = "Return-Code: 0"


# A program that left the command's session is known by the word in its
# environment, which the editor can read on Linux only; the manual says so.
reads_environments = pytest.mark.skipif(
    not gui_owner.IS_LINUX, reason="no program's environment can be read here: a detached program runs on")


# ---------------------------------------------------------------- helpers --

def _text(path):
    return path.read_text() if path.exists() else ""


def _trace_has(path, needle):
    return needle in _text(path)


def _rest_line(ui_trace, policy, decision):
    """Does the editor's trace hold the owner's decision for a policy?"""
    for line in _text(ui_trace).splitlines():
        if line.startswith("child rest ") and (" %s -> %s" % (policy, decision)) in line:
            return True
    return False


def _said_count(ui_trace, line):
    """How many times the editor said @line on its status row."""
    return sum(1 for l in _text(ui_trace).splitlines() if l == "say " + line)


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _env(tmp_path, reply, extra_tools=None):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
           "XWPE_AI_CONTAIN": "off",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
    if extra_tools:
        env["XWPE_TEST_TOOLS"] = " ".join(extra_tools)
    return env


def _write_executable(path, text):
    path.write_text(text)
    os.chmod(path, 0o755)


def _pids(path):
    """The numbers a stand-in wrote, one per member."""
    return [int(w) for w in _text(path).split()]


def _wait_pids(s, path, count):
    return wait_until(s, lambda: len(_pids(path)) >= count, START_S,
                      what="the stand-in to write %d pid(s)" % count)


def _member_line(gate, pidf, deaf, witness=None):
    """One line of a stand-in: a member that holds at the gate, its output
    closed so the command's output ends with the shell, its pid written.  A
    member that does not ignore SIGTERM and has a @witness file writes it when
    the polite signal reaches it, so a row can tell that it was asked first."""
    ignore = "trap '' TERM; " if deaf else ""
    if witness and not deaf:
        ignore = "trap 'echo told > %s; exit 0' TERM; " % witness
    return ("( %s%s ) >/dev/null 2>&1 &\necho $! >> %s\n"
            % (ignore, gate.stay_line("sh"), pidf))


def _kept_standin(gate, pidf, deaf_members, witness=None):
    """A command whose shell exits at once, leaving one member per entry of
    @deaf_members (True: it ignores SIGTERM)."""
    text = "#!/bin/sh\n"
    for deaf in deaf_members:
        text += _member_line(gate, pidf, deaf, witness)
    return text + "echo READY\n"


def _waiting_standin(gate, pidf, deaf):
    """A command whose shell waits for its one member, so the step's
    deadline comes while it runs."""
    return "#!/bin/sh\n" + _member_line(gate, pidf, deaf) + "echo READY\nwait\n"


def _tool_reply(standin):
    return "TOOL run_command %s@@TURN@@DONE the command ran" % standin


def _start_task(s):
    s.key(ALT.AI)
    s.key("g")
    s.key("run it")
    s.key("\r", delay=0.3)


def _answer_review(s, tmp_path):
    """Answer the end-of-run review the way a user does: keep all."""
    if wait_until(s, lambda: REVIEW_PROMPT in "\n".join(s.display(drain=0)), 10,
                  what="the review's question"):
        s.key("a", delay=1.2)
        assert wait_until(s, lambda: _trace_has(tmp_path / "ai.trace", KEEP_ALL_TRACE),
                          10, what="the review answered")


def _quit_the_editor(s, tmp_path):
    """Quit as a user does: answer the review, leave the pane, Alt-X, and Quit on the question that names the job."""
    _answer_review(s, tmp_path)
    s.key(ESC, delay=0.8)
    s.key(KEY_ALT_X, delay=0.0)
    ui = tmp_path / "ui.trace"
    assert wait_until(s, lambda: gui_owner.QUESTION_READS_KEYS in _text(ui).partition(gui_owner.QUIT_ASKS_FOR_WORK)[2],
                      START_S, what="the quit's question about the job"), _text(ui)[-800:]
    s.key("q", delay=0.0)


def _end_members(pids):
    """Clean up after a red run: SIGKILL to each member by its exact PID."""
    for pid in pids:
        if gui_owner.process_running(pid):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass


def _run_tool_step(s, tmp_path, pidf, members):
    """Start the assistant's command and wait until its step is done and
    every member wrote its pid."""
    _start_task(s)
    assert _wait_pids(s, pidf, members), "the stand-in never started its members"
    assert wait_until(s, lambda: DONE_TRACE in gui_owner.after_command_start(tmp_path / "ai.trace"), START_S,
                      what="the tool step's done line"), \
        "the step never finished:\n" + _text(tmp_path / "ai.trace")


# --------------------------------------------- the kept background job ----

# @scenario SC-child-end-1
@pytest.mark.parametrize("deaf", [True, False], ids=["deaf-to-term", "plain"])
def test_a_background_job_of_a_command_is_kept_until_the_editor_ends(tmp_path, deaf):
    """The shell of a command exits and its background job runs on: the step
    ends with the shell, the job is still there after the grace and the kill
    grace with the editor up, the status row said so once, and the editor's
    own end ends it, a job that ignores SIGTERM included."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _kept_standin(gate, pidf, [deaf]))
    ui = tmp_path / "ui.trace"
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            s._drain(KEPT_WATCH_S)
            assert gui_owner.process_running(pids[0]), \
                "the background job (pid %d) was ended with its command" % pids[0]
            assert s.alive()
            assert _rest_line(ui, "with-editor", "kept"), \
                "the owner did not keep the job:\n" + _text(ui)
            assert _said_count(ui, KEPT_SAID) == 1, \
                "the status row must say once that the job is kept:\n" + _text(ui)
            _quit_the_editor(s, tmp_path)
            assert s.ended_within(GONE_S, "the editor to quit") == 0
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]), GONE_S,
                              what="the kept job to end with the editor"), \
                "the kept job (pid %d) outlived the editor" % pids[0]
    finally:
        _end_members(pids)


# @scenario SC-child-end-1
def test_a_job_that_holds_the_commands_output_does_not_hold_the_step(tmp_path):
    """`server &' with its output sent nowhere else: the step ends with the
    shell and has what the shell wrote, the job writes more than a pipe holds
    and is not ended by it, and it ends with the editor."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    wrote = tmp_path / "wrote"
    standin = tmp_path / "standin"
    _write_executable(standin, "#!/bin/sh\n( %s dd if=/dev/zero bs=65536 count=%d && echo all > %s; %s ) &\n"
                               "echo $! >> %s\necho READY\n"
                      % (gate.line("sh", fixed_pass=1), MORE_THAN_A_PIPE, wrote, gate.stay_line("sh"), pidf))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            assert wait_until(s, lambda: "\\nREADY\\n(a program of this command runs on" in
                              gui_owner.after_command_start(tmp_path / "ai.trace"),
                              START_S, what="the shell's own output and the word of the job with the model"), \
                _text(tmp_path / "ai.trace")[-800:]
            gate.open(1)
            assert wait_until(s, wrote.exists, START_S, what="the job's own output taken"), \
                "the job did not write all it had"
            assert gui_owner.process_running(pids[0])
            _quit_the_editor(s, tmp_path)
            assert s.ended_within(GONE_S, "the editor to quit") == 0
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]), GONE_S,
                              what="the kept job to end with the editor"), \
                "the kept job (pid %d) outlived the editor" % pids[0]
    finally:
        _end_members(pids)


# @scenario SC-child-end-1
def test_many_jobs_that_hold_their_output_leave_the_assistant_working(tmp_path):
    """More jobs than the editor has descriptors of its own, each holding the
    output of its command: every step runs and the assistant ends its task."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    trace = tmp_path / "ai.trace"
    standin = tmp_path / "standin"
    _write_executable(standin, "#!/bin/sh\n( %s ) &\necho $! >> %s\necho READY\n" % (gate.stay_line("sh"), pidf))
    reply = "@@TURN@@".join("TOOL run_command %s %d" % (standin, i) for i in range(MANY_HOLDERS))
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, reply + "@@TURN@@DONE the last word")) as s:
            _start_task(s)
            assert wait_until(s, lambda: "question armed" in _text(trace), START_S,
                              what="the question about the second command"), _text(trace)[-800:]
            s.key(ALT.AI)
            s.key("o", delay=0.5)
            s.key("a", delay=0.5)
            assert wait_until(s, lambda: "the last word" in "\n".join(s.display(drain=0)), 4 * START_S,
                              what="the end of the task"), "\n".join(s.display()) + _text(trace)[-800:]
            assert len(_pids(pidf)) == MANY_HOLDERS
            assert all(gui_owner.process_running(pid) for pid in _pids(pidf))
            _quit_the_editor(s, tmp_path)
            assert s.ended_within(GONE_S, "the editor to quit") == 0
            assert wait_until(s, lambda: all(gui_owner.process_gone(pid) for pid in _pids(pidf)), GONE_S,
                              what="the kept jobs to end with the editor")
    finally:
        _end_members(_pids(pidf))


# @scenario SC-child-end-2
def test_the_editors_end_ends_every_kept_job_within_its_bound(tmp_path):
    """Two kept jobs, one that ignores SIGTERM: the editor ends within its
    own bound for the children it ends, nothing of either is left, and the one
    that does not ignore SIGTERM was asked to end before it was killed."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    told = tmp_path / "told"
    standin = tmp_path / "standin"
    _write_executable(standin, _kept_standin(gate, pidf, [True, False], witness=told))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, 2)
            pids = _pids(pidf)
            _quit_the_editor(s, tmp_path)
            assert s.ended_within(EDITOR_END_BOUND_S, "the editor to quit within its bound") == 0
            for pid in pids:
                assert wait_until(s, lambda p=pid: gui_owner.process_gone(p), GONE_S,
                                  what="a kept job to end"), \
                    "a kept job (pid %d) outlived the editor" % pid
            assert told.exists(), \
                "the job that answers SIGTERM was killed without being asked to end"
    finally:
        _end_members(pids)


# @scenario SC-child-end-3
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP],
                         ids=["sigterm", "closed-terminal"])
def test_a_signal_that_ends_the_editor_ends_a_kept_job(tmp_path, sig):
    """The editor is ended by SIGTERM, or by its terminal closing (SIGHUP),
    with a job that ignores SIGTERM kept: the job is gone."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _kept_standin(gate, pidf, [True]))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            os.kill(s.proc.pid, sig)                  # the editor, by its own PID
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]), GONE_S,
                              what="the kept job to end with the editor"), \
                "the kept job (pid %d) outlived the editor ended by %s" % (pids[0], sig.name)
            # Its own end, before the session's close sends a second signal,
            # which cuts the rest of the end short.
            s.ended_within(EDITOR_END_BOUND_S, "the editor to end by %s" % sig.name)
    finally:
        _end_members(pids)


# @scenario SC-child-end-3
@pytest.mark.parametrize("sigs", [(signal.SIGTERM, signal.SIGTERM), (signal.SIGHUP, signal.SIGTERM),
                                  (signal.SIGTERM, signal.SIGTERM, signal.SIGTERM)],
                         ids=["term-term", "hup-term", "three"])
def test_a_signal_sent_again_while_the_editor_ends_lets_the_end_finish(tmp_path, sigs):
    """A session manager or a test driver asks again while the editor is
    ending a kept job that ignores SIGTERM: the job is gone, the unsaved text
    is in the .ESV and the editor's run folder is removed."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _kept_standin(gate, pidf, [True]))
    pids = []
    folder = None
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            s.key(TYPED, delay=0.6)
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            folder = s.run_folder()
            assert folder and os.path.isdir(folder), "the editor said no run folder"
            os.kill(s.proc.pid, sigs[0])
            saved = s.path + ".ESV"
            assert wait_until(s, lambda: os.path.exists(saved), GONE_S, what="the .ESV"), "no .ESV was written"
            # In real seconds: the second in which a signal is the same request is the editor's own.
            s._read_for(ASKED_AGAIN_AFTER_S, 0)
            assert s.alive(), "the editor had ended before it was asked again"
            for sig in sigs[1:]:
                os.kill(s.proc.pid, sig)
                s._read_for(BETWEEN_SIGNALS_S, 0)
            assert s.ended_within(EDITOR_END_BOUND_S, "the editor to end") == -sigs[0]
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]), GONE_S,
                              what="the kept job to end with the editor"), \
                "the kept job (pid %d) outlived the editor" % pids[0]
            with open(saved) as copy:
                assert TYPED in copy.read()
            assert not os.path.exists(folder), "the run folder was left: %s" % sorted(os.listdir(folder))
    finally:
        _end_members(pids)


# ------------------------------------------------- an asked end ends all ----

# @scenario SC-child-end-4
@pytest.mark.parametrize("deaf", [False, True], ids=["plain", "deaf-to-term"])
def test_a_command_ended_at_its_deadline_ends_its_background_job(tmp_path, deaf):
    """The shell waits for its job, so the step's deadline comes and ends the
    command: the whole group is gone by the grace and the kill grace, the
    editor still up.  An asked end ends everything, whatever ignores TERM."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _waiting_standin(gate, pidf, deaf))
    _seed_xwperc(tmp_path, [gui_owner.product_option_line("AIToolTimeout", TOOL_TIMEOUT_S).strip()])
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, 1)
            pids = _pids(pidf)
            assert wait_until(s, lambda: _trace_has(tmp_path / "ai.trace", TIMEOUT_TRACE),
                              TOOL_TIMEOUT_S + GRACE_S + KILL_GRACE_S + 10,
                              what="the step's deadline"), _text(tmp_path / "ai.trace")
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]),
                              GRACE_S + KILL_GRACE_S + 3,
                              what="the command's job to end at the deadline"), \
                "the job (pid %d) outlived the command's end" % pids[0]
            assert s.alive()
    finally:
        _end_members(pids)


# ------------------------------------ a program in a session of its own ----

def _detached_standin(tmp_path, gate, pidf, deaf, wait):
    """A command that starts a program with setsid, so it is in no group of
    the command's.  @wait: the shell stays until its deadline."""
    apart = tmp_path / "apart"
    ignore = "trap '' TERM\n" if deaf else ""
    _write_executable(apart, "#!/bin/sh\n%secho $$ >> %s\n%s\n" % (ignore, pidf, gate.stay_line("sh")))
    own_session = "%s -c 'import os, sys; os.setsid(); os.execv(sys.argv[1], sys.argv[1:])'" % sys.executable
    return ("#!/bin/sh\n%s %s >/dev/null 2>&1 &\nwhile [ ! -s %s ]; do :; done\necho READY\n%s"
            % (own_session, apart, pidf, "wait\n" if wait else ""))


# @scenario SC-child-end-5
@reads_environments
@pytest.mark.parametrize("deaf", [False, True], ids=["plain", "deaf-to-term"])
def test_a_detached_program_of_a_command_ends_with_the_editor(tmp_path, deaf):
    """With the sandbox off, a program a command put in a session of its own
    is kept past the step like any background job, said once, and ended by the
    editor's own end."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _detached_standin(tmp_path, gate, pidf, deaf, wait=False))
    ui = tmp_path / "ui.trace"
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            assert gui_owner.process_running(pids[0])
            assert wait_until(s, lambda: _said_count(ui, KEPT_SAID) == 1, GRACE_S,
                              what="the status row to say that the program is kept"), _text(ui)[-800:]
            _quit_the_editor(s, tmp_path)
            assert s.ended_within(EDITOR_END_BOUND_S, "the editor to quit") == 0
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]), GONE_S,
                              what="the detached program to end with the editor")
    finally:
        _end_members(pids)


# @scenario SC-child-end-5
@reads_environments
@pytest.mark.parametrize("deaf", [False, True], ids=["plain", "deaf-to-term"])
def test_a_command_ended_at_its_deadline_ends_its_detached_program(tmp_path, deaf):
    """The deadline of a command ends what it put in a session of its own too."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _detached_standin(tmp_path, gate, pidf, deaf, wait=True))
    _seed_xwperc(tmp_path, [gui_owner.product_option_line("AIToolTimeout", TOOL_TIMEOUT_S).strip()])
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, 1)
            pids = _pids(pidf)
            assert wait_until(s, lambda: _trace_has(tmp_path / "ai.trace", TIMEOUT_TRACE),
                              TOOL_TIMEOUT_S + GRACE_S + KILL_GRACE_S + 10,
                              what="the step's deadline"), _text(tmp_path / "ai.trace")
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]),
                              GRACE_S + KILL_GRACE_S + 3,
                              what="the detached program to end at the deadline")
            assert s.alive()
    finally:
        _end_members(pids)


# More programs than the editor holds at once (16), and than two turns of that.
MANY = 40
MANY_LIVE_S = 120                 # a program the end missed goes by itself after this
MANY_PROGRAM = """import os, signal, sys
count, wait, pidf = int(sys.argv[1]), sys.argv[2] == "wait", sys.argv[3]
def live():
    signal.alarm(%d)
    while True:
        signal.pause()
for i in range(count):
    if os.fork() == 0:
        os.setsid()
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        for fd in (0, 1, 2):
            os.close(fd)
        fd = os.open(pidf, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o600)
        os.write(fd, b"%%d\\n" %% os.getpid())
        live()
print("READY", flush=True)
if wait:
    live()
""" % MANY_LIVE_S


def _many_detached_standin(tmp_path, count, pidf, wait):
    """A command that starts @count programs, each in a session of its own and
    deaf to SIGTERM.  @wait: the command itself runs on."""
    program = tmp_path / "many.py"
    program.write_text(MANY_PROGRAM)
    return "#!/bin/sh\nexec %s %s %d %s %s\n" % (sys.executable, program, count, "wait" if wait else "go", pidf)


def _none_runs(s, pids):
    return wait_until(s, lambda: not any(gui_owner.process_running(p) for p in pids), GONE_S,
                      what="every detached program to end")


# @scenario SC-child-end-5
@reads_environments
def test_quit_ends_more_detached_programs_than_are_held_at_once(tmp_path):
    """However many programs a command put in sessions of their own, Quit
    leaves none of them, those that ignore SIGTERM included."""
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _many_detached_standin(tmp_path, MANY, pidf, wait=False))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, MANY)
            pids = _pids(pidf)
            _quit_the_editor(s, tmp_path)
            assert s.ended_within(EDITOR_END_BOUND_S, "the editor to quit") == 0
            assert _none_runs(s, pids), "detached programs outlived the editor"
    finally:
        _end_members(pids or _pids(pidf))


# @scenario SC-child-end-3
@reads_environments
def test_a_closed_terminal_ends_the_detached_program_of_a_running_command(tmp_path):
    """The terminal is closed while the command still runs, so nothing has
    looked for what it detached yet: that program is gone too."""
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _many_detached_standin(tmp_path, 1, pidf, wait=True))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, 1)
            pids = _pids(pidf)
            os.kill(s.proc.pid, signal.SIGHUP)        # the editor, by its own PID
            s.ended_within(EDITOR_END_BOUND_S, "the editor to end by its closed terminal")
            assert _none_runs(s, pids), "the detached program outlived the editor"
    finally:
        _end_members(pids)


# ---------------------------------------------- the editor is killed ----

def _kill_the_editor(s):
    """SIGKILL to the row's own editor, which no handler of it sees."""
    s.kill_editor()


# @scenario SC-child-end-3
@reads_environments
@pytest.mark.parametrize("count", [1, 3, MANY])
def test_a_killed_editor_ends_what_a_running_command_detached(tmp_path, count):
    """The editor is killed while a command runs: what the command put in
    sessions of their own ends, those deaf to SIGTERM included."""
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _many_detached_standin(tmp_path, count, pidf, wait=True))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, count)
            pids = _pids(pidf)
            _kill_the_editor(s)
            assert _none_runs(s, pids), "detached programs outlived the killed editor"
    finally:
        _end_members(pids or _pids(pidf))


# @scenario SC-child-end-3
@reads_environments
@pytest.mark.parametrize("count", [1, MANY])
def test_a_killed_editor_ends_the_detached_job_it_kept(tmp_path, count):
    """The command ended well and its detached job was kept, said once: no
    command runs any more, and the job still ends with the killed editor."""
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, _many_detached_standin(tmp_path, count, pidf, wait=False))
    ui = tmp_path / "ui.trace"
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, count)
            pids = _pids(pidf)
            assert wait_until(s, lambda: _said_count(ui, KEPT_SAID) == 1, START_S,
                              what="the status row to say that the job is kept"), _text(ui)[-800:]
            s._drain(KEPT_WATCH_S)
            assert all(gui_owner.process_running(p) for p in pids), "a kept job ended before its editor"
            _kill_the_editor(s)
            assert _none_runs(s, pids), "the kept job outlived the killed editor"
    finally:
        _end_members(pids or _pids(pidf))


# A command that ignores SIGTERM and never stops detaching programs.
STARTER_PROGRAM = """import os, signal, sys
pidf = sys.argv[1]
signal.signal(signal.SIGTERM, signal.SIG_IGN)
signal.signal(signal.SIGCHLD, signal.SIG_IGN)
signal.signal(signal.SIGALRM, lambda number, frame: None)
signal.setitimer(signal.ITIMER_REAL, 0.02, 0.02)     # one program at each tick
for fd in (0, 1, 2):
    os.close(fd)
for tick in range(50 * %d):
    if os.fork() == 0:
        signal.signal(signal.SIGALRM, signal.SIG_DFL)
        os.setsid()
        signal.alarm(%d)
        fd = os.open(pidf, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o600)
        os.write(fd, b"%%d\\n" %% os.getpid())
        while True:
            signal.pause()
    signal.pause()
""" % (MANY_LIVE_S, MANY_LIVE_S)


# @scenario SC-child-end-3
@reads_environments
def test_a_killed_editor_ends_what_a_deaf_command_starts_to_the_last(tmp_path):
    """The command goes on detaching programs until its SIGKILL: the one it
    started last ends as well."""
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    program = tmp_path / "starter.py"
    program.write_text(STARTER_PROGRAM)
    _write_executable(standin, "#!/bin/sh\nexec %s %s %s\n" % (sys.executable, program, pidf))
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, 3)
            _kill_the_editor(s)
            assert _none_runs_of(s, pidf), "a program the command started last outlived the killed editor"
    finally:
        _end_members(_pids(pidf))


def _none_runs_of(s, pidf):
    """Does nothing run of a file of PIDs that is still written to?"""
    return wait_until(s, lambda: not any(gui_owner.process_running(p) for p in _pids(pidf)), GONE_S,
                      what="every program the command started to end")


def _session_line(path):
    """A stand-in's lines that write the number of its session: the shell that
    started the stand-in leads it, not the stand-in."""
    return "%s -c 'import os; print(os.getsid(0))' > %s\n" % (sys.executable, path)


def _of_session_with(session, word):
    """The processes of the session @session that have @word in their environment."""
    found = []
    for pid in procinfo.process_table():
        try:
            if os.getsid(pid) == session and procinfo.carries_word(pid, word):
                found.append(pid)
        except OSError:
            pass
    return found


# @scenario SC-child-end-3
@reads_environments
def test_an_editor_killed_inside_a_command_of_another_ends_its_kept_job(tmp_path):
    """The editor runs inside a command of another editor, whose end kills
    everything that has that command's word at one blow, this editor included:
    the job this one kept ends all the same."""
    outer = "XWPE_START=1.1.1"
    pidf, lead = tmp_path / "members.pid", tmp_path / "session"
    standin = tmp_path / "standin"
    _write_executable(standin, _many_detached_standin(tmp_path, 1, pidf, wait=False)
                      .replace("#!/bin/sh\n", "#!/bin/sh\n" + _session_line(lead)))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=dict(_env(tmp_path, _tool_reply(standin)), XWPE_START=outer.partition("=")[2])) as s:
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            session = _pids(lead)[0]
            assert _session_runs(session), "nothing stays beside the command for its kept job"
            _end_members(_of_session_with(session, outer))
            _kill_the_editor(s)
            assert _none_runs(s, pids), "the kept job outlived the editor it belonged to"
    finally:
        _end_members(pids)


# What a key agent does for its secrets: the system then shows no other program its environment.
HIDDEN_PROGRAM = """import ctypes, os, sys
if ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) != 0:      # PR_SET_DUMPABLE
    sys.exit(1)
"""


# @scenario SC-child-end-6
@reads_environments
def test_a_killed_editor_leaves_a_program_that_hides_its_environment(tmp_path):
    """The system does not let anybody read whose such a program is (ssh-agent
    is one), so it is not touched; the manual says that it runs on."""
    pidf = tmp_path / "members.pid"
    standin, hidden = tmp_path / "standin", tmp_path / "hidden.py"
    hidden.write_text(HIDDEN_PROGRAM + MANY_PROGRAM)
    _write_executable(standin, "#!/bin/sh\nexec %s %s 1 go %s\n" % (sys.executable, hidden, pidf))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _run_tool_step(s, tmp_path, pidf, 1)
            pids = _pids(pidf)
            _kill_the_editor(s)
            s._drain(KEPT_WATCH_S)
            assert gui_owner.process_running(pids[0]), "a program nothing names as the command's was ended"
    finally:
        _end_members(pids)


def _session_runs(session):
    """Does any process of the session @session, a command's leader, still run?"""
    for pid in procinfo.process_table():
        try:
            if os.getsid(pid) == session and gui_owner.process_running(pid):
                return True
        except OSError:
            pass
    return False


# @scenario SC-child-end-5
@reads_environments
def test_nothing_stays_beside_a_command_that_left_nothing(tmp_path):
    """The process beside a command ends with it when the command left no
    job, with the editor still up."""
    pidf = tmp_path / "leader.pid"
    standin = tmp_path / "standin"
    _write_executable(standin, "#!/bin/sh\n%secho READY\n" % _session_line(pidf))
    with WpeSession(str(tmp_path), SEED,
                    env_extra=_env(tmp_path, _tool_reply(standin))) as s:
        _run_tool_step(s, tmp_path, pidf, 1)
        session = os.getsid(s.proc.pid)
        assert _session_runs(session), "the look does not find the editor's own session"
        leader = _pids(pidf)[0]
        assert wait_until(s, lambda: not _session_runs(leader), GONE_S,
                          what="the command's session to be empty")
        assert s.alive()


# @scenario SC-child-end-3
@reads_environments
def test_a_killed_editor_asks_a_detached_program_before_it_ends_it(tmp_path):
    """A program that listens to SIGTERM gets it once, and time to finish."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf, told = tmp_path / "members.pid", tmp_path / "told"
    standin = tmp_path / "standin"
    _write_executable(standin, _detached_standin(tmp_path, gate, pidf, False, wait=True))
    _write_executable(tmp_path / "apart", "#!/bin/sh\ntrap 'echo told >> %s' TERM\necho $$ >> %s\n%s\n%s\n"
                      % (told, pidf, gate.stay_line("sh"), gate.stay_line("sh")))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, 1)
            pids = _pids(pidf)
            _kill_the_editor(s)
            assert _none_runs(s, pids), "the detached program outlived the killed editor"
            assert _text(told).split() == ["told"], "it was not asked exactly once: %r" % _text(told)
    finally:
        _end_members(pids)


# @scenario SC-child-end-6
@reads_environments
def test_a_killed_editor_leaves_a_program_that_emptied_its_environment(tmp_path):
    """Nothing says whose such a program is, so it is not touched; the manual
    says that it runs on."""
    pidf = tmp_path / "members.pid"
    standin = tmp_path / "standin"
    bare, marked = tmp_path / "bare.py", tmp_path / "marked.pid"
    bare.write_text(MANY_PROGRAM)
    _write_executable(standin, "#!/bin/sh\nenv -i %s %s 1 go %s\nexec %s %s 1 wait %s\n"
                      % (sys.executable, bare, pidf, sys.executable, bare, marked))
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_env(tmp_path, _tool_reply(standin))) as s:
            _start_task(s)
            assert _wait_pids(s, pidf, 1) and _wait_pids(s, marked, 1)
            pids = _pids(pidf)
            _kill_the_editor(s)
            assert _none_runs(s, _pids(marked)), "the program that kept its environment outlived the editor"
            assert gui_owner.process_running(pids[0]), "a program nothing names as the command's was ended"
    finally:
        _end_members(pids + _pids(marked))


# @scenario SC-child-end-6
@reads_environments
def test_a_killed_editor_leaves_the_job_of_another_editor(tmp_path):
    """Two editors, each with a detached job it kept: the end of one is not
    the end of the other's."""
    homes = [tmp_path / "one", tmp_path / "two"]
    for home in homes:
        home.mkdir()
        _write_executable(home / "standin", _many_detached_standin(home, 1, home / "members.pid", wait=False))
    try:
        with WpeSession(str(homes[0]), SEED, env_extra=_env(homes[0], _tool_reply(homes[0] / "standin"))) as first, \
             WpeSession(str(homes[1]), SEED, env_extra=_env(homes[1], _tool_reply(homes[1] / "standin"))) as second:
            _run_tool_step(first, homes[0], homes[0] / "members.pid", 1)
            _run_tool_step(second, homes[1], homes[1] / "members.pid", 1)
            _kill_the_editor(first)
            assert _none_runs(second, _pids(homes[0] / "members.pid")), "the job outlived its killed editor"
            second._drain(KEPT_WATCH_S)
            assert all(gui_owner.process_running(p) for p in _pids(homes[1] / "members.pid")), \
                "the job of an editor that lives was ended with another editor"
            assert second.alive()
    finally:
        for home in homes:
            _end_members(_pids(home / "members.pid"))


# @scenario SC-child-end-6
def test_a_killed_editor_leaves_the_detached_program_of_a_users_hook(tmp_path):
    """What the user's own post-edit hook put in a session of its own (a key
    agent) is the user's, and lives on."""
    pidf = tmp_path / "members.pid"
    hook = tmp_path / "hook.sh"
    _write_executable(hook, _many_detached_standin(tmp_path, 1, pidf, wait=False))
    _seed_xwperc(tmp_path, ["AIEditHook : sh %s" % hook])
    turns = ("TOOL write_file t.c\nint main(void){return 1;}\n@@END"
             "@@TURN@@DONE wrote it")
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=_env(tmp_path, turns)) as s:
            s.key(ALT.AI)
            s.key("g")
            s.key("rewrite t.c")
            s.key("\r", delay=0.3)
            assert _wait_pids(s, pidf, 1), "the hook never ran"
            pids = _pids(pidf)
            _kill_the_editor(s)
            s._drain(KEPT_WATCH_S)
            assert gui_owner.process_running(pids[0]), "the user's program was ended with the editor"
    finally:
        _end_members(pids)


# ---------------------------------------- a helper leaves nothing behind ----

# @scenario SC-child-end-5
def test_what_the_post_edit_hook_leaves_running_is_ended_at_its_end(tmp_path):
    """The post-edit hook is the editor's own helper, read on the loop with
    the wait for its status: a job it leaves in the background, which ignores
    SIGTERM, is gone after the grace, with the editor still up."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "members.pid"
    hook = tmp_path / "hook.sh"
    _write_executable(hook, _kept_standin(gate, pidf, [True]))
    _seed_xwperc(tmp_path, ["AIEditHook : sh %s" % hook])
    turns = ("TOOL write_file t.c\nint main(void){return 1;}\n@@END"
             "@@TURN@@DONE wrote it")
    ui = tmp_path / "ui.trace"
    pids = []
    try:
        with WpeSession(str(tmp_path), SEED, filename="t.c",
                        env_extra=_env(tmp_path, turns)) as s:
            s.key(ALT.AI)
            s.key("g")
            s.key("rewrite t.c")
            s.key("\r", delay=0.3)
            assert _wait_pids(s, pidf, 1), "the hook never ran"
            pids = _pids(pidf)
            assert wait_until(s, lambda: _rest_line(ui, "with-leader", "ending"),
                              START_S, what="the owner to end the hook's leftover"), \
                "the owner did not end what the hook left:\n" + _text(ui)
            assert wait_until(s, lambda: gui_owner.process_gone(pids[0]),
                              GRACE_S + KILL_GRACE_S + 3,
                              what="the hook's leftover to end"), \
                "the hook's job (pid %d) outlived the hook" % pids[0]
            assert s.alive()
            assert ENDED_SAID in _text(ui)
    finally:
        _end_members(pids)


# ------------------------------------------------- the user's own program ---

# The program Run starts: it starts a job that holds at the gate, writes its
# pid and exits.  The job ignores SIGHUP: the program is the leader of its
# terminal's session, and the system hangs up that terminal's foreground
# group when the leader ends, which is not the editor's doing.  The program
# ignores SIGHUP before the fork, so the job has it ignored from its first
# instruction; set in the job, a hang-up that came first killed it.
SRC_LEAVES_A_JOB = r'''
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(void)
{
    pid_t job;
    FILE *fp;
    signal(SIGHUP, SIG_IGN);
    job = fork();
    if (job == 0) {
@@GATE@@
        _exit(0);
    }
    fp = fopen("job.pid", "w");
    fprintf(fp, "%d", (int)job);
    fclose(fp);
    return 0;
}
'''


# @scenario SC-child-end-6
def test_what_a_run_program_leaves_is_the_users_and_said_once(tmp_path):
    """Run on a program that leaves a job in its group: Messages shows its
    end, the status row says the job is the user's to end, the job is there
    after the editor quit, and the editor never ended it."""
    gate = program_gate.ProgramGate(tmp_path)
    src = gate.fill_with(SRC_LEAVES_A_JOB, gate.stay_line("c"))
    ui = tmp_path / "ui.trace"
    job = 0
    try:
        with WpeSession(str(tmp_path), src, filename="t.c", wait=1.5,
                        env_extra={"XWPE_UI_TRACE": str(ui)}) as s:
            s.key(CTRL_F9, delay=0.5)
            assert wait_until(s, lambda: RETURN_LINE in "\n".join(s.display(drain=0)), 40,
                              what="the program's end"), "\n".join(s.display(drain=0))
            job = int(_text(tmp_path / "job.pid") or 0)
            assert job > 0, "the program did not write the job's pid"
            assert wait_until(s, lambda: USERS_SAID in _text(ui), START_S,
                              what="the status row's line"), \
                "the status row never said the job is the user's:\n" + _text(ui)
            assert _rest_line(ui, "users", "kept"), _text(ui)
            s._drain(KEPT_WATCH_S)
            assert _said_count(ui, USERS_SAID) == 1, \
                "the status row must say once that the job is the user's:\n" + _text(ui)
            assert gui_owner.process_running(job), \
                "the user's job (pid %d) was ended by the editor" % job
            s.key(ESC, delay=0.5)
            s.key(KEY_ALT_X, delay=0.8)
            assert s.ended_within(GONE_S, "the editor to quit") == 0
            assert gui_owner.process_running(job), \
                "the user's job (pid %d) was ended with the editor" % job
    finally:
        _end_members([job] if job else [])


# @scenario SC-child-end-6
def test_a_killed_editor_leaves_what_a_run_program_started(tmp_path):
    """What the user ran is the user's, also when the editor is killed."""
    gate = program_gate.ProgramGate(tmp_path)
    src = gate.fill_with(SRC_LEAVES_A_JOB.replace("if (job == 0) {", "if (job == 0) {\n        setsid();"),
                         gate.stay_line("c"))
    pidf = tmp_path / "job.pid"
    try:
        with WpeSession(str(tmp_path), src, filename="t.c", wait=1.5) as s:
            s.key(CTRL_F9, delay=0.5)
            assert wait_until(s, lambda: RETURN_LINE in "\n".join(s.display(drain=0)), 40,
                              what="the program's end"), "\n".join(s.display(drain=0))
            _kill_the_editor(s)
            s._drain(KEPT_WATCH_S)
            assert all(gui_owner.process_running(p) for p in _pids(pidf)) and _pids(pidf), \
                "the user's program was ended with the killed editor"
    finally:
        _end_members(_pids(pidf))
