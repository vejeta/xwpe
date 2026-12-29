"""Preflight, the Claude CLI engine's argv, every spawn path's descriptors,
and the hosted engine's end-of-session lines.

Before a run starts the editor checks the backend can be reached at all: an
unreachable Ollama endpoint or a missing `claude` binary is refused with a
named line and no stream is opened. Driving the Claude CLI as the built-in
engine (XWPE_AI_BACKEND=claudecli) sends it a text-only prompt whatever the
dial, with the destructive tools disallowed and a one-line tip shown only
under auto, where full autonomy is available but not yet asked for. Every
child the agent spawns -- the CLI, the post-edit hook, git for the
checkpoint, and the hosted engine -- runs detached from the editor's own
terminal: its own session, no controlling tty, stdin/stdout piped (stderr
piped or /dev/null). The hosted engine (XWPE_AI_AGENT_ENGINE=claude-code)
maps the permission dial onto the CLI's own flags at spawn time; ending the
session reviews whatever it wrote and then says so, and a command that
cannot even be executed is told in its own words ("could not run", the
program was not found), whichever of its hang-up and the failed first send
the editor learns first; neither is a fork/pipe "could not start" (that needs
the pipe setup itself to fail, which an unexecutable path never provokes).

The mock backend cannot show argv or process facts, so these tests put a
fake `claude`/`git`/hook on PATH and read what reached them.
"""
import os
import textwrap
import time

import pytest

import procinfo
from build_config import requires
from wpe_driver import (WpeSession, ALT, pane_text_with_history,
                        wait_screen, wait_until)

SEED = "int main(void){return 0;}\n"
NOT_RUNNABLE = "the program was not found (exit 127)"
FOLLOWUP_LINE = "type a follow-up"
REVIEW_PROMPT = "a = keep all"
TIP_LINE = "[tip] For full autonomy"
TURN_POLL_S = 20
# The hosted session's end-of-run review names the file by its full path in
# the Messages window; see _host_run.
WIDE_COLS = 160
WIDE_ROWS = 30

# A stub's own process facts, written by python3 for the shell that runs it:
# the shell's pid, its session (getsid), its parent and the kind of its three
# descriptors, which the python child inherits.  ps(1) names its session
# column differently on every system, and /proc exists on one.
PROCFACTS = (
    "python3 -c '" + procinfo.DESCRIPTOR_KIND_PY +
    'out, pid, ppid = sys.argv[1:4]\n'
    'try: tty = os.ttyname(0)\n'
    'except OSError: tty = "not a tty"\n'
    'fh = open(out, "a")\n'
    'fh.write("pid=" + pid + " sid=" + str(os.getsid(int(pid))) + " ppid=" + ppid + "\\n")\n'
    'for fd in (0, 1, 2): fh.write("fd" + str(fd) + "=" + kind(fd) + "\\n")\n'
    'fh.write("tty=" + tty + "\\n")\n'
    'fh.write("argv=" + " ".join(sys.argv[4:]) + "\\n")\n'
    "' \"%(out)s\" $$ $PPID \"$@\"\n"
)

HOST_MOCK = procinfo.DESCRIPTOR_KIND_PY +textwrap.dedent('''\
    import sys, json, os
    facts = os.environ.get("XWPE_STUB_HOST_FACTS")
    if facts:
        with open(facts, "a") as fh:
            fh.write("pid=%d sid=%d\\n" % (os.getpid(), os.getsid(0)))
            try:
                os.close(os.open("/dev/tty", os.O_RDWR))
                fh.write("ctty=open\\n")
            except OSError:
                fh.write("ctty=none\\n")
            for fd in (0, 1, 2):
                fh.write("fd%d=%s\\n" % (fd, kind(fd)))
            fh.write("argv=%s\\n" % " ".join(sys.argv[1:]))
    appended = os.environ.get("XWPE_STUB_HOST_APPENDED")
    for i, word in enumerate(sys.argv):            # the engine reads the added system text from its file
        if appended and word == "--append-system-prompt-file" and i + 1 < len(sys.argv):
            try:
                with open(sys.argv[i + 1], "rb") as src, open(appended, "wb") as dst:
                    dst.write(src.read())
                with open(appended + ".mode", "w") as dst:
                    dst.write("%o" % (os.stat(sys.argv[i + 1]).st_mode & 0o777))
            except OSError as err:                 # said, so a row can tell it from "none was given"
                with open(appended + ".err", "w") as dst:
                    dst.write("%s: %s" % (sys.argv[i + 1], err))
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    while True:
        line = sys.stdin.readline()
        if not line:
            break
        said = os.environ.get("XWPE_STUB_HOST_STDIN")
        if said:                                   # what the editor sent as each turn
            with open(said, "a") as fh:
                fh.write(line)
        with open("t.c", "w") as fh:
            fh.write("int main(void){return 0;} /* HOSTWROTE */\\n")
        emit({"type": "system", "subtype": "init", "session_id": "mock-1"})
        emit({"type": "assistant", "message": {"content": [
            {"type": "text", "text": "Editing t.c now."},
            {"type": "tool_use", "name": "Write", "input": {"file_path": "t.c"}}]}})
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "edited t.c"})
''')


pytestmark = requires("enable-ai")


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _screen(s, drain=0.2):
    return "\n".join(s.display(drain=drain))


def _seen_within(s, needle, timeout):
    """Read the editor until the screen shows `needle`; False on timeout."""
    return wait_screen(s, needle, timeout)


def _seed_xwperc(tmp_path, lines):
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _start_agent(s, task, delay=1.0):
    s.key(ALT.AI); s.key("g")
    s.key(task); s.key("\r", delay=delay)


def _stub_claude(dir_, capture, reply, facts=None):
    """A fake `claude` on PATH: saves its argv to `capture`.argv, its stdin
    to `capture`, optionally its process facts to `facts`, and answers a
    success envelope whose result is `reply`."""
    d = os.path.join(dir_, "bin")
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, "claude")
    envelope = ('{"type":"result","subtype":"success","is_error":false,'
                '"result":"%s","session_id":"stub"}' % reply.replace("\n", "\\n"))
    body = "#!/bin/sh\n" + 'printf \'%s\\n\' "$@" > \'' + capture + ".argv'\n"
    if facts:
        body += PROCFACTS % {"out": facts}
    body += "cat > '" + capture + "'\n" + "printf '%s' '" + envelope + "'\n"
    with open(p, "w") as f:
        f.write(body)
    os.chmod(p, 0o755)
    return d


def _stub_git(dir_, facts):
    """A fake `git` on PATH that records its process facts then runs the
    real git, so the checkpoint behaves as usual and the spawn is seen."""
    d = os.path.join(dir_, "bin")
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, "git")
    with open(p, "w") as f:
        f.write("#!/bin/sh\n" + PROCFACTS % {"out": facts} + 'exec /usr/bin/git "$@"\n')
    os.chmod(p, 0o755)
    return d


def _stub_claude_as_host(tmp_path):
    """A `claude` on PATH that records argv (what the editor spawned for the
    hosted engine) and then speaks stream-json like HOST_MOCK."""
    mock = tmp_path / "host_mock.py"
    mock.write_text(HOST_MOCK)
    d = tmp_path / "bin"
    d.mkdir(exist_ok=True)
    p = d / "claude"
    p.write_text("#!/bin/sh\nprintf '%s\\n' \"$@\" > '" + str(tmp_path / "host.argv") + "'\n"
                 "exec python3 '" + str(mock) + "' \"$@\"\n")
    p.chmod(0o755)
    return str(d)


def _facts_fields(facts):
    d = {}
    for line in facts.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            d.setdefault(k.split()[0], v)
    return d


def _command_facts_ok(facts, want_fd0):
    """Own session (sid in {pid, ppid} -- a shell-run command's child sees its
    parent's pid as sid), no tty, fd0 as wanted, fd1 a pipe, fd2 pipe or
    /dev/null.  For the PROCFACTS format (a shell script), which names pid,
    sid AND ppid on one line."""
    d = _facts_fields(facts)
    pid_sid = next(l for l in facts.splitlines() if l.startswith("pid="))
    pid = int(pid_sid.split()[0].split("=")[1])
    sid = int(pid_sid.split()[1].split("=")[1])
    ppid = int(pid_sid.split()[2].split("=")[1])
    probs = []
    if sid not in (pid, ppid):
        probs.append("not its own session: pid=%d sid=%d ppid=%d" % (pid, sid, ppid))
    if "tty" in d and "not a tty" not in d["tty"]:
        probs.append("has a terminal: %s" % d["tty"])
    if want_fd0 not in d.get("fd0", ""):
        probs.append("fd0=%s" % d.get("fd0"))
    if "pipe" not in d.get("fd1", ""):
        probs.append("fd1=%s" % d.get("fd1"))
    if "pipe" not in d.get("fd2", "") and "/dev/null" not in d.get("fd2", ""):
        probs.append("fd2=%s" % d.get("fd2"))
    return probs


# The first process of a sandbox is a session leader of its own, and as the
# first process of a fresh process-id space it is pid 1 there.
SANDBOX_SESSION = 1
TERMINAL_DEVICES = ("/dev/pts/", "/dev/tty")


def _sandboxed_facts_ok(facts, editor_sid=None):
    """What a user needs of a program the editor runs inside its sandbox (the
    post-edit hook, the git calls): it leads no session of the editor's and
    holds no terminal.  Its session is not the editor's: it is its own or its
    parent's, or the sandbox's own (pid 1 of the sandbox leads it), or, with
    no sandbox (macOS), the session the editor's helper made for the start,
    which leads a shell that runs the hook one process further down; stdin is
    /dev/null; stdout and stderr are a pipe, a file of the sandbox or
    /dev/null, never a terminal.  For the PROCFACTS format.  @editor_sid is
    the session of the editor itself, which none of them may be in."""
    d = _facts_fields(facts)
    pid_sid = next(l for l in facts.splitlines() if l.startswith("pid="))
    pid = int(pid_sid.split()[0].split("=")[1])
    sid = int(pid_sid.split()[1].split("=")[1])
    ppid = int(pid_sid.split()[2].split("=")[1])
    probs = []
    if editor_sid is not None:
        if sid == editor_sid:
            probs.append("in the editor's own session: pid=%d sid=%d ppid=%d" % (pid, sid, ppid))
    elif sid not in (pid, ppid, SANDBOX_SESSION):
        probs.append("not its own session: pid=%d sid=%d ppid=%d" % (pid, sid, ppid))
    if "tty" in d and "not a tty" not in d["tty"]:
        probs.append("has a terminal: %s" % d["tty"])
    if "/dev/null" not in d.get("fd0", ""):
        probs.append("fd0=%s" % d.get("fd0"))
    for fd in ("fd1", "fd2"):
        if any(t in d.get(fd, "") for t in TERMINAL_DEVICES):
            probs.append("%s=%s" % (fd, d.get(fd)))
    return probs


def _host_facts_ok(facts, want_fd0):
    """What a user needs of the hosted engine: the editor's terminal signals
    (Ctrl-C, hangup on close) and job control never reach it, and it has no
    controlling terminal.  For HOST_MOCK's facts format ("pid=X sid=Y", a
    "ctty=" line, no ppid token): the engine runs in a pid namespace whose
    first process leads a new session, so it reports a session that is
    inside that namespace (its own init's, or its own).  A sid of 0 means the
    session was not made inside the sandbox: its leader is outside the pid
    namespace, whoever made it (the spawner's own setsid reads 0 too)."""
    d = _facts_fields(facts)
    pid_sid = next(l for l in facts.splitlines() if l.startswith("pid="))
    pid = int(pid_sid.split()[0].split("=")[1])
    sid = int(pid_sid.split()[1].split("=")[1])
    probs = []
    if sid <= 0:
        probs.append("session not made inside the sandbox: pid=%d sid=%d" % (pid, sid))
    if d.get("ctty", "").strip() != "none":
        probs.append("has a controlling terminal: ctty=%s" % d.get("ctty"))
    if want_fd0 not in d.get("fd0", ""):
        probs.append("fd0=%s" % d.get("fd0"))
    if "pipe" not in d.get("fd1", ""):
        probs.append("fd1=%s" % d.get("fd1"))
    if "pipe" not in d.get("fd2", "") and "/dev/null" not in d.get("fd2", ""):
        probs.append("fd2=%s" % d.get("fd2"))
    return probs


# @scenario SC-ai-agent-04
def test_preflight_ollama_unreachable_refuses_to_start(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
           "XWPE_AI_ENDPOINT": "http://127.0.0.1:9/", "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _start_agent(s, "x", delay=2.0)
        s._drain(1.5)
        rows = s.display()
    txt = _trace(tmp_path)
    text = "\n".join(rows)
    assert "Ollama not reachable at http://127.0.0.1:9/" in text, text
    assert "stream start" not in txt, txt


# @scenario SC-ai-agent-04
# @scenario SC-ai-runtime-06
def test_preflight_claudecli_missing_refuses_to_start(tmp_path):
    empty = tmp_path / "emptybin"
    empty.mkdir()
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "PATH": str(empty),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _start_agent(s, "x", delay=2.0)
        rows = s.display()
    txt = _trace(tmp_path)
    text = "\n".join(rows)
    assert "Claude Code CLI not found - install `claude` and log in (claude auth)" in text, text
    assert "stream start" not in txt, txt


def _claudecli_agent(tmp_path, policy):
    capture = str(tmp_path / "request.txt")
    facts = str(tmp_path / "claude.facts")
    bindir = _stub_claude(str(tmp_path), capture, "DONE ok", facts=facts)
    # The web switch is answered on: these cases assert what the dial puts on
    # the CLI's command line, and the web tools are pre-approved only while the
    # switch is on (tests/test_ai_claudecli_web.py owns both of its states).
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "sonnet",
           "XWPE_AI_POLICY": policy, "PATH": bindir + ":" + os.environ.get("PATH", ""),
           # The stub lives in the workspace, which an engine's PATH does not
           # trust: the seam names the one folder this row runs it from.
           "XWPE_AI_CONTAIN_PATH_ALLOW": bindir,
           "XWPE_AI_WEB": "1",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _start_agent(s, "look", delay=1.0)
        # Under auto the run is checkpointed and the review lists the stub's
        # own capture files (they live in the workdir): keep them and go on.
        if _seen_within(s, REVIEW_PROMPT, 6):
            s.key("a", delay=1.0)
        assert _seen_within(s, FOLLOWUP_LINE, 20), _screen(s)
        rows = _rows_with_history(s)
    argv = open(capture + ".argv").read().split("\n")
    return rows, argv, open(facts).read()


def _rows_with_history(s):
    """The pane's lines at the end of a run: the view pinned on the input
    row, then the pages PgUp brings back while the tip is not among them.
    The tip shown before the run, the header and the run's own lines are
    more than the pane holds once the hint lines are written at the first
    chat arm (and the review's Messages window has halved the pane), so the
    oldest lines are read the way a user reads them, with PgUp from the
    input row."""
    return pane_text_with_history(s, [TIP_LINE])


# @scenario SC-ai-agent-23
@requires("enable-ai-agent-host")
def test_claudecli_text_only_under_auto_with_tip(tmp_path):
    rows, argv, facts = _claudecli_agent(tmp_path, "auto")
    text = "\n".join(rows)
    assert "--disallowedTools" in argv and "Bash" in argv and "Write" in argv, argv
    assert "--allowedTools" in argv and "WebSearch" in argv and "WebFetch" in argv, argv
    assert "--dangerously-skip-permissions" not in argv, argv
    assert "--permission-mode" not in argv, argv
    assert TIP_LINE in text, text


# @scenario SC-ai-agent-23
def test_claudecli_text_only_under_ask_no_tip(tmp_path):
    rows, argv, facts = _claudecli_agent(tmp_path, "ask")
    text = "\n".join(rows)
    assert "--disallowedTools" in argv and "Bash" in argv, argv
    assert "[tip]" not in text, text


# @scenario SC-ai-agent-47
def test_claudecli_spawn_is_its_own_session_with_no_terminal(tmp_path):
    rows, argv, facts = _claudecli_agent(tmp_path, "ask")
    probs = _command_facts_ok(facts, "pipe")
    assert not probs, probs


# @scenario SC-ai-agent-47
def test_hook_and_git_checkpoint_spawns_are_their_own_session(tmp_path, tmp_path_factory):
    hookfacts = str(tmp_path / "hook.facts")
    gitfacts = str(tmp_path / "git.facts")
    hook = tmp_path / "hook.sh"
    hook.write_text("#!/bin/sh\n" + (PROCFACTS % {"out": hookfacts}))
    hook.chmod(0o755)
    # The editor pins its git and never takes one from the workspace: the
    # recording stub sits in a folder of its own beside the workspace on PATH.
    bindir = _stub_git(str(tmp_path_factory.mktemp("gitstub")), gitfacts)
    _seed_xwperc(tmp_path, ["AIEditHook : %s" % hook])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "TOOL write_file a.txt\nAAA\n@@END@@TURN@@DONE ok",
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "PATH": bindir + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _start_agent(s, "write", delay=1.0)
        assert _seen_within(s, REVIEW_PROMPT, 20), _screen(s)
        s.key("a", delay=1.0)
        assert _seen_within(s, FOLLOWUP_LINE, 10), _screen(s)
        editor_sid = os.getsid(s.proc.pid)
    hf =open(hookfacts).read() if os.path.exists(hookfacts) else ""
    gf = open(gitfacts).read() if os.path.exists(gitfacts) else ""
    assert hf, "the hook never ran"
    assert gf, "git was never spawned for the checkpoint"
    assert not _sandboxed_facts_ok(hf, editor_sid), _sandboxed_facts_ok(hf, editor_sid)
    # A file may hold several spawns (the editor asks git more than once).
    for one in ("\n" + gf).split("\npid=")[1:]:
        assert not _sandboxed_facts_ok("pid=" + one, editor_sid), _sandboxed_facts_ok("pid=" + one, editor_sid)


def _assert_web_denied(argv):
    """The hosted CLI must be told not to use its web tools while the web
    switch is not on.  The list holds even where the CLI would not ask, so it
    is stated at every dial as well as answered by the permission callback.
    @argv is one argument per element, as the stub recorded them."""
    shown = " ".join(argv)
    assert "--disallowedTools" in argv, \
        "no web denial with the switch unanswered:\n" + shown
    after = argv[argv.index("--disallowedTools") + 1:]
    assert "WebSearch" in after and "WebFetch" in after, shown


def _host_run(tmp_path, policy, end_session=False, web=None, files=None, more_env=None):
    bindir = _stub_claude_as_host(tmp_path)
    facts = str(tmp_path / "host.facts")
    for name, text in (files or {}).items():
        (tmp_path / name).write_text(text)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_POLICY": policy, "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XWPE_STUB_HOST_STDIN": str(tmp_path / "host.stdin"),
           "XWPE_STUB_HOST_APPENDED": str(tmp_path / "host.appended"), **(more_env or {}),
           "PATH": bindir + ":" + os.environ.get("PATH", ""), "XWPE_STUB_HOST_FACTS": facts,
           # The stub lives in the workspace, which an engine's PATH does not
           # trust, and it reads XWPE_STUB_HOST_FACTS from its environment:
           # the two seams name the one folder and the stub prefix this row needs.
           "XWPE_AI_CONTAIN_PATH_ALLOW": bindir,
           "XWPE_AI_CONTAIN_PASS_ENV": "XWPE_STUB_"}
    # No XWPE_AI_WEB unless a case asks for one, so the default run has the
    # switch unanswered, which is what a user meets on a first launch.
    if web is not None:
        env["XWPE_AI_WEB"] = web
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("edit t.c"); s.key("\r", delay=1.0)
        assert _seen_within(s, "edited t.c", 15), _screen(s)
        s._drain(1.0)
        rows = s.display()
        review = None; ended = None
        if end_session:
            s.key(ALT.AI); s.key("g"); s._drain(0.5)
            s.key(chr(27), delay=1.0)      # Esc at the prompt ends the session
            if _seen_within(s, REVIEW_PROMPT, 8):
                # The review lists the written file by its full path in the
                # Messages window, an ordinary editor window cut at its border
                # once it shares the strip with the pane: read it with the
                # terminal widened, as a user with a long path would widen it.
                s.resize(WIDE_COLS, WIDE_ROWS)
                review = s.display()
                s.open_question_by_key()       # he asked for the end of the session: the review takes no letter before
                s.key("a", delay=1.0)
            # The end is said before the review, whose rows (a full path each) push it
            # above the view in a folder with a long name: read back to it.
            ended = pane_text_with_history(s, ["[agent] Claude Code session ended"])
    argv = open(str(tmp_path / "host.argv")).read().split("\n")
    hf = open(facts).read() if os.path.exists(facts) else ""
    return rows, argv, hf, review, ended


# @scenario SC-ai-agent-47
@requires("enable-ai-agent-host")
def test_hosted_engine_spawn_is_its_own_session_with_no_terminal(tmp_path):
    rows, argv, hf, _, _ = _host_run(tmp_path, "ask")
    probs = _host_facts_ok(hf, "pipe")
    assert not probs, probs


# @scenario SC-ai-agent-50
@requires("enable-ai-agent-host")
def test_hosted_engine_argv_under_ask(tmp_path):
    rows, argv, hf, _, _ = _host_run(tmp_path, "ask")
    # The installed CLI has no "default" mode; its modes are acceptEdits, auto,
    # bypassPermissions, manual, dontAsk and plan, and manual is the one that
    # asks about everything.
    assert argv[argv.index("--permission-mode") + 1] == "manual", argv
    assert "--permission-prompts" in argv and "host" in argv, argv
    assert "--permission-prompt-tool" in argv and "stdio" in argv, argv
    assert "--dangerously-skip-permissions" not in argv, argv
    _assert_web_denied(argv)


# @scenario SC-ai-agent-50
@requires("enable-ai-agent-host")
def test_hosted_engine_argv_under_edits(tmp_path):
    rows, argv, hf, _, _ = _host_run(tmp_path, "edits")
    # The CLI asks about every edit, so the editor can copy the file before it says yes.
    assert argv[argv.index("--permission-mode") + 1] == "manual", argv
    assert "acceptEdits" not in argv, argv
    assert "--permission-prompts" in argv and "--permission-prompt-tool" in argv, argv
    assert "--dangerously-skip-permissions" not in argv
    _assert_web_denied(argv)


# @scenario SC-ai-agent-50
@requires("enable-ai-agent-host")
def test_hosted_engine_argv_under_auto(tmp_path):
    rows, argv, hf, _, _ = _host_run(tmp_path, "auto")
    # Auto does not ask the CLI to skip its checks: the CLI asks about every
    # tool (manual) with its prompts routed to the editor, which answers what
    # is inside the workspace at once, after it has copied a file it is about
    # to be written, and asks beyond it.
    assert "--dangerously-skip-permissions" not in argv, argv
    assert argv[argv.index("--permission-mode") + 1] == "manual", argv
    assert "--permission-prompts" in argv and "--permission-prompt-tool" in argv, argv
    _assert_web_denied(argv)


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
def test_hosted_engine_reads_only_the_users_own_settings(tmp_path, policy):
    """The folder's settings files (.claude/settings.json, settings.local.json) are not a source of
    the hosted engine's rules: an allow rule there would let it write without asking the editor,
    which has to copy the file first.  The one source left is the user's own (`user` is a value the
    CLI's reference documents for a comma separated list of user, project and local).  No engine is
    started: the argv is what the editor controls, and this stand-in records it."""
    rows, argv, hf, _, _ = _host_run(tmp_path, policy)
    assert "--setting-sources" in argv, argv
    assert argv[argv.index("--setting-sources") + 1] == "user", argv
    assert "project" not in argv and "local" not in argv, argv


# @scenario SC-ai-agent-138
@requires("enable-ai")
def test_the_chat_cli_reads_only_the_users_own_settings_too(tmp_path):
    """The chat's `claude -p` takes the same words from the same function, before any variadic flag."""
    rows, argv, facts = _claudecli_agent(tmp_path, "ask")
    assert "--setting-sources" in argv, argv
    assert argv[argv.index("--setting-sources") + 1] == "user", argv
    assert argv.index("--setting-sources") < argv.index("--disallowedTools"), argv


# @scenario SC-ai-agent-138
@requires("enable-ai")
def test_the_chat_cli_starts_without_the_users_mcp_servers_and_commands(tmp_path):
    """`claude -p` cannot ask, so an MCP server of the user's settings would act with nobody asked.
    The hosted engine is started with the same two words, from the same function."""
    rows, argv, facts = _claudecli_agent(tmp_path, "ask")
    for word in ("--strict-mcp-config", "--disable-slash-commands"):
        assert argv.count(word) == 1, (word, argv)
        assert argv.index(word) < argv.index("--disallowedTools"), argv


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
def test_the_hosted_engine_starts_without_the_users_mcp_servers_and_commands(tmp_path):
    rows, argv, hf, _, _ = _host_run(tmp_path, "auto")
    for word in ("--strict-mcp-config", "--disable-slash-commands"):
        assert argv.count(word) == 1, (word, argv)


def _first_turn_sent(tmp_path):
    """The text of the first user turn the stand-in engine was sent."""
    return open(str(tmp_path / "host.stdin")).readline()


def _appended(tmp_path):
    """(the text the stand-in engine read from its --append-system-prompt-file, the file's mode), or
    (None, None) when it was given none."""
    path = tmp_path / "host.appended"
    if not path.exists():
        return None, None
    return path.read_bytes().decode("utf-8"), (tmp_path / "host.appended.mode").read_text()   # strict: a cut mid-character is an error


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("files, named, other", [
    ({"CLAUDE.md": "CLAUDEMDRULE use tabs\n"}, "CLAUDE.md", "AGENTSRULE"),
    ({"CLAUDE.md": "CLAUDEMDRULE use tabs\n", "AGENTS.md": "AGENTSRULE no tabs\n"}, "CLAUDE.md", "AGENTSRULE"),
    ({".xwpe-ai.md": "XWPERULE own\n", "CLAUDE.md": "CLAUDEMDRULE\n"}, ".xwpe-ai.md", "CLAUDEMDRULE"),
    ({"AGENTS.md": "AGENTSRULE no tabs\n"}, "AGENTS.md", "CLAUDEMDRULE"),
])
def test_hosted_engine_is_given_the_project_instructions_as_system_text(tmp_path, files, named, other):
    """The engine no longer reads the folder's own files (it reads the user's settings only), so the
    editor gives it the one file that applies as added system text, from a file of the run's own folder
    (0600, never an argument a process list shows), and the user's task is sent as typed."""
    rows, argv, hf, _, _ = _host_run(tmp_path, "ask", files=files)
    text, mode = _appended(tmp_path)
    assert text is not None, "the engine was given no file:\n" + " ".join(argv)
    assert text.startswith("These are the instructions of the project, from its %s file." % named), text
    assert "RULE" in text and other not in text, text
    assert "tool list" not in text and "PROJECT INSTRUCTIONS" not in text, text
    assert mode.strip() == "600", mode
    assert not any("RULE" in word for word in argv), "the text is in the argument list:\n" + " ".join(argv)
    assert _first_turn_sent(tmp_path).count("edit t.c") == 1 and "RULE" not in _first_turn_sent(tmp_path)
    assert "project memory %s bytes=" % named in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
def test_hosted_project_instructions_off_means_none_for_this_engine_too(tmp_path):
    rows, argv, hf, _, _ = _host_run(tmp_path, "ask", files={"AGENTS.md": "AGENTSRULE\n"},
                                     more_env={"XWPE_AI_PROJECT_INSTRUCTIONS": "off"})
    assert "--append-system-prompt-file" not in argv, argv
    assert _appended(tmp_path)[0] is None


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
def test_hosted_project_instructions_go_whole_up_to_the_ceiling(tmp_path):
    """The engine read the file whole, so a file well past the editor's own bound of 4095 bytes goes whole."""
    body = "".join("rule line %05d\n" % n for n in range(2000))        # 32000 bytes
    _host_run(tmp_path, "ask", files={"AGENTS.md": body})
    text, _ = _appended(tmp_path)
    assert body in text, "the file was cut:\n" + text[-200:]


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("how", ["file", "environment"])
def test_hosted_project_instructions_keep_a_bound_the_user_set_to_the_default_number(tmp_path, how):
    """Whether the user named the bound is read from where he named it (his file, the environment),
    never from the number: 4095 written by hand is a bound, and the file is cut at it."""
    body = "".join("rule line %05d\n" % n for n in range(2000))
    more = {}
    if how == "file":
        cfg = tmp_path / ".config" / "xwpe"
        cfg.mkdir(parents=True)
        (cfg / "xwperc").write_text("[Programming]\nAIProjectInstructionsMax : 4095\n")
    else:
        more["XWPE_AI_PROJECT_INSTRUCTIONS_MAX"] = "4095"
    _host_run(tmp_path, "ask", files={"AGENTS.md": body}, more_env=more)
    text, _ = _appended(tmp_path)
    assert "rule line 00010" in text and "rule line 01999" not in text, text[-200:]


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("bound", ["1001", "1002", "1003"])
def test_a_cut_of_the_project_instructions_falls_on_a_whole_character(tmp_path, bound):
    """Two-byte letters, so an odd bound (and with it some three-byte one) falls inside a character:
    the text the engine reads is whole characters, the cut moved back to the last one."""
    body = "\u00e9\u20ac" * 1500 + "\n"
    _host_run(tmp_path, "ask", files={"AGENTS.md": body}, more_env={"XWPE_AI_PROJECT_INSTRUCTIONS_MAX": bound})
    text, _ = _appended(tmp_path)           # decoded strictly: a half character raises here
    assert "\ufffd" not in text and text.rstrip("\n").endswith(("\u00e9", "\u20ac")), text[-40:]
    said = [l for l in _trace(tmp_path).splitlines() if "pane: [agent] project instructions" in l]
    assert said and "cut at %s;" % bound in said[0], _trace(tmp_path)


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
def test_a_nul_byte_in_the_project_instructions_is_said_and_the_text_ends_there(tmp_path):
    _host_run(tmp_path, "ask", files={"AGENTS.md": "rule one\nrule two\n\0rule three\n"})
    text, _ = _appended(tmp_path)
    assert "rule two" in text and "rule three" not in text, text
    said = [l for l in _trace(tmp_path).splitlines() if "pane: [agent] AGENTS.md holds a NUL byte" in l]
    assert said and "after 18 bytes" in said[0], _trace(tmp_path)


# @scenario SC-ai-agent-138
@requires("enable-ai-agent-host")
def test_hosted_project_instructions_keep_the_bound_the_user_set_and_say_the_cut(tmp_path):
    body = "".join("rule line %05d\n" % n for n in range(2000))
    rows, argv, hf, _, _ = _host_run(tmp_path, "ask", files={"AGENTS.md": body},
                                     more_env={"XWPE_AI_PROJECT_INSTRUCTIONS_MAX": "1000"})
    text, _ = _appended(tmp_path)
    assert "rule line 00010" in text and "rule line 01999" not in text, text[-200:]
    said = [l for l in _trace(tmp_path).splitlines() if "pane: [agent] project instructions" in l]
    assert said and "AGENTS.md (32000 bytes, cut at 1000;" in said[0], _trace(tmp_path)


# @scenario SC-ai-agent-50
@requires("enable-ai-agent-host")
def test_hosted_engine_argv_opens_the_web_once_the_switch_is_on(tmp_path):
    """The other side of the switch: with it answered on, the hosted CLI is
    launched with no web denial, and the dial alone decides whether the editor
    is asked first."""
    rows, argv, hf, _, _ = _host_run(tmp_path, "auto", web="1")
    assert "--disallowedTools" not in argv and "WebFetch" not in argv, \
        "the web stayed denied with the switch on:\n" + " ".join(argv)


# @scenario SC-ai-agent-53
@requires("enable-ai-agent-host")
def test_hosted_session_end_at_the_prompt_reviews_then_says_so(tmp_path):
    rows, argv, hf, review, ended = _host_run(tmp_path, "ask", end_session=True)
    assert review is not None, "no review although the engine wrote t.c"
    # the row names the file by its path under the workspace root, so a
    # changeset written from the root reads "t.c:1:", not the absolute path
    assert "AI changeset:" in "\n".join(review) and "t.c:1: [AI]" in "\n".join(review), "\n".join(review)
    assert "[agent] Claude Code session ended" in "\n".join(ended), "\n".join(ended)


# @scenario SC-ai-agent-139
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("body, status", [("exit 3", "exit status 3"), ("kill -9 $$", "exit status 137|killed by signal 9"),
                          ("exit 0", "exit status 0")])
def test_hosted_engine_that_ends_at_its_start_says_so_with_its_status_and_the_option_hint(tmp_path, body, status):
    """An engine that ends before it writes a word (a version that does not know an option the editor
    gives it ends so, with its complaint on the stderr the editor does not show) was told as "session
    ended", with no reason.  The line now names the status and that the version may not know an option."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    program = bindir / "claude"
    program.write_text("#!/bin/sh\n%s\n" % body)
    program.chmod(0o755)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "PATH": str(bindir) + ":" + os.environ.get("PATH", ""), "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("hello"); s.key("\r", delay=0.5)
        reported = wait_until(s, lambda: "host end notice=" in _trace(tmp_path), 20,
                              what="the end of the session to be reported")
        text = " ".join("\n".join(pane_text_with_history(
            s, ["ended at its start with no word of its own",
                "may not know an option the editor gives it"])).split())
    trace = _trace(tmp_path)
    assert reported, "the end of the session was never reported:\n" + trace
    assert "ended at its start with no word of its own" in text, text
    assert "may not know an option the editor gives it" in text, text
    # the status is a parameter of the row: read from the notice the pane was given.  A program that kills
    # itself is said as the shell of the sandbox reports it (exit status 137) where there is a sandbox, and as
    # the system reports it where the editor starts the program itself (killed by signal 9, macOS).
    assert any("no word of its own (%s)" % one in trace for one in status.split("|")), trace


# @scenario SC-ai-agent-53
@requires("enable-ai-agent-host")
def test_hosted_unexecutable_command_is_reported_as_not_run_whichever_the_editor_learns_first(tmp_path):
    # An absolute path that names no program, inside the row's own scratch:
    # the tool farm accepts a path there and nothing outside it.
    missing_program = str(tmp_path / "no-such-dir" / "agent-binary")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XWPE_AI_HOST_CMD": missing_program}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("hello"); s.key("\r", delay=0.5)
        reported = wait_until(s, lambda: "host end notice=" in _trace(tmp_path), 20,
                              what="the end of the session to be reported")
        text = "\n".join(pane_text_with_history(s, [NOT_RUNNABLE]))
    # The hang-up of the program and the failed send are two ways of seeing
    # the same exit, so both are told in the same words, whichever comes first.
    assert reported, "the end of the session was never reported:\n" + _trace(tmp_path)
    assert NOT_RUNNABLE in text, "the pane never said the program was not found:\n" + text
    assert "send failed" not in text and "session ended" not in text, \
        "the exit of a program that is not there was told as an ordinary end:\n" + text
