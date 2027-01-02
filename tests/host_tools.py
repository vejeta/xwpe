"""The host tools a row needs, declared by the row and resolved in one place.

Invariant: no row decides on its own whether a host tool is usable.  A row
declares what it needs with needs("gcc", "gdb"), and tests/conftest.py is the
only place that turns a declaration into a skip.  A tool is usable when it is
on PATH and it runs (a rustup shim, a macOS stub or a launcher with no
toolchain behind it is on PATH and does not run), and when the job has not
switched it off.

This is the sibling of build_config.requires() (what the binary under test was
built with) and procinfo (what the platform is): those answer for the editor
and the system, this answers for the programs the rows start around it.

Two skip reasons, both naming the tool, so a reader can tell them apart:

    no gdb on this host                       the tool is missing or broken
    gdb: not exercised by this job            the job switched it off

A job switches tools off by name with XWPE_TEST_TOOLS_OFF (blank-separated),
for the tools whose servers are too slow or too flaky on its runners.  That
replaces a -k expression that dropped rows by substring: `dap` matched
`adapter`, `rust` matched `trust`, and `compile` matched `compiler`.  Each job
prints the variable (conftest.py's report header), so a job that stopped
exercising a capability says so in its own log.

A name may list alternatives with "|": needs("pyright-langserver|pylsp") is
met when any one of them is usable and not switched off.

The one named exception: the display-tool gates of tests/x11/conftest.py,
tests/wayland/conftest.py and tests/console/conftest.py (Xvfb, weston, a
window manager, qemu).  They decide whether a whole graphical or console
layer can run at all, once, for every row of that layer; they are layer
gates, not the skip of a row, and they stay where they are.  They ask this
module too, through layer_unmet(): a layer tool is usable when the machine
has it, the tool farm gives it to the rows (a layer that ran where the farm
denies its tool would error every row at setup) and it runs, and a layer
conftest never calls `which` itself.
"""
import atexit
import collections
import functools
import ipaddress
import os
import pwd
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

import engine_guard
import procinfo
import host_git

# This module imports neither pytest at its top nor contain_support nor
# wpe_driver (contain_support imports this module, never the reverse), so
# `python3 tests/host_tools.py --facts` runs on a bare runner before the
# suite's virtual environment exists.  pytest is imported inside the four
# functions that use it.

TOOLS_OFF_VARIABLE = "XWPE_TEST_TOOLS_OFF"
FACT_PREFIX = "fact:"    # a needs() spec that names a host fact, not a tool
NOT_EXERCISED = "not exercised by this job"   # the reason's tail; the harness reads it
MISSING_FORMAT = "no %s on this host"
PROBE_TIMEOUT_S = 30
DEFAULT_PROBE = ("--version",)
PRESENCE_ONLY = None      # a tool with no cheap, side-effect-free way to run it

# How each tool is asked whether it runs.  A tool not listed answers --version.
# The version flag is not the same everywhere (javac -version, fpc -iV, a
# shell has none), and a few tools start a server or a window when run bare.
PROBES = {
    "javac": ("-version",),
    "java": ("-version",),
    "jdb": ("-version",),
    "scalac": ("-version",),
    "scala": ("-version",),
    "fpc": ("-iV",),
    "sh": ("-c", "exit 0"),
    "go": ("version",),
    "gopls": ("version",),
    "dlv": ("version",),
    "metals": PRESENCE_ONLY,             # a launcher that starts a server
    "pyright-langserver": PRESENCE_ONLY,  # starts a server when run bare
    "man": PRESENCE_ONLY,                # --version differs between man implementations
    "tput": PRESENCE_ONLY,
    "infocmp": PRESENCE_ONLY,
    "tic": PRESENCE_ONLY,
    "ldd": PRESENCE_ONLY,
    "lsof": PRESENCE_ONLY,              # -v prints to stderr and exits 1
    "ssh-agent": PRESENCE_ONLY,          # no version flag
    "ssh-add": PRESENCE_ONLY,
    "ssh-keygen": PRESENCE_ONLY,
    "openssl": PRESENCE_ONLY,
    "sdb": PRESENCE_ONLY,
    "Xvfb": PRESENCE_ONLY,
    "weston": PRESENCE_ONLY,
    "xdotool": PRESENCE_ONLY,
    "xterm": PRESENCE_ONLY,             # a window program: -version, not --version
    "xlogo": PRESENCE_ONLY,
    "xclip": PRESENCE_ONLY,
    "wl-copy": PRESENCE_ONLY,
    "wl-paste": PRESENCE_ONLY,
    # The tools of the layer gates: a window manager and a converter that
    # read standard input, a screen dump, a virtual machine.  None of them
    # is started to ask whether it runs.
    "xwd": PRESENCE_ONLY,
    "xmodmap": PRESENCE_ONLY,
    "xwininfo": PRESENCE_ONLY,
    "matchbox-window-manager": PRESENCE_ONLY,
    "twm": PRESENCE_ONLY,
    "magick": PRESENCE_ONLY,
    "convert": PRESENCE_ONLY,
    "xwdtopnm": PRESENCE_ONLY,
    "qemu-system-x86_64": PRESENCE_ONLY,
    "cpio": PRESENCE_ONLY,
}

_answers = {}


def probe_of(name):
    """The arguments that ask `name` whether it runs, or PRESENCE_ONLY."""
    return PROBES.get(name, DEFAULT_PROBE)


def tool_usable(name, *args):
    """True only if `name` is on PATH AND actually runs (exit 0).

    shutil.which() finds an executable file, but a rustup / asdf / mise shim
    can sit on PATH and still fail when run: no default toolchain, a
    rust-toolchain.toml pinning one that is not installed, a component not
    added.  A which()-only guard then lets the row start and fail with a
    confusing toolchain error.  Running `name --version` (or the given
    arguments, or the tool's own entry in PROBES) tells an installed tool
    from a shim that errors, so a misconfigured toolchain skips with its name.
    """
    path = shutil.which(name)
    if path is None:
        return False
    if not engine_guard.is_baseline_tool(name):
        # Only a tool the farm provides is ever run here.  Any other name
        # (a new AI engine's `--version` may call out to its account) is
        # checked for presence and nothing more.
        return True
    probe = list(args) if args else probe_of(name)
    if probe is PRESENCE_ONLY:
        return True
    try:
        return subprocess.run(
            [path, *probe],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            stdin=subprocess.DEVNULL, timeout=PROBE_TIMEOUT_S,
        ).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def switched_off():
    """The tools this job switched off, from XWPE_TEST_TOOLS_OFF."""
    return os.environ.get(TOOLS_OFF_VARIABLE, "").split()


def _usable_once(name):
    """tool_usable(name), asked once per tool for the whole session."""
    if name not in _answers:
        _answers[name] = tool_usable(name)
    return _answers[name]


def _alternatives(spec):
    return spec.split("|")


def unmet(tools):
    """The skip reason for the first tool of `tools` that cannot be used, or None.

    A tool the job switched off reads "<tool>: not exercised by this job";
    a tool that is absent or does not run reads "no <tool> on this host".  For
    alternatives ("a|b") the reason names all of them.

    A spec "fact:<name>" asks the host fact of that name (see FACTS) instead
    of a tool: the reason is the fact's sentence, led by the spec.  The job's
    XWPE_TEST_TOOLS_OFF switches a fact off by its spec, as it does a tool.
    """
    off = switched_off()
    for spec in tools:
        names = _alternatives(spec)
        on = [n for n in names if n not in off]
        if not on:
            return "%s: %s" % ("|".join(names), NOT_EXERCISED)
        if fact_spec_name(spec) is not None:
            reason = fact_unmet(spec)
            if reason:
                return reason
            continue
        if not any(_usable_once(n) for n in on):
            return MISSING_FORMAT % "|".join(on)
    return None


def usable(*tools):
    """True when every tool is usable and not switched off (no skip, no mark).

    For a row that BUILDS its own data from what the host has (a parameter
    list of the installed tools), never to decide a skip: a skip is declared
    with needs().
    """
    return unmet(tools) is None


def skip_where_the_crash_cannot_be_made(kind, program):
    """Skip the running row where @program cannot be crashed the way @kind
    says (XWPE_TEST_CRASH): a sanitizer build has its own heap and reports a
    damaged one or a used-up stack itself, and the damaged heap is the GNU C
    library's."""
    import pytest
    if "asan" in os.path.basename(program) and kind in ("heap", "stack", "thread-stack"):
        pytest.skip("the sanitizer takes a damaged heap and a used-up stack for itself")
    if kind == "heap" and not sys.platform.startswith("linux"):
        pytest.skip("the damaged heap is the GNU C library's")


def limit_running(pid, which, soft):
    """Give the running process @pid the soft limit @soft of the kind @which
    (resource.RLIMIT_...), its hard one as it is.  Return the soft limit it
    had.  Only Linux changes the limits of another process: elsewhere the row
    that asks is skipped."""
    import pytest
    import resource
    if not hasattr(resource, "prlimit"):
        pytest.skip("this system cannot change the limits of a running program")
    old, hard = resource.prlimit(pid, which)
    resource.prlimit(pid, which, (soft, hard))
    return old


def needs(*tools):
    """Mark a module, a class or a test as needing the host tools named.

    Use as `pytestmark = needs("gcc", "gdb")` or as a decorator.  The row
    skips, naming the tool, where it is missing, broken or switched off.

    A spec "fact:<name>" declares a host fact instead (needs("fact:namespaces")):
    the row skips with the fact's sentence where the host does not give it.
    Only a fact of DECLARABLE may be declared; any other is refused here, at
    collection, because the harness supplies it or the report only prints it.
    """
    import pytest
    refuse_undeclarable(tools)
    return pytest.mark.wpe_needs(*tools)


def _speaks(locale, argv, english):
    """The environment in which the tool @argv starts prints @locale's words, where it says @english without them.

    The row skips where this host has no such locale or the tool has no
    catalogue for it."""
    import pytest
    env = {"LANG": locale, "LC_ALL": locale, "LANGUAGE": locale.split(".")[0]}
    import gui_owner
    said = gui_owner.run_tool(argv, 20, extra_env=env).stdout.decode("utf-8", "replace")
    if not said or english in said:
        pytest.skip("%s does not speak %s here" % (argv[0], locale))
    return env


def make_speaks(locale):
    """The environment in which make prints @locale's words, or the row skips."""
    return _speaks(locale, ["make", "-C", "/", "-n", "-f", "/dev/null"], "directory '/'")


def bash_speaks(locale):
    """The environment in which bash prints @locale's words, or the row skips."""
    return _speaks(locale, ["bash", "-c", "exec 2>&1; no-such-program-here"], "command not found")


def refuse_undeclarable(tools):
    """Raise ValueError when a spec of @tools names a fact a row may not declare."""
    for spec in tools:
        name = fact_spec_name(spec)
        if name is not None and name not in FACTS:
            raise ValueError("%s: no such fact: %s" % (spec, name))
        if name is not None and name not in DECLARABLE:
            raise ValueError("%s: fact %s is supplied by the harness or only reported, "
                             "not declarable" % (spec, name))


def require(*tools):
    """Skip the running row, naming the tool, when `tools` are not usable.

    The same resolver as the marker, for the few rows that learn their tool
    only while running (a tool chosen by a parameter or by a helper's
    argument).  A row that knows its tools up front uses needs().
    """
    import pytest
    refuse_undeclarable(tools)
    reason = unmet(tools)
    if reason:
        pytest.skip(reason)


def require_absent(*tools):
    """Skip the running row when any of `tools` is installed on this host.

    For the rows that need a debugger or a compiler to be MISSING (the editor
    must name the one it cannot start).  The skip names the tool, as the
    others do."""
    import pytest
    for tool in tools:
        if shutil.which(tool) is not None:
            pytest.skip("%s is installed on this host" % tool)


FARM_REFUSES = "the tool farm does not provide it"


def provided_by_farm(name):
    """True when the tool farm (tests/engine_guard.py) gives the rows a tool
    called @name: it is in the baseline, or a job declared it with
    XWPE_TEST_TOOLS.  A program the farm does not give is denied to every
    process the owner starts, whatever the machine has on PATH."""
    declared = os.environ.get(engine_guard.TOOLS_VAR, "").split()
    return engine_guard.is_baseline_tool(name) or name in declared


def layer_reason(name, declared=()):
    """Why a row of a display or console layer cannot use @name, or None.

    Three reasons, each naming the tool, so a reader can tell them apart:
    the machine has no such program, the farm does not provide it (a layer
    that ran anyway would start the program and have it denied), or it is
    there and does not run.  @declared names the tools the service that
    starts @name gives its own farm (start_service's XWPE_TEST_TOOLS): the
    farm provides those to it whatever the job declared."""
    if shutil.which(name) is None:
        return MISSING_FORMAT % name
    if not provided_by_farm(name) and name not in declared:
        return "%s: %s" % (name, FARM_REFUSES)
    if not _usable_once(name):
        return "%s does not run" % name
    return None


def first_usable(names):
    """The first of @names a layer can use (a window manager, a converter),
    or None.  It is the pick of a program to start, not a skip."""
    for name in names:
        if layer_reason(name) is None:
            return name
    return None


def layer_unmet(layer, tools, declared=()):
    """The tools of @tools that a row of @layer cannot use, as the phrases a
    layer gate lists, or an empty list when the layer can run.  @declared:
    the tools the layer's own service gives its farm (see layer_reason).

    The one place the three layer gates (tests/x11, tests/wayland,
    tests/console) decide, so that a layer never runs on a host where its
    tool is on PATH and the farm denies it: the rows would error at setup
    and the session would end with a stray engine hit.  A name may list
    alternatives with "|", met when any one is usable.  Each phrase says why
    ("qemu-system-x86_64: the tool farm does not provide it").  A gate
    passes the list to fail_the_session_on_expected before it skips."""
    unmet = []
    for spec in tools:
        reasons = [layer_reason(name, declared) for name in _alternatives(spec)]
        if all(reasons):
            unmet.append("%s: %s" % (spec, "; ".join(reasons)))
    return unmet


EXPECTED_VARIABLE = "XWPE_TEST_TOOLS_EXPECTED"
TOOL_WORD = re.compile(r"[A-Za-z0-9_.+-]+")


def expected_tools():
    """The tools this job installed, from XWPE_TEST_TOOLS_EXPECTED
    (blank-separated).  tests/ci-tools.txt keeps the variable equal to the
    packages the workflow installs, and tests/harness/harness.py reads a
    declared tool of the list that skips as a failure of the image."""
    return os.environ.get(EXPECTED_VARIABLE, "").split()


def expected_among(missing):
    """The tools of `missing` (names or short phrases, as a display layer
    gate lists them: "matchbox-window-manager|twm", "xwdtopnm (netpbm)")
    that this job installed.

    A layer gate that finds one of them missing has found a broken image, not
    a host without a display: it must fail the session, never skip."""
    expected = set(expected_tools())
    found = []
    for entry in missing:
        words = TOOL_WORD.findall(entry)
        if any(word in expected for word in words):
            found.append(entry)
    return found


def fail_the_session_on_expected(layer, missing):
    """Stop the session, naming the tools, when a tool of `missing` is one
    this job installed.  Called by a display layer's gate before it skips
    the layer: a skip is right on a host without the tool and wrong on a job
    that installed it, where it hides that the whole layer never ran."""
    import pytest
    installed = expected_among(missing)
    if installed:
        pytest.exit("%s: %s installed by this job but not usable (%s)"
                    % (layer, ", ".join(installed), EXPECTED_VARIABLE),
                    returncode=EXPECTED_TOOL_EXIT)


# The exit status of a session a layer gate stopped for an installed tool that
# is not usable.  pytest uses 0 to 5; this one is not any of them.
EXPECTED_TOOL_EXIT = 6


def report_line():
    """The line a job prints about what it switched off, or None."""
    off = switched_off()
    if not off:
        return None
    return "host tools switched off by %s: %s" % (TOOLS_OFF_VARIABLE, " ".join(off))


def named_process_lines(name):
    """Shell lines that make /tmp/@name a program a hook can start under its own name.

    A row that must find the hook's process by name (`pgrep -x @name`) and see
    it live until it is signalled cannot copy a system binary: on a host whose
    coreutils is one multicall program, a copy of `sleep` under another name
    ends at once.  These lines write a script instead.  Its first line names
    the system python3 by absolute path (/usr/bin or /bin, the folders the
    sandbox shows) and its body waits argv[1] seconds.  The kernel names a
    process started from a script after the script, so the process is @name,
    and a signal the hook ignored before the start stays ignored, as with a
    real `sleep`.  The caller keeps its own `trap`, `exec` and seconds lines.
    CPython also ignores PIPE and XFSZ in the script's process; no row depends on it.

    Raises RuntimeError when the image has no python3 there: an image defect,
    not a skip."""
    python3 = None
    for folder in ("/usr/bin", "/bin"):
        candidate = os.path.join(folder, "python3")
        if os.access(candidate, os.X_OK):
            python3 = candidate
            break
    if python3 is None:
        raise RuntimeError("no python3 in /usr/bin or /bin: the hooks' room cannot make a named process")
    return ("cat > /tmp/%s <<'XWPE_NAMED_EOF'\n#!%s\nimport select, sys\n"
            "select.select([], [], [], float(sys.argv[1]) if sys.argv[1:] else 300.0)\n"
            "XWPE_NAMED_EOF\nchmod +x /tmp/%s\n") % (name, python3, name)


# ---------------------------------------------------------------------------
# Host facts: what a row may lean on of the machine beside its tools.
#
# A fact is defined by what the host DOES, asked the way a row would lean on
# it, never by a product name or a version list.  Every answer is a short
# string chosen here: a probe's own output (its stderr, an error message, an
# account or host name, an address) never reaches an answer, so the report a
# CI log keeps names nobody.  The one exception is the last line of bubblewrap
# when it refuses, which the sandbox skip has always quoted.

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CONTAIN_HELPER = os.path.join(ROOT, "xwpe-contain")   # the helper of the built tree
RESOLV_CONF = "/etc/resolv.conf"
PROC_ROOT = "/proc"
PROC_SYS = "/proc/sys"
IDENTITY_VARIABLES = ("EMAIL",)   # read by git, not passed by the sandbox
MOUNTS_FILE = "/proc/mounts"
WRAPPER_DIRS = ("/usr/bin", "/bin")      # where the sandbox's programs are looked for
PRIVILEGED_IP = "/usr/sbin/ip"
TRUE_PROGRAM = "/usr/bin/true"
SYSTEM_BINDS = ("/usr", "/etc", "/bin", "/lib", "/lib64", "/sbin")
FACT_TIMEOUT_S = 20
SYSTEM_PATH = "/usr/bin:/bin"     # the one PATH a fact's program needs
# The programs the facts start by their name on PATH, besides the stub host's
# (STUB_PROGRAMS); FACT_TOOLS, below them, is the whole list.
FACT_NAMED_TOOLS = ("unshare", "sleep", "git", "make", "cc", "gcc")
YES = "yes"
NO = "no"
GIT_VERSION_LINE = re.compile(r"git version \S+")
BWRAP_VERSION_LINE = re.compile(r"bubblewrap \d[\w.+-]*")
WESTON_VERSION_LINE =re.compile(r"weston \d[\w.+-]*")
LANDLOCK_WORD = re.compile(r"landlock=\d+")
WAYLAND_LAYER_TOOLS = ("Xvfb", "xdotool", "weston")
UNKNOWN_FORMAT = "unknown (%s)"

#: The Python of the system, not the suite's own: the X11 stand-in programs run by it (fact:python-xlib).
SYSTEM_PYTHON = "/usr/bin/python3"
PYTHON_XLIB_QUESTION = """try:
    from Xlib import X, display
    from Xlib.protocol import event
    print("yes")
except ImportError as why:
    print("no: %s" % why)
"""
PYTHON_XLIB_ANSWER = re.compile(r"yes|no: .*")
Fact = collections.namedtuple("Fact", "ask tells")
_fact_answers = {}


def path_by_account(target):
    """@target as "~name/way", the spelling git and the shell resolve by the
    account's entry and not by HOME, which a row gives a folder of its own."""
    user = pwd.getpwuid(os.getuid())
    way = os.path.relpath(os.path.realpath(str(target)), os.path.realpath(user.pw_dir))
    return "~%s/%s" % (user.pw_name, way)


def _wrapper(name):
    """The sandbox's program @name in the folders the sandbox shows, or None."""
    for folder in WRAPPER_DIRS:
        path = os.path.join(folder, name)
        if os.access(path, os.X_OK):
            return path
    return None


def _run_status(argv, env=None, said=None):
    """The exit status of @argv with its output thrown away, or None when it
    did not start or took too long.  Nothing it says is kept, but for the
    first lines of its stderr when the caller gives a list @said to put them in."""
    try:
        done = subprocess.run(argv, stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL if said is None else subprocess.PIPE,
                              stdin=subprocess.DEVNULL, env=env, timeout=FACT_TIMEOUT_S)
    except (OSError, subprocess.SubprocessError):
        return None
    if said is not None:
        said.extend(done.stderr.decode("utf-8", "replace").strip().splitlines()[:3])
    return done.returncode


def _first_line_of(argv, shape):
    """The first stdout line of @argv when it matches the regular expression
    @shape completely, else None.  Only a line of a known shape is kept."""
    try:
        done = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              stdin=subprocess.DEVNULL, timeout=FACT_TIMEOUT_S)
    except (OSError, subprocess.SubprocessError):
        return None
    lines = done.stdout.decode("utf-8", "replace").splitlines()
    if done.returncode == 0 and lines and shape.fullmatch(lines[0].strip()):
        return lines[0].strip()
    return None


def _sysctl_note():
    """The sysctl that explains a refused namespace, when one of them does."""
    for name in ("kernel/unprivileged_userns_clone",
                 "kernel/apparmor_restrict_unprivileged_userns",
                 "user/max_user_namespaces"):
        try:
            with open(os.path.join(PROC_SYS, name)) as fh:
                value = fh.read().strip()
        except OSError:
            continue
        if (name.endswith("clone") and value == "0") or \
           (name.endswith("userns") and value == "1") or \
           (name.endswith("namespaces") and value == "0"):
            return " (%s = %s)" % (name.replace("/", "."), value)
    return ""


BWRAP_CHILD_PID = re.compile(r'"child-pid"\s*:\s*(\d+)')


def _bwrap_init_pid(info):
    """The pid of the process bubblewrap made first in the new pid namespace,
    from the status text it wrote to its info descriptor, or None."""
    found = BWRAP_CHILD_PID.search(info.decode("utf-8", "replace"))
    return int(found.group(1)) if found else None


def _collect_bwrap_init(info):
    """Wait for the first process of the sandbox the probe made.  The bwrap
    the probe started ends as soon as the sandbox is up, so that process is
    reparented to the worker (its subreaper) and ends there as an entry
    nobody waits for.  Waiting by its own pid collects it; a worker that is
    not its parent gets no such child and has nothing to collect."""
    pid = _bwrap_init_pid(info)
    if pid is None:
        return
    try:
        os.waitpid(pid, 0)
    except ChildProcessError:
        pass


PR_SET_CHILD_SUBREAPER = 36
PR_GET_CHILD_SUBREAPER = 37


def _libc_prctl():
    """libc's prctl, or None where there is none (not Linux)."""
    if not sys.platform.startswith("linux"):
        return None
    import ctypes
    return ctypes.CDLL(None, use_errno=True).prctl


def _is_subreaper(prctl):
    """Whether this process already adopts the orphans of its descendants."""
    import ctypes
    value = ctypes.c_int(0)
    prctl(PR_GET_CHILD_SUBREAPER, ctypes.byref(value), 0, 0, 0)
    return value.value != 0


class _AdoptsOrphans:
    """For the length of a with block this process adopts the orphans of its
    descendants, so a process the probe's program leaves orphaned comes back
    here to be waited for, not to the nearest subreaper above (the worker of
    the run, which would hold it ended for the rest of the session).  A
    process that already adopts them keeps doing so afterwards."""

    def __enter__(self):
        self.prctl = _libc_prctl()
        self.changed = False
        if self.prctl is not None and not _is_subreaper(self.prctl):
            self.changed = self.prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0
        return self

    def __exit__(self, *unused):
        if self.changed:
            self.prctl(PR_SET_CHILD_SUBREAPER, 0, 0, 0, 0)
        return False


def _run_bwrap_probe(argv):
    """(exit status, stderr text) of bubblewrap @argv (the program to run is
    its last word), or None when it did not start or took too long; the
    sandbox's first process is collected, so the probe leaves no child of the
    caller behind."""
    with _AdoptsOrphans():
        return _run_bwrap_probe_adopting(argv)


def _run_bwrap_probe_adopting(argv):
    """_run_bwrap_probe for a caller that adopts orphans meanwhile.

    The status text is read however bubblewrap ended: it closes its info
    descriptor once written, and every other writer is gone, so the read
    ends.  A sandbox made before the deadline ended it is collected too (its
    first process dies with the bubblewrap the deadline killed)."""
    reader, writer = os.pipe()
    try:
        done = _run_with_info_fd(argv, writer)
    finally:
        os.close(writer)
        info = _read_all(reader)
        os.close(reader)
        _collect_bwrap_init(info)
    if done is None:
        return None
    return done.returncode, done.stderr.decode("utf-8", "replace")


def _run_with_info_fd(argv, writer):
    """The finished run of bubblewrap @argv, told to write its status text to
    the descriptor @writer, or None when it did not start or ran past
    FACT_TIMEOUT_S."""
    try:
        return subprocess.run(argv[:-1] + ["--info-fd", str(writer), argv[-1]],
                              stdout=subprocess.DEVNULL,
                              stderr=subprocess.PIPE, pass_fds=(writer,),
                              timeout=FACT_TIMEOUT_S, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return None


def _read_all(descriptor):
    """Everything left on @descriptor, whose writers have all closed."""
    chunks = []
    while True:
        chunk = os.read(descriptor, 4096)
        if not chunk:
            return b"".join(chunks)
        chunks.append(chunk)


def _ask_namespaces():
    """`yes`, or `no: <why>`: bubblewrap started the way the editor starts it."""
    bwrap = _wrapper("bwrap")
    if not bwrap:
        return "no: bubblewrap is not installed"
    argv = [bwrap, "--unshare-user", "--unshare-pid", "--unshare-ipc", "--unshare-uts",
            "--unshare-net", "--die-with-parent", "--cap-drop", "ALL"]
    for folder in SYSTEM_BINDS:
        if os.path.exists(folder):
            argv += ["--ro-bind", folder, folder]
    argv += ["--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp", TRUE_PROGRAM]
    ran = _run_bwrap_probe(argv)
    if ran is None:
        return "no: bwrap did not run"
    status, stderr = ran
    if status == 0:
        return YES
    why = stderr.strip().splitlines()
    return "no: bwrap refused a user namespace%s: %s" % (
        _sysctl_note(), why[-1] if why else "no message")


def _ask_open_network():
    """`yes`, or `no: <why>`: pasta and ip are installed."""
    if not _wrapper("pasta"):
        return "no: pasta is not installed (passt)"
    if not _wrapper("ip") and not os.access(PRIVILEGED_IP, os.X_OK):
        return "no: ip is not installed (iproute2)"
    return YES


def _ask_landlock_abi():
    """`landlock=N` as the built helper measures it, or why there is none."""
    if not os.access(CONTAIN_HELPER, os.X_OK):
        return "no helper built"
    line = _first_line_of([CONTAIN_HELPER, "--probe"], re.compile(r"landlock=\d+ .*"))
    found = LANDLOCK_WORD.match(line) if line else None
    return found.group(0) if found else UNKNOWN_FORMAT % "unexpected output"


def _landlock_at_least(level):
    """`yes`, or `no: landlock=N` when the built helper measures a Landlock
    level below @level, or the reason there is no measure.  A right that
    only a newer kernel has (path sockets at 9, UDP at 10) is a fact of the
    kernel, which a row declares instead of skipping on its own."""
    answer = _ask_landlock_abi()
    found = re.match(r"landlock=(\d+)$", answer)
    if not found:
        return answer
    return YES if int(found.group(1)) >= level else "%s: %s" % (NO, answer)


LANDLOCK_FLOOR = 6           # the first level the step without bubblewrap starts on (signal scope)
LANDLOCK_PATH_SOCKETS = 9    # the first level that scopes path sockets to the granted places
LANDLOCK_UDP = 10            # the first level that refuses UDP itself


def _ask_landlock_6():
    """See _landlock_at_least: the level below which the editor refuses a start without bubblewrap,
    so a row that starts a command there needs it."""
    return _landlock_at_least(LANDLOCK_FLOOR)


def _ask_landlock_9():
    """See _landlock_at_least: the level that scopes path sockets."""
    return _landlock_at_least(LANDLOCK_PATH_SOCKETS)


def _ask_landlock_10():
    """See _landlock_at_least: the level that refuses UDP."""
    return _landlock_at_least(LANDLOCK_UDP)


# The probe of the address-space fact: a program that sets the soft limit the
# way a row does (the hard one kept), then asks for more memory than the limit
# leaves.  It first maps the same size with no limit, so a machine that refuses
# the map for another reason answers "unknown", not "no".
ADDRESS_SPACE_LIMIT_BYTES = 1 << 30
ADDRESS_SPACE_TRY_BYTES = 2 << 30
ADDRESS_SPACE_PROBE = (
    "import mmap, resource, sys\n"
    "limit, want = int(sys.argv[1]), int(sys.argv[2])\n"
    "try:\n"
    "    mmap.mmap(-1, want).close()\n"
    "except (OSError, ValueError, OverflowError):\n"
    "    print('control'); sys.exit(0)\n"
    "soft, hard = resource.getrlimit(resource.RLIMIT_AS)\n"
    "try:\n"
    "    resource.setrlimit(resource.RLIMIT_AS, (limit, hard))\n"
    "except (OSError, ValueError):\n"
    "    print('refused'); sys.exit(0)\n"
    "try:\n"
    "    mmap.mmap(-1, want).close()\n"
    "except (OSError, ValueError, OverflowError, MemoryError):\n"
    "    print('enforced'); sys.exit(0)\n"
    "print('ignored')\n"
)
ADDRESS_SPACE_ANSWERS = {
    "enforced": YES,
    "refused": "no (the limit cannot be set here)",
    "ignored": "no (the limit is set and a bigger map still succeeds)",
    "control": "unknown (the control map failed with no limit)",
}


def _ask_address_space_limit():
    """`yes` when RLIMIT_AS is enforced: a process that sets it can no longer
    map more than it, measured by trying, never read off the system's name."""
    try:
        done = subprocess.run(
            [sys.executable, "-c", ADDRESS_SPACE_PROBE,
             str(ADDRESS_SPACE_LIMIT_BYTES), str(ADDRESS_SPACE_TRY_BYTES)],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            stdin=subprocess.DEVNULL, timeout=FACT_TIMEOUT_S)
    except (OSError, subprocess.SubprocessError):
        return UNKNOWN_FORMAT % "the probe did not run"
    word = done.stdout.decode("utf-8", "replace").strip()
    return ADDRESS_SPACE_ANSWERS.get(word, UNKNOWN_FORMAT % "the probe said nothing")


MAKE_NAMES_ITS_LINE = re.compile(r"\[Makefile:\d+: all\]")


def _ask_make_names_its_line():
    """`yes` when make writes a failed recipe as "make: *** [Makefile:2: all]
    Error 1", with the makefile's line (GNU make 4.0 and later); GNU make 3.81,
    which macOS ships, writes "[all]" and names no line."""
    make = shutil.which("make")
    if not make:
        return MISSING_FORMAT % "make"
    with tempfile.TemporaryDirectory(prefix="fact-make-") as folder:
        with open(os.path.join(folder, "Makefile"), "w") as fh:
            fh.write("all:\n\t@false\n")
        try:
            done = subprocess.run([make, "-C", folder], capture_output=True, text=True,
                                  stdin=subprocess.DEVNULL, timeout=FACT_TIMEOUT_S)
        except (OSError, subprocess.SubprocessError):
            return UNKNOWN_FORMAT % "make did not run"
    if MAKE_NAMES_ITS_LINE.search(done.stdout + done.stderr):
        return YES
    return "make's line for a failed recipe names no line of the makefile"


def _ask_file_holders():
    """`yes` when the host can say which processes hold a file open: a Linux
    procfs with the descriptor folders, or lsof(8), fuser(1) or fstat(1) on the
    path.  macOS and the BSDs have no procfs; FreeBSD and OpenBSD have fuser,
    NetBSD has fstat."""
    if sys.platform.startswith("linux") and os.path.isdir(os.path.join(PROC_ROOT, "self", "fd")):
        return YES
    if any(shutil.which(tool) for tool in ("lsof", "fuser", "fstat")):
        return YES
    return "no procfs, no lsof, no fuser and no fstat to say which processes hold a file"


def _ask_read_count():
    """`yes` when the host keeps a count of the read calls a process makes
    (Linux does); macOS and the BSDs keep none.  The process owner knows."""
    if procinfo.reads_made(os.getpid()) is not None:
        return YES
    return "this host keeps no count of the read calls of a process"


MOUNT_PROGRAMS = ("/usr/bin/mount", "/bin/mount")


def mount_program():
    """The system's own `mount`, by its path: the tool farm denies it by name, and the steps of
    own_mounts_argv run before the row's program, as the namespace's root makes it."""
    for path in MOUNT_PROGRAMS:
        if os.access(path, os.X_OK):
            return path
    return "mount"


def bind_step(src, dst):
    """The step that mounts @src again at @dst."""
    return [mount_program(), "--bind", str(src), str(dst)]


def tmpfs_step(dst):
    """The step that mounts an empty file system over @dst."""
    return [mount_program(), "-t", "tmpfs", "tmpfs", str(dst)]


def back_to_the_user():
    """The shell words that go before a program so that the root of a namespace starts it as the caller.

    Under -Ur alone getuid() is 0 and the password file's home becomes /root, so the
    subject gets a user namespace mapped back to the caller's own numbers
    (bubblewrap and pasta still start there)."""
    unshare = shutil.which("unshare") or "unshare"
    return "%s -U --map-user=%d --map-group=%d --" % (shlex.quote(unshare), os.getuid(), os.getgid())


def own_mounts_argv(steps, argv):
    """The vector that runs @argv in a mount namespace of its own, after @steps.

    @steps: commands (each a list of words) run as the root of a user and mount
    namespace made with private propagation, so nothing on the host changes
    (`mount --bind SRC DST`, `mount -t tmpfs tmpfs DST`); @argv: what runs after
    them, as the caller (back_to_the_user)."""
    script = "".join(" ".join(shlex.quote(word) for word in step) + " || exit 90\n" for step in steps)
    script += 'exec %s "$@"\n' % back_to_the_user()
    unshare = shutil.which("unshare") or "unshare"
    return [unshare, "-Urm", "--propagation", "private", "sh", "-c", script, "sh"] + list(argv)


def own_mounts_editor(folder, real, steps):
    """A script named `wpe` in @folder that starts @real inside own mounts (own_mounts_argv).

    The program's name chooses its mode, so the hosted rows start the editor
    through this script, as the stub host does.  Returns the script's path."""
    editor = os.path.join(str(folder), "wpe")
    argv = own_mounts_argv(steps, [real])
    with open(editor, "w") as fh:
        fh.write("#!/bin/sh\nexec %s \"$@\"\n" % " ".join(shlex.quote(word) for word in argv))
    os.chmod(editor, 0o755)
    return editor


def _ask_bind_mount():
    """`yes` or `no`: a bind mount made in own mounts, then a command run mapped back to the user."""
    if not shutil.which("unshare") or not os.access(mount_program(), os.X_OK):
        return "no unshare or mount on this host"
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        os.mkdir(os.path.join(folder, "from"))
        os.mkdir(os.path.join(folder, "to"))
        steps = [bind_step(os.path.join(folder, "from"), os.path.join(folder, "to"))]
        return YES if _run_status(own_mounts_argv(steps, [TRUE_PROGRAM])) == 0 else NO
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# The FUSE folder of the dead-mount rows, and how long the fact's own mount may live.
DEADFS_PROGRAM = os.path.join(os.path.dirname(os.path.abspath(__file__)), "deadfs.py")
DEADFS_FACT_LIFE_S = 10


def _ask_fuse_mount():
    """`yes` or `no`: tests/deadfs.py mounts its folder in namespaces of its own and runs a program there."""
    if not shutil.which("unshare"):
        return "no unshare on this host"
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        argv = ["unshare", "-Urm", sys.executable, "-I", DEADFS_PROGRAM, folder,
                os.path.join(folder, "dead"), str(DEADFS_FACT_LIFE_S), "--", TRUE_PROGRAM]
        return YES if _run_status(argv) == 0 else NO
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# The preload fact: a library that says one word when it is loaded, built here
# and put in front of a program that says nothing.  Where the word comes back
# the dynamic loader honours LD_PRELOAD (an ELF system); where it does not, the
# rows that interpose a library into the editor cannot run (macOS asks for
# DYLD_INSERT_LIBRARIES and its protected programs ignore both).
PRELOAD_WORD = "preloaded"
PRELOAD_SOURCE = ("#include <unistd.h>\n"
                  "__attribute__((constructor)) static void said(void)\n"
                  "{\n"
                  "\tif (write(1, \"%s\", %d) < 0)\n"
                  "\t\t_exit(1);\n"
                  "}\n" % (PRELOAD_WORD, len(PRELOAD_WORD)))


def _ask_ld_preload():
    """`yes` when a program started with LD_PRELOAD loads the library it names,
    measured by building one that speaks when it is loaded; else `no` and why."""
    cc = shutil.which("cc")
    if not cc:
        return "no: no C compiler on this host"
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        source = os.path.join(folder, "said.c")
        library = os.path.join(folder, "libsaid.so")
        with open(source, "w") as fh:
            fh.write(PRELOAD_SOURCE)
        if _run_status([cc, "-shared", "-fPIC", "-o", library, source]) != 0:
            return "no: the C compiler did not build a shared library"
        env = {"PATH": SYSTEM_PATH, "LD_PRELOAD": library}      # nothing of the machine's session reaches the program
        try:
            done = subprocess.run([TRUE_PROGRAM], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  stdin=subprocess.DEVNULL, env=env, timeout=FACT_TIMEOUT_S)
        except (OSError, subprocess.SubprocessError):
            return UNKNOWN_FORMAT % "the probe did not run"
        if PRELOAD_WORD.encode() in done.stdout:
            return YES
        return "no: a program started with LD_PRELOAD did not load the library"
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# The flags of a build with both checkers, where a fault ends the program.
SANITIZER_FLAGS = ("-g", "-O1", "-fno-omit-frame-pointer", "-fsanitize=address,undefined",
                   "-fno-sanitize-recover=undefined")


def _ask_sanitizers():
    """`yes` when gcc builds a program with both checkers and it runs, else `no` and why."""
    cc = shutil.which("gcc")
    if not cc:
        return "no: no gcc on this host"
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        source = os.path.join(folder, "nothing.c")
        program = os.path.join(folder, "nothing")
        with open(source, "w") as fh:
            fh.write("int main(void) { return 0; }\n")
        if _run_status([cc] + list(SANITIZER_FLAGS) + ["-o", program, source]) != 0:
            return "no: gcc did not build a program with its sanitizer libraries"
        return YES if _run_status([program]) == 0 else "no: a program built with them does not run"
    finally:
        shutil.rmtree(folder, ignore_errors=True)


LEAK_SOURCE = ("#include <stdlib.h>\nstatic void *volatile kept;\n"
               "int main(void) { kept = malloc(4321); kept = NULL; return 0; }\n")
LEAK_WORDS = "4321 byte(s) leaked"
FAULT_SOURCE = ("#include <stdlib.h>\nint main(int argc, char **argv)\n{\n (void)argv;\n"
                " volatile char *p = malloc(4);\n return p[argc + 7];\n}\n")
FAULT_WORDS = "probe.c:6"


def _sanitizer_says(source_text, words, lacking):
    """`yes` when the sanitizer's report on the program @source_text holds
    @words, else `no: ` and @lacking."""
    cc = shutil.which("gcc")
    if not cc:
        return "no: no gcc on this host"
    with tempfile.TemporaryDirectory(prefix="xwpe-fact-") as folder:
        source = os.path.join(folder, "probe.c")
        program = os.path.join(folder, "probe")
        with open(source, "w") as fh:
            fh.write(source_text)
        if _run_status([cc] + list(SANITIZER_FLAGS) + ["-o", program, source]) != 0:
            return "no: gcc did not build a program with its sanitizer libraries"
        try:
            done = subprocess.run([program], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                  stdin=subprocess.DEVNULL, timeout=FACT_TIMEOUT_S)
        except (OSError, subprocess.SubprocessError):
            return UNKNOWN_FORMAT % "the probe did not run"
    return YES if words.encode() in done.stderr else "no: " + lacking


def _ask_sanitizer_leaks():
    """`yes` when the address checker reports memory a program lost (Apple's compiler has no such check)."""
    return _sanitizer_says(LEAK_SOURCE, LEAK_WORDS, "a program that loses memory ends with no report of it")


def _ask_sanitizer_lines():
    """`yes` when a report names the file and line of a fault, which needs a symbolizer that starts."""
    return _sanitizer_says(FAULT_SOURCE, FAULT_WORDS, "the report of a fault does not name its file and line")


KILLED_PROGRAM = ("#include <signal.h>\n#include <unistd.h>\n"
                  "int main(void) { kill(getpid(), SIGKILL); return 0; }\n")
GDB_KILL_IS_THE_END = "Program terminated with signal SIGKILL"
GDB_KILL_IS_A_STOP = "Program received signal SIGKILL"


def _ask_gdb_kill_is_the_end():
    """`yes` when gdb reports a SIGKILL at once as the program's end (Linux); FreeBSD's gdb reports it first as
    a stop, with the program still there."""
    cc = shutil.which("gcc") or shutil.which("cc")
    gdb = shutil.which(gdb_program())
    if not cc or not gdb:
        return MISSING_FORMAT % ("gdb" if cc else "C compiler")
    with tempfile.TemporaryDirectory(prefix="xwpe-fact-") as folder:
        source = os.path.join(folder, "killed.c")
        program = os.path.join(folder, "killed")
        with open(source, "w") as fh:
            fh.write(KILLED_PROGRAM)
        if _run_status([cc, "-o", program, source]) != 0:
            return "no: the cc did not build the program"
        said = os.path.join(folder, "said")
        _run_status(["/bin/sh", "-c", 'exec "$0" -nx -batch -ex run "$1" > "$2" 2>&1', gdb, program, said])
        with open(said, encoding="utf-8", errors="replace") as fh:
            words = fh.read()
    if GDB_KILL_IS_A_STOP in words:
        return "no: gdb reports a SIGKILL first as a stop, and the end after a continue"
    return YES if GDB_KILL_IS_THE_END in words else "no: gdb names neither a stop nor an end"


def gdb_program():
    """The name of the gdb the editor starts here, as we_platform.h has it: OpenBSD's own gdb is 6.3 and its
    package installs egdb, which goes first there when it is installed.  A stand-in for gdb goes by this name."""
    if sys.platform.startswith("openbsd") and shutil.which("egdb"):
        return "egdb"
    return "gdb"


STUBS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stubs")


@functools.lru_cache(maxsize=None)
def gdb_stub_path(stub_dir):
    """What goes in front of PATH so that the stand-in @stub_dir/gdb is the gdb the editor starts.

    Where gdb goes by another name it is linked under that name in a folder of its own, which comes first;
    @stub_dir stays behind it, for whatever else it holds."""
    name = gdb_program()
    if name == "gdb":
        return stub_dir
    folder = tempfile.mkdtemp(prefix="xwpe-gdb-stub-")
    atexit.register(shutil.rmtree, folder, True)
    os.symlink(os.path.join(stub_dir, "gdb"), os.path.join(folder, name))
    return folder + os.pathsep + stub_dir


def gdb_running(session):
    """PIDs of the editor's direct children that are a gdb it started, debugger or debug adapter, by the
    name gdb goes by here."""
    return list(session.running(gdb_program()))


def stand_in_head():
    """The first lines of a stand-in a row writes itself: they find what the stand-ins share (tests/stubs)."""
    return "#!%s\nimport sys\nsys.path.insert(0, %r)\n" % (sys.executable, STUBS_DIR)


GDB_TOOK_IT = re.compile("taken")


def _gdb_takes(command):
    """`yes` when the gdb the editor starts takes one command, else why not.

    gdb 6.3 (OpenBSD's own) does not know -ex and ends with 0 whatever it refused, so its status says nothing.
    Every gdb leaves a file of commands at the first one it refuses: the line behind it is said only when gdb took it."""
    gdb = shutil.which(gdb_program())
    if not gdb:
        return MISSING_FORMAT % "gdb"
    with tempfile.TemporaryDirectory(prefix="xwpe-fact-") as folder:
        asked = os.path.join(folder, "commands")
        with open(asked, "w") as fh:
            fh.write("%s\necho taken\\n\n" % command)
        if _first_line_of([gdb, "-nx", "-q", "-batch", "-x", asked], GDB_TOOK_IT):
            return YES
    return "no: %s refuses `%s`" % (os.path.basename(gdb), command)


def _ask_gdb_safe_path():
    """`yes` when gdb can be told which folders it may load scripts from (7.5 or later); the editor starts no other."""
    return _gdb_takes("set auto-load safe-path /")


def _ask_gdb_python():
    """`yes` when gdb was built with Python; NetBSD's own was not."""
    return _gdb_takes("python pass")


def _ask_gdb_gets_the_interrupt():
    """`yes` where Pause sends the interrupt to gdb, as we_platform.h has it (WPE_PLATFORM_GDB_PASSES_INTERRUPT):
    NetBSD's gdb would answer it to itself without end, so there the program is sent it and gdb never is."""
    if sys.platform.startswith("netbsd"):
        return "no: NetBSD's gdb does not hand an interrupt on, so the program is sent it"
    return YES


SORTING_PROGRAM = ("#include <stdlib.h>\n"
                   "static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }\n"
                   "int main(void) { static int v[1000000]; qsort(v, 1000000, sizeof v[0], cmp); return v[0]; }\n")
BACKTRACE_FRAME = re.compile(r"^#\d+ ", re.MULTILINE)
FRAMES_OF_HIS = 2         # the comparator and main; every other frame of the backtrace is the library's


def _ask_qsort_nests():
    """`yes` when the C library calls a large sort's comparator from two frames of its own or more (glibc sorts by
    halves), so that two finishes lead out of it; NetBSD's calls it first from one."""
    cc = shutil.which("gcc")
    gdb = shutil.which(gdb_program())
    if not cc or not gdb:
        return MISSING_FORMAT % ("gdb" if cc else "gcc")
    with tempfile.TemporaryDirectory(prefix="xwpe-fact-") as folder:
        source = os.path.join(folder, "sorts.c")
        program = os.path.join(folder, "sorts")
        with open(source, "w") as fh:
            fh.write(SORTING_PROGRAM)
        if _run_status([cc, "-g", "-o", program, source]) != 0:
            return "no: gcc did not build the program"
        said = os.path.join(folder, "said")
        _run_status(["/bin/sh", "-c", 'exec "$0" -nx -batch -ex "break cmp" -ex run -ex bt "$1" > "$2" 2>&1',
                     gdb, program, said])
        with open(said, encoding="utf-8", errors="replace") as fh:
            frames = len(BACKTRACE_FRAME.findall(fh.read()))
    if frames <= FRAMES_OF_HIS:
        return "no: gdb shows no frame of the library under the comparator"
    if frames == FRAMES_OF_HIS + 1:
        return "no: the library calls the comparator from one frame"
    return YES


LONG_PROGRAM_STEM = 250   # a program named by this many bytes and ".e": the longest a source's name can make


def _ask_long_program_name():
    """`yes` when the system's own cc writes a program named by LONG_PROGRAM_STEM bytes and ".e", else `no`
    and why (FreeBSD's and OpenBSD's linker makes a temporary name beside the output, and a name that long
    leaves no room for it)."""
    cc = shutil.which("cc") or shutil.which("gcc")
    if not cc:
        return "no: no cc on this host"
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        source = os.path.join(folder, "probe.c")
        program = os.path.join(folder, "p" * LONG_PROGRAM_STEM + ".e")
        with open(source, "w") as fh:
            fh.write("int main(void)\n{\n return 0;\n}\n")
        if _run_status([cc, "-o", program, source]) != 0 or not os.path.exists(program):
            return "no: the cc cannot write a program with a name of that length"
        return YES
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def _ask_plain_userns():
    """`yes` or `no`: `unshare -Ur true`, which a runner may refuse while bubblewrap works."""
    unshare = shutil.which("unshare")
    if not unshare:
        return "no unshare on this host"
    return YES if _run_status([unshare, "-Ur", "true"]) == 0 else NO


# The stub host: the machine most desktops are, made on purpose.  A user, a
# network, a mount and a process namespace in which /etc/resolv.conf lists one
# loopback stub resolver (as systemd-resolved's), a stand-in server answers
# on it, and a dummy uplink gives a default route.  The editor is started
# inside it by a script named `wpe` (the program's name chooses its mode), so a
# row sees what the editor does on such a host whatever the machine it runs on.
STUB_ADDRESS = "127.0.0.53"
STUB_UPLINK = "10.77.0.2/24"
STUB_GATEWAY = "10.77.0.1"
STUB_UPLINK_NAME = "up0"
STUB_EDITOR_NAME = "wpe"
STUB_SETUP_NAME = "stub-setup.sh"
STUB_RESOLV_NAME = "stub-resolv.conf"
STUB_READY_NAME = "stub-ready"
STUB_RESOLVER_SCRIPT = os.path.join(HERE, "stub_resolver.py")
STUB_SETUP_TEXT = """#!/bin/sh
# Runs as the stub host's own root, then becomes the program it is given.
%(ip)s link set lo up || exit 1
%(ip)s link add %(link)s type dummy || exit 1
%(ip)s addr add %(uplink)s dev %(link)s || exit 1
%(ip)s link set %(link)s up || exit 1
%(ip)s route add default via %(gateway)s dev %(link)s || exit 1
%(resolv_step)s
%(python)s %(resolver)s %(address)s %(ready)s &
read ready < %(ready)s
%(pasta_step)s
exec "$@"
"""
STUB_EDITOR_TEXT = """#!/bin/sh
exec %(unshare)s -Urnmpf --kill-child --mount-proc %(setup)s %(real)s "$@"
"""
STUB_NAME = "stub.test"          # the one name the stand-in server answers
STUB_ANSWER = "203.0.113.7"      # ... and what it answers
STUB_PROGRAMS = ("unshare", "ip", "mount", "python3", "readlink", "mkdir", "rm", "ln", "cp")
# Every program a fact starts by its name on PATH: its own and the stub
# host's.  A row that runs a CI script asking the facts (tests/ci-shard.sh)
# under the tool farm declares them, so the facts are the machine's and the
# farm does not refuse them.  Built from both lists, so a program added to
# the stub host is declared with it.
FACT_TOOLS = tuple(dict.fromkeys(FACT_NAMED_TOOLS + STUB_PROGRAMS))
StubHost = collections.namedtuple("StubHost", "editor name answer address")


def _stub_program(name):
    """The absolute path of @name, or None; the scripts name every program by path."""
    return shutil.which(name)


# The programs of the setup script that only move files: the system's own, found where the system keeps them,
# never one that stands first in the PATH of whoever runs the rows (a guard around rm, a wrapper).
STUB_CORE_PROGRAMS = ("rm", "ln", "cp")
STUB_CORE_FOLDERS = ("/usr/bin", "/bin")


def _core_program(name):
    """The absolute path of the system's @name in the system folders, else the PATH's, else None."""
    for folder in STUB_CORE_FOLDERS:
        path = os.path.join(folder, name)
        if os.access(path, os.X_OK) and not os.path.isdir(path):
            return path
    return shutil.which(name)


def _write_stub_script(path, text):
    """Write @text to @path as an executable script."""
    with open(path, "w") as fh:
        fh.write(text)
    os.chmod(path, 0o755)


# The network wrapper of a stub host.  The editor there is the root of a namespace, so that the files the setup
# made count as the system's; a wrapper it starts must map root on root, which needs CAP_SETFCAP.  The AppArmor
# profile of passt before 2026-09-25 (Ubuntu 26.04 has it) does not allow that one, so pasta fails there and the
# rows would judge a machine with no network, where a user, who is no root, has one.
PASTA_PROGRAM = "/usr/bin/pasta"
PASTA_UNDER_ITS_PROFILE = "/usr/bin/pasta.avx2"      # its other name, held by the same profile
PASTA_STARTER_NAME = "pasta-as-the-user"
PASTA_STARTER_TEXT = """#!/bin/sh
exec %s %s "$@"
"""


@functools.lru_cache(maxsize=None)
def pasta_refuses_a_namespace_root():
    """True where pasta is there and makes no network for the root of a user namespace."""
    unshare = _core_program("unshare")        # the answer is kept, so it is not asked through a row's own PATH
    if not unshare or not os.access(PASTA_PROGRAM, os.X_OK):
        return False
    return _run_status([unshare, "-Urn", PASTA_PROGRAM, "--config-net", "--quiet", "--", TRUE_PROGRAM]) != 0


def pasta_step(folder, mount):
    """The setup script's line (@mount: its mount program) that makes pasta start as the user it is started by on a desktop, or a line
    that does nothing where the root of a namespace gets a network too.

    An overlay over /usr/bin names a starter `pasta`; the starter goes back to the user's own number and runs
    the real program, under the profile the machine holds it with where it has a second name for it."""
    if not pasta_refuses_a_namespace_root():
        return ":"
    upper, work = os.path.join(folder, "bin-upper"), os.path.join(folder, "bin-work")
    for made in (upper, work):
        os.makedirs(made, exist_ok=True)
    real = PASTA_UNDER_ITS_PROFILE
    if not os.access(real, os.X_OK):
        real = os.path.join(folder, "pasta-real")
        shutil.copy(PASTA_PROGRAM, real)
    _write_stub_script(os.path.join(upper, PASTA_STARTER_NAME),
                       PASTA_STARTER_TEXT % (back_to_the_user(), shlex.quote(real)))
    link = os.path.join(upper, os.path.basename(PASTA_PROGRAM))
    if not os.path.islink(link):
        os.symlink(PASTA_STARTER_NAME, link)
    return _overlay_step(mount, "/usr/bin", upper, work)


def _overlay_step(mount, over, upper, work):
    """The setup script's lines that lay @upper over the folder @over.

    The kernel makes a folder with no permission at all inside @work and leaves it there: nobody could
    remove a row's folder afterwards, so its owner may open it again."""
    return ("%s -t overlay overlay -o lowerdir=%s,upperdir=%s,workdir=%s %s || exit 1\n%s 700 %s || exit 1"
            % (shlex.quote(mount), over, shlex.quote(upper), shlex.quote(work), over,
               shlex.quote(_core_program("chmod")), shlex.quote(os.path.join(work, "work"))))


def _resolv_step(folder, resolv, mount, resolv_link, run_file, readlink, make_folder, tools):
    """The setup script's lines that make /etc/resolv.conf: the stub's file bound over it, or, when
    @resolv_link is given, a link with that text (laid in an overlay over /etc, so no file of the machine
    is touched); @run_file, a path in /run, is then made with the stub's text in a /run of its own."""
    quoted_mount = shlex.quote(mount)
    hide_run = ("[ ! -d /run ] || %s -t tmpfs none /run || exit 1\n"
                "[ -L /var/run ] || [ ! -d /var/run ] || %s -t tmpfs none /var/run || exit 1"
                % (quoted_mount, quoted_mount))
    if resolv_link is None:
        # /etc/resolv.conf is often a link into /run: the file it ends at is read before /run is hidden,
        # made again in the new /run, and the stub's file bound over that one.
        return "\n".join([
            "resolv_target=$(%s -f /etc/resolv.conf) || exit 1" % shlex.quote(readlink),
            hide_run,
            'case $resolv_target in /run/*) %s -p "${resolv_target%%/*}" && : > "$resolv_target" || exit 1 ;; esac'
            % shlex.quote(make_folder),
            '%s --bind %s "$resolv_target" || exit 1' % (quoted_mount, shlex.quote(resolv))])
    upper, work = os.path.join(folder, "etc-upper"), os.path.join(folder, "etc-work")
    for made in (upper, work):
        os.makedirs(made, exist_ok=True)
    lines = [_overlay_step(mount, "/etc", upper, work),
             "%s /etc/resolv.conf && %s -s %s /etc/resolv.conf || exit 1"
             % (shlex.quote(tools["rm"]), shlex.quote(tools["ln"]), shlex.quote(resolv_link))]
    lines.append(hide_run)
    if run_file is not None:
        top = "/" + run_file.split("/")[1]              # /run, or /mnt for the link WSL makes
        lines += ["%s -t tmpfs none %s || exit 1" % (shlex.quote(mount), shlex.quote(top)),
                  "%s -p %s && %s %s %s || exit 1"
                  % (shlex.quote(make_folder), shlex.quote(os.path.dirname(run_file)), shlex.quote(tools["cp"]),
                     shlex.quote(resolv), shlex.quote(run_file))]
    return "\n".join(lines)


def stub_host(folder, real, resolv_link=None, run_file=None):
    """Make a stub host in @folder and return it.

    @folder: a folder the row owns; @real: the program to start inside it
    (the editor, named wpe).  The StubHost's `editor` is a script named `wpe`
    in @folder that starts @real inside a fresh stub host each time it runs.
    @resolv_link: the text of a link /etc/resolv.conf is made in the stub host (a file bound over it
    when None); @run_file: a file of /run the stub's resolver text is copied to, for a link that ends there.
    Raises RuntimeError naming the missing program when the machine lacks one;
    a row declares needs("fact:stub-host") first so it never gets here.
    """
    paths = {name: (_core_program if name in STUB_CORE_PROGRAMS else _stub_program)(name) for name in STUB_PROGRAMS}
    missing = [name for name, path in paths.items() if path is None]
    if missing:
        raise RuntimeError("no %s on this host" % ", ".join(missing))
    folder = str(folder)
    resolv = os.path.join(folder, STUB_RESOLV_NAME)
    ready = os.path.join(folder, STUB_READY_NAME)
    setup = os.path.join(folder, STUB_SETUP_NAME)
    editor = os.path.join(folder, STUB_EDITOR_NAME)
    with open(resolv, "w") as fh:
        fh.write("nameserver %s\n" % STUB_ADDRESS)
    if not os.path.exists(ready):
        os.mkfifo(ready)
    quoted = {key: shlex.quote(value) for key, value in dict(
        ip=paths["ip"], mount=paths["mount"], python=paths["python3"], unshare=paths["unshare"],
        resolv=resolv, ready=ready, setup=setup, real=real,
        resolver=STUB_RESOLVER_SCRIPT, address=STUB_ADDRESS, link=STUB_UPLINK_NAME,
        uplink=STUB_UPLINK, gateway=STUB_GATEWAY).items()}
    quoted["resolv_step"] = _resolv_step(folder, resolv, paths["mount"], resolv_link, run_file,
                                     paths["readlink"], paths["mkdir"], paths)
    quoted["pasta_step"] = pasta_step(folder, paths["mount"])
    _write_stub_script(setup, STUB_SETUP_TEXT % quoted)
    _write_stub_script(editor, STUB_EDITOR_TEXT % quoted)
    return StubHost(editor, STUB_NAME, STUB_ANSWER, STUB_ADDRESS)


# The loopback-only host: user, network, mount and process namespaces with the
# loopback interface up and nothing else, so a name lookup or a connect to
# any address but this machine's own fails at once and no packet leaves the
# machine.  An empty /run hides the machine's daemons, whose sockets a
# network namespace does not cut off: nss-resolve, nscd, avahi or the
# docker socket would otherwise look a name up or connect on the real network
# for the row.  Started the same way as the stub host, by a script named `wpe`.
LOOPBACK_SETUP_NAME = "loopback-setup.sh"
LOOPBACK_SETUP_TEXT = """#!/bin/sh
# Runs as the namespace's own root, then becomes the program it is given.
%(ip)s link set lo up || exit 1
%(mount)s -t tmpfs none /run || exit 1
[ -L /var/run ] || %(mount)s -t tmpfs none /var/run || exit 1
exec "$@"
"""
LOOPBACK_PROGRAMS = ("unshare", "ip", "mount")


def loopback_only_editor(folder, real):
    """Make a loopback-only host in @folder and return the editor script's path.

    @folder: a folder the row owns; @real: the program to start inside it
    (the editor, named wpe).  The script named `wpe` in @folder starts @real
    in namespaces whose only network is the loopback.  Raises RuntimeError
    naming the missing program; a row declares needs("fact:stub-host") first,
    which asks for the same programs, so it never gets here.
    """
    paths = {name: _stub_program(name) for name in LOOPBACK_PROGRAMS}
    missing = [name for name, path in paths.items() if path is None]
    if missing:
        raise RuntimeError("no %s on this host" % ", ".join(missing))
    folder = str(folder)
    setup = os.path.join(folder, LOOPBACK_SETUP_NAME)
    editor = os.path.join(folder, STUB_EDITOR_NAME)
    quoted = {key: shlex.quote(value) for key, value in dict(
        ip=paths["ip"], mount=paths["mount"], unshare=paths["unshare"], setup=setup,
        real=real).items()}
    _write_stub_script(setup, LOOPBACK_SETUP_TEXT % quoted)
    _write_stub_script(editor, STUB_EDITOR_TEXT % quoted)
    return editor


def _ask_stub_host():
    """`yes`, or `no: <why>`: a stub host starts here and its stand-in server answers."""
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        try:
            host = stub_host(folder, TRUE_PROGRAM)
        except RuntimeError as exc:
            return "no: %s" % exc
        status = _run_status([host.editor])
        return YES if status == 0 else "no: the stub host did not start"
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def _ask_port_rules():
    """`yes`, or `no: <why>`: a loopback room takes the route rules that refuse a port."""
    from loopback_room import Room        # it starts processes: only when the fact is asked
    try:
        room = Room()
    except (OSError, RuntimeError, TypeError) as exc:
        return "no: no loopback room: %s" % exc
    try:
        room.refuse_at_once(9)
        return YES
    except RuntimeError as exc:
        return "no: %s" % exc
    finally:
        room.close()


def stub_host_check(folder, resolv_link=None, run_file=None):
    """Make the same stub host as a row will, in a folder of its own beside @folder, run its setup once with
    `true` in place of the editor, and raise RuntimeError with what the setup wrote on stderr when it fails,
    so a row whose host cannot be made says why at once instead of waiting for an editor that never started.

    The check has folders of its own: the upper and work folders of an overlay are in use by one mount at a
    time, and the namespace of the check is not gone when the row's own start comes."""
    probe = os.path.join(os.path.dirname(str(folder)), "stub-probe")
    os.makedirs(probe, exist_ok=True)
    stub_host(probe, TRUE_PROGRAM, resolv_link=resolv_link, run_file=run_file)
    said = []
    status = _run_status([_stub_program("unshare"), "-Urnmpf", "--kill-child", "--mount-proc",
                          os.path.join(probe, STUB_SETUP_NAME), TRUE_PROGRAM], said=said)
    if status != 0:
        raise RuntimeError("the stub host did not start (status %s): %s" % (status, " / ".join(said) or "no message"))


def _ask_renamed_tool_runs():
    """`yes` or `no`: a copy of the system `sleep` under another name, run with 0.

    A multicall program picks its job from its own name, so the copy of one
    ends at once with an error where a plain program would simply run."""
    sleep = shutil.which("sleep")
    if not sleep:
        return MISSING_FORMAT % "sleep"
    folder = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        copy = os.path.join(folder, "xwpe-renamed-tool")
        shutil.copy(sleep, copy)
        return YES if _run_status([copy, "0"]) == 0 else NO
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def _is_loopback(word):
    """True for a loopback address, False for another one, None for a word that is none."""
    try:
        return ipaddress.ip_address(word.split("%")[0]).is_loopback
    except ValueError:
        return None


def _ask_resolver():
    """`direct`, `loopback-only` or `none`: the shape of the resolver file.
    The addresses themselves are never kept."""
    try:
        with open(RESOLV_CONF) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return "none"
    seen = [_is_loopback(parts[1]) for parts in (line.split() for line in lines)
            if len(parts) >= 2 and parts[0] == "nameserver"]
    seen = [loopback for loopback in seen if loopback is not None]
    if not seen:
        return "none"
    return "loopback-only" if all(seen) else "direct"


def _ask_git_guessed_identity():
    """`guessed` or `refused`: whether git invents a commit identity for an
    account with no configuration (an empty home, no GIT_* variable).  The
    identity itself is never read."""
    if not host_git.real_path():
        return MISSING_FORMAT % "git"
    home = tempfile.mkdtemp(prefix="xwpe-fact-")
    try:
        # The sandbox passes git only the GIT_* identity names and no EMAIL
        # (we_contain.c, contain_git_identity), so neither may reach this probe.
        env = {k: v for k, v in os.environ.items()
               if not k.startswith("GIT_") and k not in IDENTITY_VARIABLES}
        env.update(HOME=home, XDG_CONFIG_HOME=home, GIT_CONFIG_NOSYSTEM="1",
                   GIT_CONFIG_GLOBAL=os.devnull)
        status = _run_status(host_git.argv(["var", "GIT_COMMITTER_IDENT"]), env)
    finally:
        shutil.rmtree(home, ignore_errors=True)
    return "guessed" if status == 0 else "refused"


INHERITED_SIGNALS_UNKNOWN = "unknown (no /proc status here)"


def _ask_inherited_signals():
    """The ignored and blocked signal sets of the process that started this one, as hex.

    The parent's, not our own: the interpreter sets SIGPIPE and SIGXFSZ to
    ignored for itself at startup, so its own status always shows them.  The
    parent is the step's shell under --facts and the launching shell under
    pytest, which is the state a row's child inherits."""
    found = {}
    status = os.path.join(PROC_ROOT, str(os.getppid()), "status")
    if not os.path.exists(status):
        # No /proc status: the system has no signal sets to read by this
        # route, and its own ps(1) spelling is not recorded here.  The fact
        # says so; a row that needs the sets reads "unknown".
        return INHERITED_SIGNALS_UNKNOWN
    with open(status) as fh:
        for line in fh:
            key, _, value = line.partition(":")
            if key in ("SigIgn", "SigBlk") and re.fullmatch(r"[0-9a-fA-F]+", value.strip()):
                found[key] = value.strip()
    return "SigIgn=%s SigBlk=%s" % (found["SigIgn"], found["SigBlk"])


def _ask_kernel():
    """The kernel release, as `uname -r` prints it."""
    return os.uname().release


def _mount_point(raw):
    """A mount point as /proc/mounts writes it (a space is \\040)."""
    return re.sub(r"\\([0-7]{3})", lambda m: chr(int(m.group(1), 8)), raw)


def _ask_tmp_filesystem():
    """The filesystem type holding the temporary folder this session uses."""
    where = os.path.realpath(tempfile.gettempdir())
    best, kind = "", None
    with open(MOUNTS_FILE) as fh:
        for line in fh:
            parts = line.split()
            if len(parts) < 3:
                continue
            point = _mount_point(parts[1])
            inside = where == point or where.startswith(point.rstrip("/") + "/")
            if inside and len(point) > len(best):
                best, kind = point, parts[2]
    return kind or UNKNOWN_FORMAT % "no mount found"


def _ask_compositor():
    """The compositor's version, asked only where the Wayland layer can run."""
    if layer_unmet("Wayland GUI layer", WAYLAND_LAYER_TOOLS):
        return "not asked (the Wayland layer cannot run here)"
    line = _first_line_of(["weston", "--version"], WESTON_VERSION_LINE)
    return line or UNKNOWN_FORMAT % "unexpected output"


def _ask_git():
    """The git version line, or why there is none."""
    if not host_git.real_path():
        return MISSING_FORMAT % "git"
    return _first_line_of(host_git.argv(["--version"]), GIT_VERSION_LINE) or UNKNOWN_FORMAT % "unexpected output"


def _ask_git_named_hooks():
    """`yes` when git runs the hooks a settings file names (hook.<name>.command, git 2.54 on)."""
    line = _ask_git()
    numbers = re.match(r"git version (\d+)\.(\d+)", line)
    return YES if numbers and tuple(map(int, numbers.groups())) >= (2, 54) else "no: %s" % line


def _ask_bubblewrap():
    """The bubblewrap version line, or why there is none."""
    bwrap = _wrapper("bwrap")
    if not bwrap:
        return MISSING_FORMAT % "bubblewrap"
    return _first_line_of([bwrap, "--version"], BWRAP_VERSION_LINE) or UNKNOWN_FORMAT % "unexpected output"


def _ask_python_xlib():
    """`yes` when SYSTEM_PYTHON loads the modules the X11 stand-in programs are written with."""
    return _first_line_of([SYSTEM_PYTHON, "-c", PYTHON_XLIB_QUESTION], PYTHON_XLIB_ANSWER) \
        or "no: %s does not run" % SYSTEM_PYTHON


def _ask_glibc():
    """`yes` when the C library is glibc, whose heap checker a row can preload."""
    found = os.confstr("CS_GNU_LIBC_VERSION") or ""
    return YES if found.startswith("glibc") else "no: the C library is not glibc"


def _ask_one_name_disk():
    """`yes` when the disk of the temporary folder takes two spellings of a name for one (macOS)."""
    with tempfile.NamedTemporaryFile(prefix="xwpe-Spelled-") as made:
        folder, name = os.path.split(made.name)
        return YES if os.path.exists(os.path.join(folder, name.swapcase())) else "no: the disk tells them apart"


# In report order.  A fact a row may declare (needs("fact:...")) has its skip
# sentence in DECLARABLE; every other fact is supplied by the harness or only
# reported, and a row may not skip for it.
FACTS = collections.OrderedDict([
    ("namespaces", Fact(_ask_namespaces, "the editor's bubblewrap starts here")),
    ("open-network", Fact(_ask_open_network, "pasta and ip are installed for a network-open sandbox")),
    ("landlock-abi", Fact(_ask_landlock_abi, "the Landlock level the built helper measures")),
    ("landlock-6", Fact(_ask_landlock_6, "the kernel's Landlock holds a command without bubblewrap (level 6)")),
    ("landlock-9", Fact(_ask_landlock_9,"the kernel's Landlock scopes path sockets (level 9)")),
    ("landlock-10", Fact(_ask_landlock_10, "the kernel's Landlock refuses UDP (level 10)")),
    ("plain-userns", Fact(_ask_plain_userns, "an unprivileged `unshare -Ur` runs")),
    ("bind-mount", Fact(_ask_bind_mount, "a bind mount made in own mounts, then a command run as the user")),
    ("fuse-mount", Fact(_ask_fuse_mount, "a FUSE folder mounts in own namespaces")),
    ("address-space-limit", Fact(_ask_address_space_limit,"this system enforces an address-space limit (RLIMIT_AS)")),
    ("ld-preload", Fact(_ask_ld_preload, "a program started with LD_PRELOAD loads the library it names")),
    ("glibc", Fact(_ask_glibc, "the C library is glibc, with its preloadable heap checker")),
    ("sanitizers", Fact(_ask_sanitizers,"gcc builds a program with the address and undefined-behaviour checkers")),
    ("sanitizer-leaks", Fact(_ask_sanitizer_leaks, "the sanitizer reports memory a program lost")),
    ("sanitizer-lines", Fact(_ask_sanitizer_lines, "the sanitizer's report names the file and line of a fault")),
    ("long-program-name", Fact(_ask_long_program_name, "the system's cc writes a program named by 252 bytes")),
    ("one-name-disk", Fact(_ask_one_name_disk, "the temporary folder's disk takes two spellings of a name for one")),
    ("stub-host", Fact(_ask_stub_host,"a stub host (loopback resolver, own namespaces) can be made")),
    ("port-rules", Fact(_ask_port_rules, "a namespace of one's own takes a route rule that refuses a port")),
    ("make-names-its-line", Fact(_ask_make_names_its_line, "make names the makefile's line of a failed recipe")),
    ("gdb-kill-is-the-end", Fact(_ask_gdb_kill_is_the_end, "gdb reports a SIGKILL at once as the program's end")),
    ("gdb-safe-path", Fact(_ask_gdb_safe_path, "gdb can be told which folders it may load scripts from")),
    ("gdb-python", Fact(_ask_gdb_python, "gdb runs Python scripts")),
    ("gdb-gets-the-interrupt", Fact(_ask_gdb_gets_the_interrupt, "Pause sends the interrupt to gdb itself")),
    ("qsort-nests", Fact(_ask_qsort_nests, "two finishes or more lead out of a large sort's comparator")),
    ("python-xlib", Fact(_ask_python_xlib, "the system's own Python loads python-xlib")),
    ("file-holders", Fact(_ask_file_holders, "the host can say which processes hold a file open (procfs or lsof)")),
    ("read-count", Fact(_ask_read_count, "the host counts the read calls a process makes")),
    ("renamed-tool-runs", Fact(_ask_renamed_tool_runs, "a copied system tool runs under another name")),
    ("resolver", Fact(_ask_resolver, "the shape of the resolver file")),
    ("git-guessed-identity", Fact(_ask_git_guessed_identity, "git invents an identity for a bare account")),
    ("inherited-signals", Fact(_ask_inherited_signals, "the signals a step starts with ignored or blocked")),
    ("kernel", Fact(_ask_kernel, "the kernel release")),
    ("tmp-filesystem", Fact(_ask_tmp_filesystem, "the filesystem of the temporary folder")),
    ("compositor", Fact(_ask_compositor, "the Wayland compositor's version")),
    ("git", Fact(_ask_git, "the git version")),
    ("git-named-hooks", Fact(_ask_git_named_hooks, "git runs the hooks a settings file names")),
    ("bubblewrap", Fact(_ask_bubblewrap, "the bubblewrap version")),
])
DECLARABLE = {
    "git-named-hooks": "this host's git runs no hook a settings file names (2.54 or later needed): %s",
    "namespaces": "this host gives no namespaces: %s",
    "open-network": "this host gives no open network: %s",
    "plain-userns": "this host refuses a plain user namespace (unshare -Ur): %s",
    "landlock-6": "this kernel's Landlock cannot hold a command without bubblewrap (level 6 needed): %s",
    "landlock-9": "this kernel's Landlock does not scope path sockets (level 9 needed): %s",
    "landlock-10": "this kernel's Landlock does not refuse UDP (level 10 needed): %s",
    "bind-mount": "this host cannot make a bind mount in own mounts and run a command as the user: %s",
    "fuse-mount": "this host cannot mount a FUSE folder in namespaces of its own: %s",
    "address-space-limit": "this system does not enforce an address-space limit: %s",
    "ld-preload": "this host's loader does not honour LD_PRELOAD (a row that interposes a library cannot run): %s",
    "glibc": "this host's C library has no preloadable heap checker: %s",
    "sanitizers": "this host's gcc cannot build and run a program with the sanitizers: %s",
    "sanitizer-leaks": "this host's sanitizer has no leak check: %s",
    "sanitizer-lines": "this host's sanitizer finds no symbolizer for its report: %s",
    "long-program-name": "this system's cc cannot write a program named by 252 bytes: %s",
    "one-name-disk": "no row here can write his file under another spelling of its name: %s",
    "stub-host": "this host cannot make a stub host (a loopback resolver in namespaces of its own): %s",
    "port-rules": "this host takes no route rule that refuses a port (ip rule): %s",
    "make-names-its-line": "this make does not name the line of a failed recipe (GNU make 4.0 or later needed): %s",
    "gdb-kill-is-the-end": "this system's gdb does not report a SIGKILL at once as the program's end: %s",
    "gdb-safe-path": "this system's gdb is older than 7.5, which the editor refuses to start: %s",
    "gdb-python": "this system's gdb was built without Python: %s",
    "gdb-gets-the-interrupt": "gdb is not sent the interrupt of a Pause here: %s",
    "qsort-nests": "no stop lies between two finishes out of this C library's sort: %s",
    "python-xlib": "the system's own Python has no python-xlib, which the row's stand-in program needs: %s",
    "file-holders": "this host cannot say which processes hold a file open: %s",
    "read-count": "this host keeps no count of the read calls of a process: %s",
}


def fact(name):
    """The answer of fact @name, asked once per session, as a short string.

    Never raises: a probe that fails answers `unknown (<exception class>)`,
    which is itself a line of the report.  The exception's message is dropped
    because it may carry a path, an account or a host name."""
    if name not in _fact_answers:
        try:
            answer = FACTS[name].ask()
        except Exception as exc:
            answer = UNKNOWN_FORMAT % type(exc).__name__
        _fact_answers[name] = answer
    return _fact_answers[name]


def bubblewrap_version():
    """The installed bubblewrap's (major, minor), or None when it cannot be told.

    A row whose expectation differs by bubblewrap release (0.12 is the first
    that takes mount options longer than one page) reads it here, from the
    version line the facts ask once per session."""
    found = re.search(r"bubblewrap (\d+)\.(\d+)", fact("bubblewrap"))
    if not found:
        return None
    return (int(found.group(1)), int(found.group(2)))


def fact_reason(name):
    """None when the declarable fact @name holds, else the sentence a skip says.

    The sentence names the fact and its value ("this host gives no
    namespaces: bwrap refused a user namespace ...").  Only a fact of
    DECLARABLE has one: the others are supplied or reported, and a row never
    skips for them."""
    if name not in FACTS:
        raise ValueError("no such fact: %s" % name)
    if name not in DECLARABLE:
        raise ValueError("fact %s is reported only; a row cannot declare it" % name)
    answer = fact(name)
    if answer == YES:
        return None
    return DECLARABLE[name] % answer.split(": ", 1)[-1]


def fact_holds(name):
    """True when the declarable fact @name holds on this host.

    For code that BUILDS something from the answer (the pane word a
    sandboxed editor shows, the choice of a parameter list), never to decide
    a skip: a skip is declared with needs("fact:<name>")."""
    return fact_reason(name) is None


def fact_spec_name(spec):
    """The fact a spec of needs() names ("fact:namespaces" gives "namespaces"),
    or None when the spec names a tool."""
    return spec[len(FACT_PREFIX):] if spec.startswith(FACT_PREFIX) else None


def fact_unmet(spec):
    """The skip reason of the fact spec @spec, or None when the fact holds.

    The reason starts with the spec ("fact:namespaces: this host gives no
    namespaces: ..."), so a harness matcher that looks for the declared need
    in the skip text finds it, as it does for a tool."""
    reason = fact_reason(fact_spec_name(spec))
    return None if reason is None else "%s: %s" % (spec, reason)


def facts_report():
    """Every fact as "name: answer", in table order."""
    return ["%s: %s" % (name, fact(name)) for name in FACTS]


def facts_header():
    """The lines a session log starts with so a red row is read against the
    facts of the machine that ran it."""
    return ["host facts:"] + ["  " + line for line in facts_report()]


def main(argv):
    """`--facts` prints the report and exits 0 whatever it found; 2 for anything else."""
    if argv[1:] != ["--facts"]:
        print("usage: host_tools.py --facts")
        return 2
    for line in facts_report():
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
