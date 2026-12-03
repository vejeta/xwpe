"""What the sandbox rows share: a command run as the model's `run_command`,
the probe program put where the command can read it, and the question whether
this machine can give a namespace at all.

A row never trusts that the sandbox exists: `namespaces_available()` asks the
way the editor does (bwrap from the system folders, run once), and a machine
that cannot gives a skip that names why, never a pass.  A row that must be red
on a tree without the sandbox is written so that the breach, not the refusal,
is what makes it fail: each row creates the thing it probes (its own socket,
its own folder with a marker file) and asserts the command cannot reach it.
"""
import os
import shutil
import subprocess
import sys

from wpe_driver import WpeSession, ALT, assistant_build, wait_until

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE_SRC = os.path.join(HERE, "contain_probe.py")
PROBE_NAME = "contain_probe.py"
GIT_MARK = "[git] "                        # a command marked as git work starts with it
SEED = "int main(void){return 0;}\n"
RUN_TIMEOUT_S = 25      # on an idle machine; wait_until stretches it
MARKER = "xwpe-sandbox-marker-6d2f"
WRAPPER_DIRS = ("/usr/bin", "/bin")
TRUE_PROGRAM = "/usr/bin/true"
SYSTEM_BINDS = ("/usr", "/etc", "/bin", "/lib", "/lib64", "/sbin")
FORCE_VARIABLE = "XWPE_TEST_CONTAIN_FORCE"   # the suite's own word for the editor's seam


def _wrapper(name):
    for d in WRAPPER_DIRS:
        path = os.path.join(d, name)
        if os.access(path, os.X_OK):
            return path
    return None


def namespaces_available():
    """(True, "") when this machine starts a sandbox the way the editor asks
    for one, else (False, why)."""
    bwrap = _wrapper("bwrap")
    if not bwrap:
        return False, "bubblewrap is not installed"
    argv = [bwrap, "--unshare-user", "--unshare-pid", "--unshare-ipc", "--unshare-uts",
            "--unshare-net", "--die-with-parent", "--cap-drop", "ALL"]
    for d in SYSTEM_BINDS:
        if os.path.exists(d):
            argv += ["--ro-bind", d, d]
    argv += ["--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp", TRUE_PROGRAM]
    try:
        done = subprocess.run(argv, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                              timeout=20, check=False)
    except (OSError, subprocess.TimeoutExpired) as exc:
        return False, "bwrap did not run: %s" % exc
    if done.returncode != 0:
        why = done.stderr.decode("utf-8", "replace").strip().splitlines()
        sysctl = _sysctl_note()
        return False, "bwrap refused a user namespace%s: %s" % (
            sysctl, why[-1] if why else "no message")
    return True, ""


def _sysctl_note():
    """The sysctl that explains a refused namespace, when one of them does."""
    for path in ("/proc/sys/kernel/unprivileged_userns_clone",
                 "/proc/sys/kernel/apparmor_restrict_unprivileged_userns",
                 "/proc/sys/user/max_user_namespaces"):
        try:
            with open(path) as fh:
                value = fh.read().strip()
        except OSError:
            continue
        if (path.endswith("clone") and value == "0") or \
           (path.endswith("userns") and value == "1") or \
           (path.endswith("namespaces") and value == "0"):
            return " (%s = %s)" % (path.replace("/proc/sys/", "").replace("/", "."), value)
    return ""


def pasta_available():
    """(True, "") when pasta and ip are installed, else (False, why)."""
    if not _wrapper("pasta"):
        return False, "pasta is not installed (passt)"
    if not _wrapper("ip") and not os.access("/usr/sbin/ip", os.X_OK):
        return False, "ip is not installed (iproute2)"
    return True, ""


def sandbox_word_expected():
    """The pane header's word on this machine for the mock backend."""
    ok, _ = namespaces_available()
    return "contained" if ok else "UNCONTAINED"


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
    turns = ["TOOL run_command %s(%s) > %s 2>&1" % ((GIT_MARK, c[len(GIT_MARK):], o)
                                                    if c.startswith(GIT_MARK) else ("", c, o))
             for c, o in zip(commands, outs)]
    turns.append("DONE ran %d commands" % len(commands))
    env = agent_env(tmp_path, "@@TURN@@".join(turns), **(env_extra or {}))
    trace = tmp_path / "ai.trace"
    with WpeSession(str(workspace), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("run them"); s.key("\r", delay=0.4)
        finished = wait_until_done(s, trace)
        if session:
            session(s)
    return [read_text(o) for o in outs], read_text(trace), finished


def probe_lines(text):
    """The probe's answers in @text as {"kind target": "word detail"}."""
    answers = {}
    for line in text.splitlines():
        if ": " not in line:
            continue
        head, tail = line.split(": ", 1)
        answers[head] = tail
    return answers


def python_command(workspace, *args):
    """The shell command that runs one probe."""
    quoted = " ".join("'%s'" % a for a in args)
    return "python3 '%s/%s' %s" % (workspace, PROBE_NAME, quoted)


def must_have_sandbox():
    """A skip reason when the rows that need a sandbox cannot run, else None."""
    if not assistant_build():
        return "wpe built without --enable-ai"
    if sys.platform != "linux":
        return "the namespaces are Linux's"
    ok, why = namespaces_available()
    return None if ok else why
