"""What the sandbox rows share: a command run as the model's `run_command`,
and the probe program put where the command can read it.

A row never trusts that the sandbox exists: it declares needs("fact:namespaces")
and the owner of the host facts (tests/host_tools.py) asks the way the editor
does (bwrap from the system folders, run once).  A machine that cannot gives a
skip that names why, never a pass.  A row that must be red
on a tree without the sandbox is written so that the breach, not the refusal,
is what makes it fail: each row creates the thing it probes (its own socket,
its own folder with a marker file) and asserts the command cannot reach it.
"""
import os
import shutil
import sys

import tool_result
from host_tools import fact_holds   # the host facts' owner asks, once
from wpe_driver import WpeSession, ALT, wait_until, answer_yes_to_questions

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE_SRC = os.path.join(HERE, "contain_probe.py")
PROBE_NAME = "contain_probe.py"
GIT_MARK = "[git] "                        # a command marked as git work starts with it
NET_MARK = "[net] "                        # a command marked as needing the network: after a read it asks once
NET_QUESTION = "taint asks command"        # the AI trace's line for that question
SEED = "int main(void){return 0;}\n"
RUN_TIMEOUT_S = 25      # on an idle machine; wait_until stretches it
MARKER = "xwpe-sandbox-marker-6d2f"
FORCE_VARIABLE = "XWPE_TEST_CONTAIN_FORCE"   # the suite's own word for the editor's seam


def sandbox_word_expected():
    """The pane header's word on this machine for the mock backend."""
    return "contained" if fact_holds("namespaces") else "UNCONTAINED"


def agent_env(tmp_path, reply, **extra):
    """The environment of an editor whose mock agent runs @reply."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
    # The red proof of the end-ladder rows: a run of the suite with this set
    # (naive-pid1) takes the helper away, and those rows must turn red.
    force = os.environ.get(FORCE_VARIABLE)
    if force:
        env["XWPE_AI_CONTAIN_FORCE"] = force
    env.update(extra)
    return env


# What the helper writes on its channel (we_contain_proto.h): one int per word.
CHANNEL_WORD_BYTES = 4
CHANNEL_READ_MAX = 16               # STARTED and the end word, with room
STARTED_FLAG = 0x10000000           # the program was executed
NORUN_FLAG = 0x20000000             # it could not be: the low bits are the errno
REFUSED_FLAG = 0x40000000           # the restrictions could not be held: the low bits are the holds
NORUN_ERRNO_MASK = 0xffff


def channel_words(data):
    """The words in the bytes the helper wrote, in order."""
    return [int.from_bytes(data[i:i + CHANNEL_WORD_BYTES], "little", signed=True)
            for i in range(0, len(data) - CHANNEL_WORD_BYTES + 1, CHANNEL_WORD_BYTES)]


def channel_status(data):
    """The helper's last word on the channel: the command's wait status, or the
    refused or not-run word.  None when it wrote nothing, or only that the
    command started (the helper was ended before it could say how it ended)."""
    words = channel_words(data)
    if not words or words[-1] & STARTED_FLAG:
        return None
    return words[-1]


def read_text(path):
    try:
        return path.read_text()
    except OSError:
        return ""


def install_probe(workspace):
    """Put the probe where a command in the workspace can run it; its path."""
    dest = os.path.join(str(workspace), PROBE_NAME)
    shutil.copyfile(PROBE_SRC, dest)
    return dest


def wait_until_done(s, trace_path):
    """Drain the editor until its trace says the run is done."""
    return wait_until(s, lambda: "agent done" in read_text(trace_path), RUN_TIMEOUT_S,
                      what="the run to be done")


def start_owned(argv, stdio, stdin_fd=None, text=False):
    """Start @argv through the owner with the pipes @stdio says and return
    the process: its end is on the row's ledger, so a helper or a witness a
    row forgot is ended and named."""
    import gui_owner
    owner = gui_owner.current()
    home = owner.tool_home()
    return owner.launch(list(argv), gui_owner.tool_env(), home, home, "tool",
                        os.path.basename(str(argv[0])), stdio=stdio,
                        stdin_fd=stdin_fd, text=text).proc


def run_commands(tmp_path, commands, env_extra=None, workspace=None, session=None):
    """Run each shell command as the model's `run_command`, one after the
    other, and return what each wrote (stdout and stderr), in order.

    @tmp_path: the row's folder, where the outputs and the trace go;
    @commands: shell command texts without a newline or "@@";
    @env_extra: more variables for the editor (HOME apart from the workspace
    is one); @workspace: the editor's folder (default @tmp_path);
    @session: a callable run inside the live session after the commands ran
    (the editor and its pid are still there), or None."""
    workspace = workspace or tmp_path
    # The outputs are in the workspace: it is the one place a sandboxed command can write.
    outs = [type(tmp_path)(str(workspace)) / ("cmd%d.out" % i) for i in range(len(commands))]
    turns = ["TOOL run_command %s(%s) > %s 2>&1" % (marked_command(c) + (o,)) for c, o in zip(commands, outs)]
    trace, finished = run_turns(tmp_path, turns, env_extra, workspace, session, questions=questions_owed(commands),
                                review_files=len(outs))
    return [read_text(o) for o in outs], trace, finished


def marked_command(command):
    """(the mark the command starts with, the command without it); the mark is "" for a plain command."""
    for mark in (GIT_MARK, NET_MARK):
        if command.startswith(mark):
            return mark, command[len(mark):]
    return "", command


def questions_owed(commands):
    """How many network questions @commands put to the user: once the assistant has read the output of a
    command, each later command marked [net] asks (the first command runs before anything was read)."""
    return sum(1 for c in commands[1:] if c.startswith(NET_MARK))


def answer_net_questions(s, trace_path, expected):
    """Answer yes to each of the @expected questions of marked commands, when it is on the screen and takes a
    plain key (the editor's own quiet second, not a sleep).  A question that does not come fails here."""
    answer_yes_to_questions(s, trace_path, NET_QUESTION, expected, RUN_TIMEOUT_S)


REVIEW_KEYS = "a = keep all"        # the review's keys, on the screen while it is open
# The trace's words about the end of a turn.  The editor looks at what the run changed after it says the run is
# done, and then asks, or asks nothing when the look found nothing.
CHECKPOINT_TAKEN = "agent checkpoint before the first step that can write"
RUN_DONE = "agent done"
QUESTION_WAITS = "question waits for the user"
NOTHING_CHANGED = "changeset looked n=0 unknown=0"


def after_the_run(trace_path):
    """The trace from where the run said it was done; all of it for a run that says so in no such words."""
    return read_text(trace_path).rpartition(RUN_DONE)[2]


def review_is_owed(s, trace_path):
    """Wait for the turn's end and say whether it left a question for the user.  A run that took no checkpoint
    changed nothing and ends with neither."""
    from wpe_driver import wait_until
    trace = read_text(trace_path)
    if CHECKPOINT_TAKEN not in trace and QUESTION_WAITS not in trace:
        return False
    ends = (QUESTION_WAITS, NOTHING_CHANGED)
    assert wait_until(s, lambda: any(end in after_the_run(trace_path) for end in ends), RUN_TIMEOUT_S,
                      what="the review of the run, or its look that found no change"), read_text(trace_path)[-600:]
    return QUESTION_WAITS in after_the_run(trace_path)


def see_the_review(s, trace_path, files):
    """Answer the review the run owes with `a` (keep every change), once the editor says it waits and it lists
    at least the @files files the row's own commands write: a review nobody saw is shown at the next start in
    the same workspace, ahead of the next task.  A review of fewer files than the row's outputs is not the
    row's own and is not answered (the row meets it and fails); a run that left none leaves nothing to answer."""
    from wpe_driver import open_the_waiting_question, wait_review_answerable
    import re
    if not review_is_owed(s, trace_path):
        return
    wait_review_answerable(s, trace_path)
    listed = re.findall(r"changeset n=(\d+)", read_text(trace_path))
    if not listed:
        return                      # the review was empty: nothing waits to be answered
    assert int(listed[-1]) >= files, \
        "the run left a review of %s files where the row's commands change at least %d:\n%s" % (
            listed[-1], files, read_text(trace_path)[-600:])
    if REVIEW_KEYS not in "\n".join(s.display(drain=0.3)):
        open_the_waiting_question(s)        # it waits for Alt-A O when a key was pressed since the request
    s.key("a", delay=0.8)


def run_turns(tmp_path, turns, env_extra, workspace, session=None, before=None, questions=0, review_files=None):
    """Run the mock agent through @turns (tool lines) and then DONE.

    @before: a callable run in the live session before the assistant is asked (a dialog the row
    drives first); @questions: how many network questions the turns put, each answered yes.  Returns (the AI trace's text, whether the run finished).  The one place a
    session of run_commands and run_for_results is made."""
    turns = list(turns) + ["DONE ran %d commands" % len(turns)]
    env = agent_env(tmp_path, "@@TURN@@".join(turns), **(env_extra or {}))
    trace = tmp_path / "ai.trace"
    with WpeSession(str(workspace), SEED, env_extra=env) as s:
        if before:
            before(s)
        s.key(ALT.AI); s.key("g")
        s.key("run them"); s.key("\r", delay=0.4)
        answer_net_questions(s, trace, questions)
        finished = wait_until_done(s, trace)
        if session:
            session(s)
        if finished and review_files is not None:
            see_the_review(s, trace, review_files)
    return read_text(trace), finished


# The head of a result, labelled or plain, is tests/tool_result.py's.
MOCK_REQUEST_HEAD = "mock request bytes="


# The row clock's budget is by the number of sandboxed steps a row makes: every
# tool start of the trace is a sandbox start, 0.14 s alone and 1.5 s beside
# other work (four rows at once, read in the traces of a loaded run), and the
# budget is twice that so a loaded machine is not cut.
SANDBOX_STEP_S = 1.5
BUDGET_HEADROOM = 2


def steps_budget(steps):
    """The row clock's seconds at wait scale 1 for a row of @steps sandboxed steps."""
    return steps * SANDBOX_STEP_S * BUDGET_HEADROOM


def unescape_trace(text):
    """Undo the trace's one-line escaping ("\\\\" and "\\n")."""
    out = []
    i = 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text):
            out.append("\n" if text[i + 1] == "n" else text[i + 1])
            i += 2
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def tool_results(trace):
    """What each command's tool result said to the model, from the AI trace.

    The mock backend traces the last message of every request whole on one
    line, so the result a command gave the model is read as the editor built
    it: the sentence after "TOOL RESULT:", in the order the commands ran."""
    results = []
    for line in trace.splitlines():
        if MOCK_REQUEST_HEAD not in line or tool_result.TRACE_HEAD not in line:
            continue
        message = line.split("last=", 1)[1]
        head = tool_result.HEAD.match(message)
        if head:
            body = unescape_trace(message[head.end():])
            results.append(body[1:] if body.startswith("\n") else body)
    return results


def run_for_results(tmp_path, commands, env_extra=None, workspace=None, before=None, session=None):
    """Run each shell command as the model's `run_command` and return what the
    model was told of each (the tool result), the AI trace and whether the run finished.

    Unlike run_commands, the command's streams are not redirected: the result is
    what the editor's capture holds, which is where a sandbox program's own
    words would show up."""
    workspace = workspace or tmp_path
    turns = ["TOOL run_command %s%s" % marked_command(c) for c in commands]
    trace, finished = run_turns(tmp_path, turns, env_extra, workspace, session=session, before=before,
                                questions=questions_owed(commands))
    return tool_results(trace), trace, finished


class ProbeAnswers(dict):
    """The probe's answers; asking for a line it did not print fails the row
    with the probe's whole output, so a probe that died of a refusal (a
    traceback, no line at all) is read at once and not as a bare KeyError."""

    def __init__(self, text):
        super().__init__()
        self.text = text

    def __missing__(self, key):
        raise AssertionError("the probe printed no line for %r; it printed:\n%s" % (key, self.text))


def probe_lines(text):
    """The probe's answers in @text as {"kind target": "word detail"}."""
    answers = ProbeAnswers(text)
    for line in text.splitlines():
        if ": " not in line:
            continue
        head, tail = line.split(": ", 1)
        answers[head] = tail
    return answers


EMPTIED_FOLDERS = ("/tmp", "/var/tmp", "/run", "/dev")   # what the hosted command's view empties
HOME_BASE_ENV = "XWPE_TEST_HOME_BASE"
HOME_BASE_BELOW_TREE = "_host_home"                          # below tests/, ignored by git, not shipped
NO_HOME_OUTSIDE = "no home outside the folders the sandbox empties (set XWPE_TEST_HOME_BASE)"


def _in_emptied(path):
    real = os.path.realpath(path)
    return any(real == f or real.startswith(f + "/") for f in EMPTIED_FOLDERS)


def home_outside_emptied(request):
    """A fresh folder for a row's HOME that the hosted command's view does not empty.

    The view empties /tmp, /var/tmp and /run, so a home made by tmp_path is hidden
    anyway and a row about the empty home passes without the home being emptied.
    The base is $XWPE_TEST_HOME_BASE, else tests/_host_home in the build tree; a base
    inside an emptied folder skips the row with one fixed reason.  The folder is
    removed by its exact path when the row ends.
    """
    import tempfile
    import pytest

    base = os.environ.get(HOME_BASE_ENV) or os.path.join(HERE, HOME_BASE_BELOW_TREE)
    if _in_emptied(base):
        pytest.skip(NO_HOME_OUTSIDE)     # a tree under an emptied folder and no base of the row's own: no folder is made in the real home
    os.makedirs(base, exist_ok=True)
    path = tempfile.mkdtemp(prefix="home-", dir=base)
    request.addfinalizer(lambda: shutil.rmtree(path, ignore_errors=True))
    return path


def stand_in_python():
    """The Python for a stand-in program that starts inside a sandbox.

    The view empties /tmp, and a suite may run from a virtual environment made
    there, whose own python the sandbox then cannot find.  A stand-in needs the
    standard library only, so it takes the interpreter behind the environment.
    """
    return os.path.realpath(getattr(sys, "_base_executable", None) or sys.executable)


def python_command(workspace, *args):
    """The shell command that runs one probe."""
    quoted = " ".join("'%s'" % a for a in args)
    return "python3 '%s/%s' %s" % (workspace, PROBE_NAME, quoted)
