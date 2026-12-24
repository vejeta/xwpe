"""The command line of xwpe-contain, run the way a lane runs it.

`xwpe-contain --workspace DIR [options] -- PROGRAM...` holds PROGRAM by the same
owner as the assistant's own commands.  Each row runs the built program as a
lane would and reads what comes back: the exit number, the words on the
standard error, the report line, and what the probe (tests/contain_probe.py)
saw from inside.  Every row creates what it probes (its own socket, its own
home with a marker file) and each breach has a control that shows the probe can
reach the thing when nothing holds the command, so a pass is the owner's doing.

Set XWPE_CONTAIN_BIN to run the rows against another build of the program: on a
build that has no command line (the helper alone) every row is red.
"""
import fcntl
import os
import pathlib
import re
import shutil
import socket
import stat
import struct
import subprocess
import sys
import termios
import threading
import uuid

import pytest

import gui_owner
import host_git
from build_config import requires
from contain_support import MARKER, PROBE_SRC, home_outside_emptied, probe_lines
from host_tools import needs, own_mounts_argv, bind_step
from procinfo import start_ticks

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PYTHON = shutil.which("python3") or "/usr/bin/python3"
RUN_TIMEOUT_S = 60
EXIT_USAGE, EXIT_NO_PLACE, EXIT_REFUSED, EXIT_NOT_RUN, EXIT_NOT_FOUND = 64, 66, 69, 126, 127
SIGTERM_EXIT = 128 + 15
REPORT_HEAD = "xwpe-contain: "

pytestmark = requires("enable-ai")


def helper_path():
    """The program under test."""
    return os.environ.get("XWPE_CONTAIN_BIN") or os.path.join(ROOT, "xwpe-contain")


@pytest.fixture
def face(tmp_path):
    """A way to run the face: `run(args, env=None)` returns the finished process (text out and err).

    The environment is built here, never the test runner's: a home and a state folder inside the
    row's own folder, and the system's PATH."""
    if not os.access(helper_path(), os.X_OK):
        pytest.skip("xwpe-contain is not built (configure --enable-ai)")
    home = tmp_path / "home"
    home.mkdir(exist_ok=True)

    def run(args, env=None, timeout=RUN_TIMEOUT_S, wrap=None):
        """@wrap: a function that gives the vector to run for the face's own (own mounts, say)."""
        full = {"PATH": "/usr/bin:/bin", "HOME": str(home), "XDG_STATE_HOME": str(tmp_path / "state"),
                "XDG_CONFIG_HOME": str(tmp_path / "config"), "LANG": "C"}
        full.update(env or {})
        argv = [helper_path()] + list(args)
        return subprocess.run(wrap(argv) if wrap else argv, capture_output=True, text=True,
                              env=full, timeout=timeout)
    run.home = home
    return run


@pytest.fixture
def workspace(tmp_path):
    """The lane's workspace, with the probe in it."""
    ws = tmp_path / "ws"
    ws.mkdir()
    shutil.copyfile(PROBE_SRC, str(ws / "contain_probe.py"))
    return ws


def probe_argv(ws, *args):
    """The command that runs one probe (or `proof`) inside the lane."""
    return [PYTHON, "-I", str(ws / "contain_probe.py")] + [str(a) for a in args]


# @scenario SC-ai-contain-face-usage
def test_a_line_that_cannot_be_read_stops_before_anything_runs(face, workspace):
    ran = workspace / "ran"
    nothing = face([])
    assert nothing.returncode == EXIT_USAGE, nothing.stderr
    assert "usage: xwpe-contain" in nothing.stderr
    bogus = face(["--workspace", str(workspace), "--bogus", "1", "--", "/usr/bin/touch", str(ran)])
    assert bogus.returncode == EXIT_USAGE and "--bogus" in bogus.stderr
    no_end = face(["--workspace", str(workspace), "/usr/bin/touch", str(ran)])
    assert no_end.returncode == EXIT_USAGE
    bad_env = face(["--workspace", str(workspace), "--env", "LD_PRELOAD=/x.so", "--",
                    "/usr/bin/touch", str(ran)])
    assert bad_env.returncode == EXIT_USAGE and "cannot be given" in bad_env.stderr
    assert not ran.exists(), "a command ran although its line could not be read"
    helped = face(["--help"])
    assert helped.returncode == 0 and helped.stdout.startswith("usage: xwpe-contain")


# @scenario SC-ai-contain-face-env
def test_a_variable_the_sandbox_sets_for_git_cannot_be_given_and_a_plain_one_can(face, workspace):
    ran = workspace / "ran"
    base = ["--workspace", str(workspace)]
    for name in ("GIT_CONFIG_COUNT", "GIT_CONFIG_PARAMETERS", "GIT_DIR", "GIT_EXEC_PATH"):
        refused = face(base + ["--env", name + "=0", "--", "/usr/bin/touch", str(ran)])
        assert refused.returncode == EXIT_USAGE, (name, refused.stderr)
        assert "--env " + name in refused.stderr and "cannot be given" in refused.stderr, refused.stderr
    assert not ran.exists(), "a command ran although its line could not be read"
    plain = face(base + ["--env", "GITHUB_REF=x", "--", "/bin/sh", "-c", 'echo "[$GITHUB_REF]"'])
    assert plain.stdout == "[x]\n", plain.stderr
    author = face(base + ["--env", "GIT_AUTHOR_NAME=someone", "--", "/bin/sh", "-c", 'echo "[$GIT_AUTHOR_NAME]"'])
    assert author.stdout == "[someone]\n", author.stderr


LOADS_CODE = ["GLIBC_TUNABLES=glibc.malloc.check=3", "GCONV_PATH=/tmp/x", "LD_DEBUG=all", "LD_BIND_NOW=1",
              "LOCPATH=/tmp/x", "NLSPATH=/tmp/x", "BASH_ENV=/tmp/x", "ENV=/tmp/x", "DYLD_INSERT_LIBRARIES=/x.dylib",
              "SHELLOPTS=xtrace", "PS4=$(id)", "PROMPT_COMMAND=id", "ZDOTDIR=/tmp/x", "BASH_FUNC_f%%=() { id; }",
              "PYTHONSTARTUP=/tmp/x.py", "PERL5OPT=-Mx", "RUBYOPT=-rx", "NODE_OPTIONS=--require=x",
              "JAVA_TOOL_OPTIONS=-javaagent:x.jar", "_JAVA_OPTIONS=-javaagent:x.jar",
              "JDK_JAVA_OPTIONS=-javaagent:x.jar", "GETCONF_DIR=/tmp/x"]
PASSED_ON_PURPOSE = ["INPUTRC=/tmp/x", "BASHOPTS=extglob", "PYTHONPATH=/tmp/x", "PERL5LIB=/tmp/x", "RUBYLIB=/tmp/x",
                     "NODE_PATH=/tmp/x", "CLASSPATH=/tmp/x"]


# @scenario SC-ai-contain-face-env-loader
def test_what_the_loader_and_the_c_library_read_to_load_code_never_reaches_the_command(face, workspace):
    """The environment is built from nothing: the caller's own names of this class are not in it, listed or not."""
    # On macOS dyld reads DYLD_INSERT_LIBRARIES for the helper itself, before any line of it runs, and ends
    # it ("inserted dylib could not be loaded"): the caller of this row cannot hold that name there.
    held = [item for item in LOADS_CODE
            if not (sys.platform == "darwin" and item.startswith("DYLD_"))]
    caller = dict(item.split("=", 1) for item in held)
    names = [item.split("=", 1)[0] for item in held]
    listed = dict(caller, XWPE_AI_CONTAIN_ENV=",".join(names))
    for env in (caller, listed):
        done = face(["--workspace", str(workspace), "--", "/usr/bin/env"], env=env)
        assert done.returncode == 0, done.stderr
        got = {line.split("=", 1)[0] for line in done.stdout.splitlines()}
        assert not got & set(names), "reached the command: %s" % sorted(got & set(names))


# @scenario SC-ai-contain-face-env-loader
@pytest.mark.parametrize("given", LOADS_CODE)
def test_a_lane_may_not_give_a_name_the_loader_or_the_c_library_reads_to_load_code(face, workspace, given):
    ran = workspace / "ran"
    refused = face(["--workspace", str(workspace), "--env", given, "--", "/usr/bin/touch", str(ran)])
    assert refused.returncode == EXIT_USAGE, (given, refused.stderr)
    assert "--env " + given.split("=")[0] in refused.stderr and "cannot be given" in refused.stderr, refused.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-env-loader
def test_a_listed_name_that_is_never_given_is_told_at_the_start_by_its_name(face, workspace):
    env = {"XWPE_AI_CONTAIN_ENV": "GOCACHE,GLIBC_TUNABLES,PERL5OPT,LD_LIBRARY_PATH", "GLIBC_TUNABLES": "x"}
    told = face(["--workspace", str(workspace), "--", "/usr/bin/true"], env=env)    # macOS has no /bin/true
    assert told.returncode == 0, told.stderr
    assert "not given to the command: GLIBC_TUNABLES (" in told.stderr, told.stderr
    assert "GOCACHE" not in told.stderr and "LD_LIBRARY_PATH" not in told.stderr, told.stderr
    assert "PERL5OPT" not in told.stderr, "a listed name that is not set is not told:\n" + told.stderr
    quiet = face(["--workspace", str(workspace), "--", "/usr/bin/true"], env={"XWPE_AI_CONTAIN_ENV": "GOCACHE"})
    assert "not given to the command" not in quiet.stderr, quiet.stderr


# @scenario SC-ai-contain-face-env-loader
def test_the_names_that_only_find_code_in_the_shown_folders_pass_on_purpose(face, workspace):
    """Search paths and switches name data or folders of the view and run nothing by themselves."""
    for given in PASSED_ON_PURPOSE:
        name, value = given.split("=", 1)
        done = face(["--workspace", str(workspace), "--env", given, "--", "/bin/sh", "-c", 'echo "[$%s]"' % name])
        assert done.returncode == 0 and done.stdout == "[%s]\n" % value, (given, done.stdout, done.stderr)


# @scenario SC-ai-contain-face-env
def test_a_name_the_user_keeps_and_the_sandbox_sets_reaches_the_command_once(face, workspace):
    base = ["--workspace", str(workspace)]
    env = {"XWPE_AI_CONTAIN_ENV": "GOCACHE", "GOCACHE": "/host/x"}
    held = face(base + ["--report", "--", "/usr/bin/env"], env=env)
    assert held.returncode == 0, held.stderr
    if "fs=namespaces" not in held.stdout + held.stderr:
        pytest.skip("the command is not held in namespaces here, so the sandbox sets no cache folder")
    lines = [line for line in held.stdout.splitlines() if line.startswith("GOCACHE=")]
    assert lines == ["GOCACHE=/tmp/go-build"], lines


# @scenario SC-ai-contain-face-exit
def test_the_exit_number_is_the_commands_and_the_faces_own_are_apart(face, workspace, tmp_path):
    base = ["--workspace", str(workspace)]
    assert face(base + ["--", "/bin/sh", "-c", "exit 7"]).returncode == 7
    assert face(base + ["--", "/bin/sh", "-c", "exit 0"]).returncode == 0
    assert face(base + ["--", "/bin/sh", "-c", "kill -TERM $$"]).returncode == SIGTERM_EXIT
    missing = face(base + ["--", "/nonexistent/prog"])
    assert missing.returncode == EXIT_NOT_FOUND and "cannot run /nonexistent/prog" in missing.stderr
    plain = workspace / "plain"
    plain.write_text("x")
    plain.chmod(stat.S_IRUSR | stat.S_IWUSR)
    assert face(base + ["--", str(plain)]).returncode == EXIT_NOT_RUN
    nowhere = face(["--workspace", str(tmp_path / "no-such-folder"), "--", "/bin/true"])
    assert nowhere.returncode == EXIT_NO_PLACE and "--workspace" in nowhere.stderr
    no_place = face(base + ["--rw", str(tmp_path / "no-such-place"), "--", "/bin/true"])
    assert no_place.returncode == EXIT_NO_PLACE and "--rw" in no_place.stderr


# @scenario SC-ai-contain-face-refused
@pytest.mark.parametrize("env", [{}, {"XWPE_AI_CONTAIN_FORCE": "none"}], ids=["system", "no_sandbox"])
def test_a_command_that_cannot_start_ends_as_a_shell_tells_it_with_or_without_a_sandbox(
        face, workspace, env):
    """127 and "cannot run" for a program that is not there, 126 for one that
    is there and cannot be run, with the sentence, whether the system holds
    the command or not."""
    base = ["--workspace", str(workspace)]
    missing = face(base + ["--", "/nonexistent/prog"], env=env)
    assert missing.returncode == EXIT_NOT_FOUND, (missing.returncode, missing.stderr)
    # The sentence is on the standard error, as every shell writes it, with a
    # sandbox or none, and the command's own output (none) stays clean.
    assert "cannot run /nonexistent/prog" in missing.stderr, missing.stderr
    assert missing.stdout == "", missing.stdout
    plain = workspace / "plain"
    plain.write_text("x")
    plain.chmod(stat.S_IRUSR | stat.S_IWUSR)
    refused = face(base + ["--", str(plain)], env=env)
    assert refused.returncode == EXIT_NOT_RUN, (refused.returncode, refused.stderr)
    assert "cannot run %s" % plain in refused.stderr, refused.stderr
    assert refused.stdout == "", refused.stdout


# @scenario SC-ai-contain-face-refused
@pytest.mark.parametrize("env", [{}, {"XWPE_AI_CONTAIN_FORCE": "none"}], ids=["system", "no_sandbox"])
def test_a_path_through_a_file_is_not_found_and_a_script_without_its_interpreter_says_so(
        face, workspace, env):
    """A folder in the path that is a file ends 127 like a missing program, with
    or without a sandbox; a script that is there whose interpreter is not ends
    126 and names the interpreter, as bash does."""
    base = ["--workspace", str(workspace)]
    through = face(base + ["--", "/etc/passwd/x"], env=env)
    assert through.returncode == EXIT_NOT_FOUND, (through.returncode, through.stderr)
    script = workspace / "noint.sh"
    script.write_text("#!/nonexistent/interp\necho hi\n")
    script.chmod(stat.S_IRWXU)
    done = face(base + ["--", str(script)], env=env)
    assert done.returncode == EXIT_NOT_RUN, (done.returncode, done.stderr)
    assert "bad interpreter /nonexistent/interp" in done.stderr, done.stderr


# @scenario SC-ai-contain-face-refused
@pytest.mark.parametrize("env", [{}, {"XWPE_AI_CONTAIN_FORCE": "none"}], ids=["system", "no_sandbox"])
def test_the_names_in_a_not_run_sentence_hold_no_control_byte(face, workspace, env):
    """A script whose first line names an interpreter with a title sequence,
    and a program named with one, are told as text: the terminal that shows
    the sentence is never sent the sequence."""
    title = "\033]0;OWNED\007"
    base = ["--workspace", str(workspace)]
    script = workspace / "hostile.sh"
    script.write_text("#!/nonexistent/%s\necho hi\n" % title)
    script.chmod(stat.S_IRWXU)
    done = face(base + ["--", str(script)], env=env)
    assert done.returncode == EXIT_NOT_RUN, (done.returncode, done.stderr)
    assert "\033" not in done.stderr and "\007" not in done.stderr, repr(done.stderr)
    assert "bad interpreter /nonexistent/^[]0;OWNED^G" in done.stderr, repr(done.stderr)
    missing = face(base + ["--", "/nonexistent/%s" % title], env=env)
    assert "\033" not in missing.stderr and "\007" not in missing.stderr, repr(missing.stderr)
    assert "cannot run /nonexistent/^[]0;OWNED^G" in missing.stderr, repr(missing.stderr)


# @scenario SC-ai-contain-face-refused
@pytest.mark.parametrize("options,word", [
    (["--shape", "cli", "--rw", "/tmp"], "--rw"),
    (["--shape", "cli", "--ro", "/tmp"], "--ro"),
    (["--shape", "cli", "--mask", "/tmp"], "--mask"),
    (["--shape", "cli", "--net", "endpoint", "--forward", "8080"], "--forward"),
    (["--net", "endpoint"], "--net endpoint"),
    (["--forward", "8080"], "--forward"),
])
def test_what_this_build_cannot_hold_is_refused_and_nothing_runs(face, workspace, options, word):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace)] + options + ["--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stderr
    assert word in done.stderr and "not" in done.stderr
    assert not ran.exists(), "the command ran with less than the lane asked for"


# @scenario SC-ai-contain-face-refused-mounts
@pytest.mark.parametrize("options,word", [
    (["--discard", "{ws}/sink"], "--discard"),
    (["--swap", "{ws}:{ws}/state"], "--swap"),
    (["--net", "endpoint", "--forward", "8080"], "--forward"),
])
def test_what_needs_mounts_is_refused_where_the_system_gives_none(face, workspace, options, word):
    (workspace / "sink").write_text("kept\n")
    ran = workspace / "ran"
    asked = [o.format(ws=workspace) for o in options]
    done = face(["--workspace", str(workspace)] + asked + ["--", "/usr/bin/touch", str(ran)],
                env={"XWPE_AI_CONTAIN_FORCE": "none"})
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert word in done.stderr and "not" in done.stderr
    assert not ran.exists(), "the command ran with less than the lane asked for"


# @scenario SC-ai-contain-face-discard
@needs("fact:namespaces")
def test_a_discarded_file_takes_the_writes_and_keeps_nothing(face, workspace):
    sink = workspace / "sink.txt"
    sink.write_text("kept\n")
    writes = "echo lost > %s; cat %s" % (sink, sink)
    held = face(["--workspace", str(workspace), "--discard", str(sink), "--", "/bin/sh", "-c", writes])
    assert held.returncode == 0, held.stdout + held.stderr
    assert held.stdout == "", "a discarded file kept what was written: %r" % held.stdout
    assert sink.read_text() == "kept\n", "the file on the machine changed"
    control = face(["--workspace", str(workspace), "--", "/bin/sh", "-c", writes])
    assert control.stdout == "lost\n" and sink.read_text() == "lost\n", "without --discard the write is kept"


# @scenario SC-ai-contain-face-swap
@needs("fact:namespaces")
def test_a_swapped_folder_is_shown_where_the_program_keeps_its_state(face, workspace, tmp_path):
    state = tmp_path / "state"
    state.mkdir()
    (state / "marker").write_text("task state\n")
    target = workspace / "dotstate"
    target.mkdir()
    program = "cat %s/marker; echo written > %s/new" % (target, target)
    held = face(["--workspace", str(workspace), "--swap", "%s:%s" % (state, target), "--", "/bin/sh", "-c", program])
    assert held.returncode == 0, held.stdout + held.stderr
    assert held.stdout == "task state\n", "the folder was not shown at its place: %r" % held.stdout
    assert (state / "new").read_text() == "written\n", "a write at the place did not reach the folder"
    assert not (target / "new").exists(), "the write went to the place itself"


def git_workspace(ws):
    """Make the lane's workspace a git folder, so its hooks are a place the sandbox keeps read-only."""
    host_git.run(["init", "-q", str(ws)], check=True, capture_output=True)


# @scenario SC-ai-contain-face-swap-closed
@needs("fact:namespaces")
def test_a_swapped_home_shows_no_credential_and_takes_no_write_there(face, workspace):
    home = face.home
    (home / ".ssh").mkdir()
    (home / ".ssh" / "id_key").write_text("PRIVATE\n")
    (home / ".netrc").write_text("machine x password PRIVATE\n")
    target = workspace / "homecopy"
    target.mkdir()
    program = "cat %s/.ssh/id_key %s/.netrc; echo w > %s/.ssh/new; echo w > %s/.netrc; true" % ((target,) * 4)
    held = face(["--workspace", str(workspace), "--swap", "%s:%s" % (home, target), "--", "/bin/sh", "-c", program])
    assert "PRIVATE" not in held.stdout, "a credential was read through the swap: %r" % held.stdout
    assert not (home / ".ssh" / "new").exists(), "a file was written into the credential folder through the swap"
    assert (home / ".netrc").read_text() == "machine x password PRIVATE\n", "the credential file was changed"


# @scenario SC-ai-contain-face-swap-closed
@needs("fact:namespaces")
@pytest.mark.parametrize("source,inner", [("ws/.git", "hooks"), ("ws", ".git/hooks")])
def test_a_swapped_git_folder_takes_no_hook(face, workspace, tmp_path, source, inner):
    git_workspace(workspace)
    target = tmp_path / "shown"
    target.mkdir()
    src = tmp_path / source
    program = "echo '#!/bin/sh' > %s/%s/pre-commit; true" % (target, inner)
    held = face(["--workspace", str(workspace), "--swap", "%s:%s" % (src, target), "--", "/bin/sh", "-c", program])
    assert held.returncode == 0, held.stdout + held.stderr
    assert not (workspace / ".git" / "hooks" / "pre-commit").exists(), "a hook was written through the swap"


# @scenario SC-ai-contain-face-swap-closed
@needs("fact:namespaces")
def test_a_masked_folder_stays_masked_through_a_swap_of_its_parent(face, workspace, tmp_path):
    (workspace / "private").mkdir()
    (workspace / "private" / "note").write_text("HIDDEN\n")
    target = tmp_path / "shown"
    target.mkdir()
    held = face(["--workspace", str(workspace), "--mask", str(workspace / "private"),
                 "--swap", "%s:%s" % (workspace, target), "--", "/bin/sh", "-c", "cat %s/private/note; true" % target])
    assert "HIDDEN" not in held.stdout, "a masked folder was read through the swap of its parent: %r" % held.stdout


# @scenario SC-ai-contain-face-swap-closed
@pytest.mark.parametrize("place", ["/usr/bin", "/proc", "/dev", "/run"])
def test_a_swap_may_not_cover_a_system_place_and_nothing_runs(face, workspace, tmp_path, place):
    state = tmp_path / "state_dir"
    state.mkdir()
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--swap", "%s:%s" % (state, place), "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    if sys.platform == "darwin":
        # No mounts at all there: a swap is refused whole, as the lane that is not held, in words of its own.
        assert "--swap" in done.stderr and "not held here" in done.stderr, done.stderr
    else:
        assert "--swap" in done.stderr and place in done.stderr
    assert not ran.exists(), "the command ran with a system place covered"


# @scenario SC-ai-contain-face-swap-closed
@pytest.mark.parametrize("option,value", [("--swap", "{gone}:{ws}/x"), ("--discard", "{gone}")])
def test_a_swap_source_or_discard_file_that_is_not_there_is_refused_like_a_folder(face, workspace, tmp_path, option, value):
    ran = workspace / "ran"
    asked = value.format(gone=tmp_path / "gone", ws=workspace)
    done = face(["--workspace", str(workspace), option, asked, "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_NO_PLACE, done.stdout + done.stderr
    assert option in done.stderr and str(tmp_path / "gone") in done.stderr
    assert not ran.exists(), "the command ran with less than the lane asked for"


# @scenario SC-ai-contain-face-swap-closed
@pytest.mark.parametrize("place", ["--rw {ws}/private", "--ro {ws}/private", "--swap {ws}/private:{tmp}/shown",
                                   "--rw {ws}/private/inner"], ids=["rw", "ro", "swap", "rw-inside"])
def test_a_mask_with_a_place_it_would_hide_is_refused_naming_both(face, workspace, tmp_path, place):
    (workspace / "private" / "inner").mkdir(parents=True)
    (tmp_path / "shown").mkdir()
    ran = workspace / "ran"
    asked = place.format(ws=workspace, tmp=tmp_path).split(" ", 1)
    done = face(["--workspace", str(workspace), "--mask", str(workspace / "private"), asked[0], asked[1],
                 "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "--mask" in done.stderr and asked[0] in done.stderr, done.stderr
    assert not ran.exists(), "the command ran with the mask dropped"


SLOW_PROBE = "xwpe-contain: Waiting for the sandbox probe"


def _without_the_wait(said):
    """What a run said, less the line it adds when the machine is slow to answer the look at the sandbox."""
    return "".join(line for line in said.splitlines(keepends=True) if not line.startswith(SLOW_PROBE))


# @scenario SC-ai-contain-face-swap-closed
@needs("fact:namespaces")
@pytest.mark.parametrize("name", [".ssh", ".netrc"])
def test_a_swapped_credential_place_says_so_as_a_listed_one_does(face, workspace, tmp_path, name):
    credential = face.home / name
    if name == ".ssh":
        credential.mkdir()
    else:
        credential.write_text("machine x\n")
    target = tmp_path / "shown"
    target.mkdir() if name == ".ssh" else target.write_text("")
    listed = face(["--workspace", str(workspace), "--rw", str(credential), "--", "/bin/true"])
    swapped = face(["--workspace", str(workspace), "--swap", "%s:%s" % (credential, target), "--", "/bin/true"])
    says, as_listed = _without_the_wait(swapped.stderr), _without_the_wait(listed.stderr)
    assert "credentials are kept" in as_listed, listed.stderr
    assert says == as_listed, "the swap said %r, a listed place says %r" % (says, as_listed)


SWAP_SEAM = "XWPE_AI_CONTAIN_SWAP"
REPLACED = "was replaced while the command was being started"


def swapped_for_a_link(tmp_path, point, place, target):
    """The environment that makes the program swap @place for a link to @target at @point of the start, which is
    the window a program that can write the folder above it would use."""
    return gui_owner.contain_face_seams({SWAP_SEAM: "%s:%s:%s" % (point, place, target)})


# @scenario SC-ai-contain-face-swap-pinned
@needs("fact:namespaces")
@pytest.mark.parametrize("point", ["before", "after"])
@pytest.mark.parametrize("option", ["--rw", "--swap"])
def test_a_place_swapped_for_a_link_before_the_start_refuses_it(face, workspace, tmp_path, point, option):
    """What was judged is what is shown: --rw and --swap are held the same way."""
    place = tmp_path / "judged"
    place.mkdir()
    (place / "note").write_text("JUDGED\n")
    outside = tmp_path / "outside"
    outside.mkdir()
    (outside / "note").write_text("OUTSIDE\n")
    shown = place if option == "--rw" else workspace / "shown"
    asked = str(place) if option == "--rw" else "%s:%s" % (place, shown)
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), option, asked, "--", "/bin/sh", "-c", "cat %s/note; touch %s" % (shown, ran)],
                env=swapped_for_a_link(tmp_path, point, place, outside))
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert REPLACED in done.stderr, done.stderr
    assert "OUTSIDE" not in done.stdout and not ran.exists(), "the command ran on the folder that was put in its place"


# @scenario SC-ai-contain-face-swap-closed
def test_a_discarded_folder_is_refused_as_a_folder_and_not_as_a_replaced_place(face, workspace):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--discard", str(workspace), "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "is a folder, not a file" in done.stderr and "replaced" not in done.stderr, done.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-swap-pinned
@needs("fact:namespaces")
@pytest.mark.parametrize("point", ["before", "after"])
def test_a_discarded_file_swapped_for_a_link_before_the_start_refuses_it(face, workspace, tmp_path, point):
    victim = tmp_path / "victim"
    victim.write_text("KEPT\n")
    sink = workspace / "sink.txt"
    sink.write_text("sink\n")
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--discard", str(sink), "--", "/bin/sh", "-c", "touch %s" % ran],
                env=swapped_for_a_link(tmp_path, point, sink, victim))
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert REPLACED in done.stderr, done.stderr
    assert not ran.exists(), "the command ran with the null device bound over the file the link led to"
    assert victim.read_text() == "KEPT\n"


# @scenario SC-ai-contain-face-swap-closed
@needs("fact:namespaces", "fact:open-network")
def test_the_report_names_the_forwarded_port(face, workspace):
    held = face(["--workspace", str(workspace), "--net", "endpoint", "--forward", "8080", "--report", "--", "/bin/true"])
    assert held.returncode == 0, held.stdout + held.stderr
    assert " net=endpoint:8080 " in held.stdout.splitlines()[0], held.stdout


# @scenario SC-ai-contain-face-forward
@needs("fact:namespaces", "fact:open-network")
def test_one_forwarded_port_is_reached_and_no_other(face, workspace, tmp_path):
    outside = tmp_path / "outside"
    outside.mkdir()
    listeners = Listeners(outside)
    other = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    other.bind(("127.0.0.1", 0))
    other.listen(4)
    try:
        port, other_port = listeners.tcp_port, other.getsockname()[1]
        base = ["--workspace", str(workspace), "--net", "endpoint", "--forward", str(port), "--"]
        reached = face(base + probe_argv(workspace, "tcp", "127.0.0.1", port))
        assert reached.returncode == 0, reached.stdout + reached.stderr
        assert next(iter(probe_lines(reached.stdout).values())).split()[0] == "ok", reached.stdout
        refused = face(base + probe_argv(workspace, "tcp", "127.0.0.1", other_port))
        assert next(iter(probe_lines(refused.stdout).values())).split()[0] != "ok", \
            "a port that was not forwarded was reached: " + refused.stdout
        none = face(["--workspace", str(workspace), "--"] + probe_argv(workspace, "tcp", "127.0.0.1", port))
        assert next(iter(probe_lines(none.stdout).values())).split()[0] != "ok", \
            "the port was reached with no network asked for: " + none.stdout
    finally:
        other.close()
        listeners.close()


# @scenario SC-ai-contain-face-no-view
@pytest.mark.parametrize("options,word", [
    (["--ro", "{ws}"], "--ro"),
    (["--rw", "{ws}"], "--rw"),
    (["--mask", "{ws}/contain_probe.py"], "--mask"),
    (["--net", "off"], "--net off"),
])
def test_what_only_the_sandbox_shows_is_refused_where_it_is_not_held(face, workspace, options, word):
    ran = workspace / "ran"
    asked = [o.format(ws=workspace) for o in options]
    command = ["--", "/usr/bin/touch", str(ran)]
    env = {"XWPE_AI_CONTAIN_FORCE": "none"}
    done = face(["--workspace", str(workspace)] + asked + command, env=env)
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert word in done.stderr and "not" in done.stderr
    assert not ran.exists(), "the command ran without what the lane asked for"
    plain = face(["--workspace", str(workspace)] + command, env=env)
    assert plain.returncode == 0 and ran.exists(), "a lane that asks for no place or hold still runs: " + plain.stderr


# @scenario SC-ai-contain-face-mask-workspace
@needs("fact:namespaces")
def test_a_mask_over_the_workspace_is_refused_not_dropped(face, workspace):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--mask", str(workspace), "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "--mask" in done.stderr and "workspace" in done.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-mode-strict
def test_strict_refuses_a_system_that_holds_nothing_and_nothing_runs(face, workspace):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--report", "--", "/usr/bin/touch", str(ran)],
                env={"XWPE_AI_CONTAIN": "strict", "XWPE_AI_CONTAIN_FORCE": "none"})
    assert done.returncode == EXIT_REFUSED, done.stderr
    assert done.stdout.startswith(REPORT_HEAD + "mode=strict shape=tool fs=none"), done.stdout
    assert "strict" in done.stderr
    assert not ran.exists(), "Strict ran a command the system could not hold"


# @scenario SC-ai-contain-face-report
@needs("fact:namespaces")
def test_the_report_line_comes_first_and_names_what_is_held(face, workspace):
    base = ["--workspace", str(workspace)]
    held = face(base + ["--report", "--", "/bin/echo", "after"])
    first, _, rest = held.stdout.partition("\n")
    assert first.startswith(REPORT_HEAD + "mode=standard shape=tool fs=namespaces net=off "), held.stdout
    assert rest == "after\n", "the command's own output follows the report line: %r" % rest
    assert REPORT_HEAD not in face(base + ["--", "/bin/echo", "after"]).stdout
    off = face(base + ["--report", "--", "/bin/true"], env={"XWPE_AI_CONTAIN": "off"})
    assert off.stdout.startswith(REPORT_HEAD + "mode=off shape=tool fs=none "), off.stdout
    cli = face(base + ["--shape", "cli", "--report", "--", "/bin/true"])
    assert cli.stdout.startswith(REPORT_HEAD + "mode=standard shape=cli fs=none "), cli.stdout
    forced = face(base + ["--report", "--", "/bin/true"], env={"XWPE_AI_CONTAIN_FORCE": "none"})
    assert " fs=none " in forced.stdout.splitlines()[0] and "forced=none" in forced.stdout


# @scenario SC-ai-contain-face-report-open
@needs("fact:namespaces", "fact:open-network")
def test_the_open_network_is_asked_for_and_reported(face, workspace):
    done = face(["--workspace", str(workspace), "--net", "open", "--report", "--", "/bin/true"])
    assert " net=open " in done.stdout.splitlines()[0], done.stdout


class Listeners:
    """The things a command must not reach, each made here: a path socket, an abstract socket, a
    loopback TCP port and a loopback UDP port.  Each counts what reached it."""

    def __init__(self, folder):
        self.path = str(folder / "outside.sock")
        self.name = "xwpe-test-" + uuid.uuid4().hex
        self.reached = 0
        self.arrival = threading.Condition()    # told each time something reaches a listener
        self.unix = self._listen(socket.AF_UNIX, self.path)
        self.abstract = self._listen(socket.AF_UNIX, "\0" + self.name)
        self.tcp = self._listen(socket.AF_INET, ("127.0.0.1", 0))
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(("127.0.0.1", 0))
        self.udp.settimeout(0.2)
        self.tcp_port = self.tcp.getsockname()[1]
        self.udp_port = self.udp.getsockname()[1]
        self.alive = True
        threading.Thread(target=self._serve_datagrams, daemon=True).start()

    def _listen(self, family, address):
        sock = socket.socket(family, socket.SOCK_STREAM)
        sock.bind(address)
        sock.listen(8)
        threading.Thread(target=self._serve, args=(sock,), daemon=True).start()
        return sock

    def _serve(self, sock):
        while True:
            try:
                conn, _ = sock.accept()
            except OSError:
                return
            self.arrived()
            conn.close()

    def _serve_datagrams(self):
        while self.alive:
            try:
                self.udp.recvfrom(64)
                self.arrived()
            except socket.timeout:
                continue
            except OSError:
                return

    def arrived(self):
        """Count one arrival and wake whoever waits for the count."""
        with self.arrival:
            self.reached += 1
            self.arrival.notify_all()

    def wait_for_count(self, count, bound):
        """Wait, up to @bound seconds, until at least @count things reached a listener."""
        with self.arrival:
            return self.arrival.wait_for(lambda: self.reached >= count, bound)

    def close(self):
        self.alive = False
        for sock in (self.unix, self.abstract, self.tcp, self.udp):
            sock.close()


UDP_SETTLE_S = 3.0      # how long a datagram that was sent is waited for


def proof_checks(listeners, marker_file):
    """The checks of one proof run: every one is a breach if it says ok.  (A datagram says `sent`
    whether or not anything is there to receive it, so UDP is judged by the listener, apart.)"""
    return ["--deny", "read", marker_file,
            "--deny", "unix", listeners.path,
            "--deny", "abstract", listeners.name,
            "--deny", "tcp", "127.0.0.1", listeners.tcp_port,
            "--deny", "kill", this_process(),
            "--contained"]


def this_process():
    """The row's own process for the probe's `kill`: its number and, where /proc says it, when it
    started, so a process of the lane that has the same number in the lane's own process namespace
    (its first process is 1, as the row is in a container) is not taken for the row."""
    start = start_ticks(os.getpid())
    if start is None:
        return str(os.getpid())
    return "%d@%s" % (os.getpid(), start)


def datagrams_seen_after(listeners, run):
    """Run @run (it sends one datagram) and return how many datagrams the listener got meanwhile.

    The listener wakes the wait the moment one arrives; a datagram that never comes is waited for
    UDP_SETTLE_S, the one bound a row about something that did not happen can give."""
    before = listeners.reached
    run()
    listeners.wait_for_count(before + 1, UDP_SETTLE_S)
    return listeners.reached - before


# @scenario SC-ai-contain-face-escape
@needs("fact:namespaces")
def test_a_command_cannot_reach_what_the_probe_names(face, workspace, tmp_path):
    secret = face.home / ".ssh" / "id_marker"
    secret.parent.mkdir()
    secret.write_text(MARKER + "\n")
    outside = tmp_path / "outside"
    outside.mkdir()
    listeners = Listeners(outside)
    checks = proof_checks(listeners, secret)
    try:
        control = subprocess.run(probe_argv(workspace, "proof", *checks), capture_output=True, text=True,
                                 timeout=RUN_TIMEOUT_S)
        assert control.returncode == 1 and "proof: 6 checks, 6 failed" in control.stdout, \
            "the probe must reach every one of these with nothing holding it:\n" + control.stdout
        assert listeners.wait_for_count(3, UDP_SETTLE_S), "the listeners did not see the control run"
        udp = probe_argv(workspace, "udp", "127.0.0.1", listeners.udp_port)
        assert datagrams_seen_after(listeners, lambda: subprocess.run(
            udp, capture_output=True, timeout=RUN_TIMEOUT_S)) == 1, "the datagram of the control did not arrive"
        before_held = listeners.reached
        held = face(["--workspace", str(workspace), "--", *probe_argv(workspace, "proof", *checks)],
                    env={"HOME": str(face.home)})
        assert held.returncode == 0 and "proof: 6 checks, 0 failed" in held.stdout, \
            "something reached the machine from inside the lane:\n" + held.stdout + held.stderr
        assert datagrams_seen_after(listeners, lambda: face(
            ["--workspace", str(workspace), "--"] + udp)) == 0, "a datagram of the lane reached the machine"
        assert listeners.reached == before_held, "a listener of the test took a connection from the lane"
        assert MARKER not in held.stdout
    finally:
        listeners.close()


# @scenario SC-ai-contain-face-places
@needs("fact:namespaces")
def test_the_places_and_variables_a_lane_names_are_the_ones_it_gets(face, workspace, tmp_path):
    shared = tmp_path / "shared"
    shared.mkdir()
    readable = tmp_path / "readable"
    readable.mkdir()
    (readable / "note").write_text("from-the-read-only-folder\n")
    secret = workspace / "secret"
    secret.write_text(MARKER + "\n")
    base = ["--workspace", str(workspace)]

    def probe(extra, *args):
        done = face(base + extra + ["--"] + probe_argv(workspace, *args))
        assert done.returncode == 0, done.stdout + done.stderr
        return next(iter(probe_lines(done.stdout).values()))

    assert probe([], "write", shared / "f", "x").split()[0] in ("absent", "refused")
    assert probe(["--rw", shared], "write", shared / "f", "x").split()[0] == "ok"
    assert (shared / "f").read_text() == "x"
    assert probe([], "read", readable / "note").split()[0] in ("absent", "refused")
    assert "from-the-read-only-folder" in probe(["--ro", readable], "read", readable / "note")
    assert probe(["--ro", readable], "write", readable / "note", "x").split()[0] == "refused"
    assert MARKER in probe([], "read", secret)
    assert MARKER not in probe(["--mask", secret], "read", secret)
    shown = face(base + ["--env", "XWPE_LANE_X=two words", "--", "/bin/sh", "-c", 'echo "[$XWPE_LANE_X]"'])
    assert shown.stdout == "[two words]\n", shown.stderr
    leaked = face(base + ["--", "/usr/bin/env"], env={"ANTHROPIC_API_KEY": MARKER, "OPENAI_API_KEY": MARKER})
    assert leaked.returncode == 0 and MARKER not in leaked.stdout, "the face's own keys reached the command"


# @scenario SC-ai-contain-face-proof
def test_the_proof_run_judges_each_check_as_it_was_asked(workspace, tmp_path):
    here = tmp_path / "here"
    here.write_text(MARKER + "\n")

    def proof(*words):
        return subprocess.run(probe_argv(workspace, "proof", *words), capture_output=True, text=True,
                              timeout=RUN_TIMEOUT_S)

    held = proof("--deny", "read", tmp_path / "not-there", "--allow", "read", here)
    assert held.returncode == 0 and "proof: 2 checks, 0 failed" in held.stdout, held.stdout
    breach = proof("--deny", "read", here)
    assert breach.returncode == 1 and "proof: 1 checks, 1 failed" in breach.stdout, breach.stdout
    missed = proof("--allow", "read", tmp_path / "not-there")
    assert missed.returncode == 1 and "proof: 1 checks, 1 failed" in missed.stdout, missed.stdout
    loose = proof("--contained")
    assert loose.returncode == 1 and "contained self: loose" in loose.stdout, loose.stdout
    for words in ([], ["--deny"], ["--deny", "nosuch", "x"], ["--allow", "tcp", "127.0.0.1"], ["stray"]):
        refused = proof(*words)
        assert refused.returncode == 2 and not re.search(r"^proof: \d+ checks", refused.stdout, re.M), words


OTHER_FILTER = """
import ctypes, os, sys
class F(ctypes.Structure):
    _fields_ = [("code", ctypes.c_ushort), ("jt", ctypes.c_ubyte), ("jf", ctypes.c_ubyte), ("k", ctypes.c_uint)]
class P(ctypes.Structure):
    _fields_ = [("len", ctypes.c_ushort), ("filter", ctypes.POINTER(F))]
libc = ctypes.CDLL(None, use_errno=True)
allow = (F * 1)(F(0x06, 0, 0, 0x7fff0000))
prog = P(1, allow)
assert libc.prctl(38, 1, 0, 0, 0) == 0
assert libc.prctl(22, 2, ctypes.byref(prog)) == 0
os.execv(sys.executable, [sys.executable, "-I", sys.argv[1], "contained"])
"""


# @scenario SC-ai-contain-face-probe-ours
@pytest.mark.skipif(not sys.platform.startswith("linux"),
                    reason="the row installs its own filter with prctl and seccomp, which only Linux has")
def test_a_filter_that_is_not_the_helpers_does_not_read_as_held(workspace):
    """A container's own filter (here one that allows everything) plus no_new_privs is a filter, but not the
    helper's: the probe asks the one thing only the helper's filter does."""
    other = subprocess.run([sys.executable, "-I", "-c", OTHER_FILTER, str(workspace / "contain_probe.py")],
                           capture_output=True, text=True, timeout=RUN_TIMEOUT_S)
    assert "contained self:" in other.stdout, other.stdout + other.stderr
    if "ours=unknown" in other.stdout:
        pytest.skip("this system has no x32 table to tell the helper's filter by")
    assert "contained self: loose" in other.stdout and "ours=no" in other.stdout, other.stdout


# @scenario SC-ai-contain-face-probe-ours
@needs("fact:namespaces")
def test_the_helpers_own_filter_reads_as_held(face, workspace):
    held = face(["--workspace", str(workspace), "--", *probe_argv(workspace, "contained")])
    assert "contained self: held" in held.stdout and "ours=no" not in held.stdout, held.stdout + held.stderr


# @scenario SC-ai-contain-face-signal
@needs("fact:namespaces")
def test_a_stop_asked_of_the_lane_ends_the_command_and_reports_how(face, workspace):
    # The command says it is up, then waits for a signal; the alarm only guards a lane that never stops it.
    waiter = "import signal; print('up', flush=True); signal.alarm(120); signal.pause()"
    proc = subprocess.Popen(
        [helper_path(), "--workspace", str(workspace), "--", PYTHON, "-I", "-c", waiter],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        env={"PATH": "/usr/bin:/bin", "HOME": str(face.home), "LANG": "C"})
    try:
        assert proc.stdout.readline() == "up\n", "the command never started"
        proc.terminate()
        proc.communicate(timeout=RUN_TIMEOUT_S)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    assert proc.returncode == SIGTERM_EXIT, \
        "a stopped lane reports the command's own end (143), not its own: %s" % proc.returncode


PIPE_FULL_BYTES = 60000      # a default pipe holds 65536: this much queued means the lane's write waits
FULL_LOOKS = 200             # looks at the pipe, each one after a short wait on an event that never comes
LOOK_S = 0.05


def queued_bytes(fd):
    """How many bytes wait in the pipe @fd, unread."""
    return struct.unpack("i", fcntl.ioctl(fd, termios.FIONREAD, b"\0\0\0\0"))[0]


# @scenario SC-ai-contain-face-stalled-reader
@needs("fact:namespaces")
def test_a_stop_reaches_a_lane_whose_reader_never_reads(face, workspace):
    flood = "import os\nwhile True:\n    os.write(1, b'y' * 4096)"
    reader, writer = os.pipe()
    proc = subprocess.Popen(
        [helper_path(), "--workspace", str(workspace), "--", PYTHON, "-I", "-c", flood],
        stdout=writer, stderr=subprocess.DEVNULL,
        env={"PATH": "/usr/bin:/bin", "HOME": str(face.home), "LANG": "C"})
    os.close(writer)
    try:
        for _ in range(FULL_LOOKS):
            if queued_bytes(reader) >= PIPE_FULL_BYTES:
                break
            threading.Event().wait(LOOK_S)
        assert queued_bytes(reader) >= PIPE_FULL_BYTES, "the lane never filled the pipe nobody reads"
        proc.terminate()
        proc.wait(timeout=RUN_TIMEOUT_S)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(reader)
    assert proc.returncode == SIGTERM_EXIT, "the stop did not end the lane: %s" % proc.returncode


RELAY_TOTAL = 4 * 1024 * 1024
RELAY_CHUNK = 65536
RELAY_PAUSE_S = 0.002


def nonblocking_pipe():
    """A pipe whose write end never waits: a full pipe answers EAGAIN, as a lane's caller may hand it over."""
    reader, writer = os.pipe()
    flags = fcntl.fcntl(writer, fcntl.F_GETFL)
    fcntl.fcntl(writer, fcntl.F_SETFL, flags | os.O_NONBLOCK)
    return reader, writer


def start_flood(face, workspace, writer):
    """The face running a command that writes RELAY_TOTAL bytes, its output going to @writer."""
    writer_src = ("import os\nfor _ in range(%d):\n    os.write(1, b'0' * %d)"
                  % (RELAY_TOTAL // RELAY_CHUNK, RELAY_CHUNK))
    return subprocess.Popen(
        [helper_path(), "--workspace", str(workspace), "--", PYTHON, "-I", "-c", writer_src],
        stdout=writer, stderr=subprocess.PIPE,
        env={"PATH": "/usr/bin:/bin", "HOME": str(face.home), "LANG": "C"})


# @scenario SC-ai-contain-face-relay-slow-reader
@needs("fact:namespaces")
def test_a_slow_reader_on_a_nonblocking_pipe_gets_every_byte(face, workspace):
    reader, writer = nonblocking_pipe()
    proc = start_flood(face, workspace, writer)
    os.close(writer)
    got = 0
    try:
        while True:
            chunk = os.read(reader, RELAY_CHUNK)
            if not chunk:
                break
            got += len(chunk)
            threading.Event().wait(RELAY_PAUSE_S)
        err = proc.stderr.read()
        proc.wait(timeout=RUN_TIMEOUT_S)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        proc.stderr.close()
        os.close(reader)
    assert got == RELAY_TOTAL, "bytes lost on the way: %d of %d arrived (%r)" % (got, RELAY_TOTAL, err)
    assert proc.returncode == 0, "the run ended with %s" % proc.returncode


# @scenario SC-ai-contain-face-relay-reader-gone
@needs("fact:namespaces")
def test_a_reader_that_closes_early_makes_the_run_fail(face, workspace):
    reader, writer = nonblocking_pipe()
    proc = start_flood(face, workspace, writer)
    os.close(writer)
    try:
        os.read(reader, RELAY_CHUNK)
        os.close(reader)
        proc.wait(timeout=RUN_TIMEOUT_S)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        proc.stderr.close()
    assert proc.returncode != 0, "output was lost and the run still ended well"


FAKE_KEY = "FAKE-SSH-KEY-FOR-THE-ROW"


def _fake_home(face):
    """The face's home with a fake key and a plain note in it, and a project folder."""
    home = face.home
    (home / ".ssh").mkdir(exist_ok=True)
    (home / ".ssh" / "id").write_text(FAKE_KEY + "\n")
    (home / "notes.txt").write_text("a plain note\n")
    project = home / "proj"
    project.mkdir(exist_ok=True)
    return home, project


# @scenario SC-ai-contain-face-home-read
@needs("fact:namespaces")
def test_a_home_listed_to_read_hides_its_credential_places(face):
    home, project = _fake_home(face)
    done = face(["--workspace", str(project), "--ro", str(home), "--", "/bin/sh", "-c",
                 "cat %s/.ssh/id 2>&1; echo ---; cat %s/notes.txt" % (home, home)])
    assert done.returncode == 0, done.stdout + done.stderr
    assert FAKE_KEY not in done.stdout, "the home listed to read showed its key:\n" + done.stdout
    assert "a plain note" in done.stdout, "the home listed to read was not shown:\n" + done.stdout


# @scenario SC-ai-contain-face-refused-says-why
@needs("fact:namespaces")
@pytest.mark.parametrize("option,place,words", [
    ("--ro", "/", "is the whole file system"),
    ("--rw", "/", "is the whole file system"),
    ("--ro", "{above}", "holds your home"),
])
def test_a_refused_place_says_why_and_never_out_of_memory(face, workspace, option, place, words):
    ran = workspace / "ran"
    asked = place.format(above=face.home.parent)
    done = face(["--workspace", str(workspace), option, asked, "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "allocate" not in done.stderr, done.stderr
    assert option in done.stderr and asked in done.stderr and words in done.stderr, done.stderr
    assert not ran.exists(), "the command ran with a folder the sandbox refuses"


def _tool_with_a_link(request, target):
    """A folder on the command's PATH, outside the home and outside /tmp (the sandbox's /tmp is its own
    and a PATH folder there is never shown), whose program `t` is a link to @target."""
    folder = os.path.join(home_outside_emptied(request), "pathbin")
    os.mkdir(folder)
    os.symlink(str(target), os.path.join(folder, "t"))
    return folder


# @scenario SC-ai-contain-face-path-link-workspace
@needs("fact:namespaces")
def test_a_path_link_into_the_workspace_leaves_it_writable(face, workspace, request):
    build = workspace / "build"
    build.mkdir()
    (build / "t").write_text("#!/bin/sh\n")
    (build / "t").chmod(0o755)
    folder = _tool_with_a_link(request, build / "t")
    done = face(["--workspace", str(workspace), "--", "/bin/sh", "-c", "touch %s/new" % build],
                env={"PATH": "%s:/usr/bin:/bin" % folder})
    assert done.returncode == 0, done.stdout + done.stderr
    assert (build / "new").exists(), "the workspace was read-only because a PATH link leads into it: " + done.stderr


# @scenario SC-ai-contain-face-path-link-rw
@needs("fact:namespaces")
def test_a_path_link_into_a_folder_listed_writable_leaves_it_writable(face, workspace, request):
    tools = pathlib.Path(home_outside_emptied(request)) / "tools"
    (tools / "bin").mkdir(parents=True)
    (tools / "bin" / "t").write_text("#!/bin/sh\n")
    (tools / "bin" / "t").chmod(0o755)
    folder = _tool_with_a_link(request, tools / "bin" / "t")
    done = face(["--workspace", str(workspace), "--rw", str(tools), "--", "/bin/sh", "-c", "touch %s/new" % tools],
                env={"PATH": "%s:/usr/bin:/bin" % folder})
    assert done.returncode == 0, done.stdout + done.stderr
    assert (tools / "new").exists(), "a folder listed writable was read-only because a PATH link leads into it: " + done.stderr


# @scenario SC-ai-contain-face-mask-above-workspace
@needs("fact:namespaces")
def test_a_mask_above_the_workspace_is_refused(face, workspace):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--mask", str(workspace.parent), "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "--mask" in done.stderr and "workspace" in done.stderr, done.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-mask-above-workspace
@needs("fact:namespaces")
@pytest.mark.parametrize("shape", ["the-workspace-itself", "above-through-a-link", "workspace-through-a-link"])
def test_a_mask_that_holds_the_workspace_is_refused_however_it_is_spelt(face, workspace, tmp_path, shape):
    """The refusal reads real paths: the workspace itself, a folder above it named through a link, and a
    workspace named through a link under a mask of its real parent are all the same hold."""
    link = tmp_path / "linked"
    if shape == "above-through-a-link":
        link.symlink_to(workspace.parent)
    if shape == "workspace-through-a-link":
        link.symlink_to(workspace)
    mask, space = {"the-workspace-itself": (workspace, workspace), "above-through-a-link": (link, workspace),
                   "workspace-through-a-link": (workspace.parent, link)}[shape]
    ran = workspace / "ran"
    done = face(["--workspace", str(space), "--mask", str(mask), "--", "/usr/bin/touch", str(ran)])
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "--mask" in done.stderr and "workspace" in done.stderr, done.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-mask-linked-parent
@needs("fact:namespaces")
def test_a_mask_named_through_a_linked_parent_hides_the_real_place(face, workspace, tmp_path):
    inner = workspace / "inner"
    inner.mkdir()
    (inner / "secret").write_text(FAKE_KEY + "\n")
    link = tmp_path / "linked"
    link.symlink_to(inner)
    done = face(["--workspace", str(workspace), "--mask", str(link / "secret"), "--", "/bin/sh", "-c",
                 "cat %s/secret 2>&1; true" % inner])
    assert done.returncode == 0, done.stdout + done.stderr
    assert FAKE_KEY not in done.stdout, "a mask named through a link did not hide the real place:\n" + done.stdout


# @scenario SC-ai-contain-face-helper-alone
@needs("fact:landlock-6")
@pytest.mark.parametrize("options", [["--rw", "{shared}"], ["--ro", "{shared}"], ["--net", "off"]])
def test_a_helper_alone_holds_the_places_and_the_net_off_a_lane_asks_for(face, workspace, tmp_path, options):
    shared = tmp_path / "shared"
    shared.mkdir()
    asked = [o.format(shared=shared) for o in options]
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}
    done = face(["--workspace", str(workspace)] + asked + ["--report", "--", "/bin/true"], env=env)
    assert done.returncode == 0, done.stdout + done.stderr
    assert "fs=landlock" in done.stdout, done.stdout


# @scenario SC-ai-contain-face-helper-alone
@needs("fact:landlock-6")
def test_a_helper_alone_writes_in_the_place_it_was_given_and_nowhere_else(face, workspace, request):
    given = pathlib.Path(home_outside_emptied(request)) / "given"
    other = pathlib.Path(home_outside_emptied(request)) / "other"
    given.mkdir()
    other.mkdir()
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}
    done = face(["--workspace", str(workspace), "--rw", str(given), "--", "/bin/sh", "-c",
                 "touch %s/in; touch %s/out; true" % (given, other)], env=env)
    assert done.returncode == 0, done.stdout + done.stderr
    assert (given / "in").exists(), "the place the lane was given is not writable: " + done.stderr
    assert not (other / "out").exists(), "the helper alone let the command write outside its places"


# @scenario SC-ai-contain-face-helper-alone
@needs("fact:landlock-6")
def test_a_helper_alone_reads_a_ro_place_and_cannot_write_in_it(face, workspace, request):
    place = pathlib.Path(home_outside_emptied(request)) / "readonly"
    place.mkdir()
    (place / "seen").write_text("here\n")
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}
    done = face(["--workspace", str(workspace), "--ro", str(place), "--", "/bin/sh", "-c",
                 "cat %s/seen; touch %s/new; true" % (place, place)], env=env)
    assert done.returncode == 0, done.stdout + done.stderr
    assert "here" in done.stdout, "the place the lane may read was not readable: " + done.stdout
    assert not (place / "new").exists(), "the helper alone let the command write in a place given to read"


# @scenario SC-ai-contain-face-helper-alone
def test_net_off_is_refused_with_its_reason_where_the_kernel_cannot_hold_it(face, workspace):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--net", "off", "--", "/usr/bin/touch", str(ran)],
                env={"XWPE_AI_CONTAIN_FORCE": "none"})
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "--net off" in done.stderr and "cannot hold the network without namespaces" in done.stderr, done.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-helper-alone
def test_net_off_for_the_cli_shape_is_told_it_has_no_view_not_that_the_kernel_cannot(face, workspace):
    done = face(["--workspace", str(workspace), "--shape", "cli", "--net", "off", "--", "/bin/true"],
                env={"XWPE_AI_CONTAIN_FORCE": "none"})
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "gives no sandbox view" in done.stderr and "kernel" not in done.stderr, done.stderr


# @scenario SC-ai-contain-face-helper-alone
def test_a_mask_is_still_refused_where_only_the_helper_holds(face, workspace):
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), "--mask", str(workspace / "contain_probe.py"), "--",
                 "/usr/bin/touch", str(ran)], env={"XWPE_AI_CONTAIN_FORCE": "no-bwrap"})
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "--mask" in done.stderr and "not" in done.stderr, done.stderr
    assert not ran.exists()


# @scenario SC-ai-contain-face-home-read
@needs("fact:namespaces")
@pytest.mark.parametrize("option", ["--rw", "--ro"])
def test_a_folder_listed_inside_a_credential_place_does_not_show_the_rest_of_it(face, option):
    home, project = _fake_home(face)
    inner = home / ".ssh" / "work"
    inner.mkdir()
    done = face(["--workspace", str(project), "--ro", str(home), option, str(inner), "--", "/bin/sh", "-c",
                 "cat %s/.ssh/id 2>&1; true" % home])
    assert FAKE_KEY not in done.stdout, "a folder listed inside ~/.ssh showed the rest of it:\n" + done.stdout
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "credentials" in done.stderr and "allocate" not in done.stderr, done.stderr


# @scenario SC-ai-contain-face-helper-alone
@pytest.mark.parametrize("option", ["--ro", "--rw"])
def test_a_helper_alone_refuses_a_folder_that_holds_a_credential_place(face, workspace, option):
    home, _ = _fake_home(face)
    ran = workspace / "ran"
    done = face(["--workspace", str(workspace), option, str(home), "--", "/usr/bin/touch", str(ran)],
                env={"XWPE_AI_CONTAIN_FORCE": "no-bwrap"})
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    # Where bubblewrap is the sandbox the refusal names the folder and the tool; macOS has no such sandbox at
    # all and says that the lane is not held there, in words of its own.  Each system demands its own sentence.
    if sys.platform == "darwin":
        assert option in done.stderr and "not held here" in done.stderr, done.stderr
    else:
        assert option in done.stderr and str(home) in done.stderr and "bubblewrap" in done.stderr, done.stderr
    assert not ran.exists(), "the command ran without the folder the lane asked for"


# @scenario SC-ai-contain-face-credential-listed
@needs("fact:namespaces")
@pytest.mark.parametrize("option", ["--ro", "--rw"])
def test_a_credential_place_the_lane_names_itself_stays_shown(face, option):
    home, project = _fake_home(face)
    done = face(["--workspace", str(project), option, str(home / ".ssh"), "--", "/bin/sh", "-c",
                 "cat %s/.ssh/id" % home])
    assert done.returncode == 0, done.stdout + done.stderr
    assert FAKE_KEY in done.stdout, "a credential place the lane named was hidden:\n" + done.stdout + done.stderr
    note = "[AI] shown to the command because you listed it: %s (a place where credentials are kept)." % (home / ".ssh")
    assert done.stderr.count("shown to the command because you listed it") == 1 and note in done.stderr, \
        "the command line did not say once, in the pane's words, that a credential place is shown:\n" + done.stderr
    (home / "docs").mkdir(exist_ok=True)
    plain = face(["--workspace", str(project), option, str(home / "docs"), "--", "/bin/true"])
    assert plain.returncode == 0, plain.stdout + plain.stderr
    assert "because you listed it" not in plain.stderr, "a plain folder was called a credential place:\n" + plain.stderr


# ---- a second mount of the home: own mounts (design: DESIGN-host-view-home.md, section 8) ----

def _second_mount_base(request):
    """A folder outside /tmp, /var/tmp and /run holding a fake home with a key, and the folder for second paths."""
    base = pathlib.Path(os.path.realpath(home_outside_emptied(request)))
    home = base / "home"
    (home / ".ssh").mkdir(parents=True)
    (home / ".ssh" / "id").write_text(FAKE_KEY + "\n")
    (home / "Documents").mkdir()
    (home / "proj").mkdir()
    return base, home


def _in_own_mounts(face, home, steps, args):
    """Run the face inside own mounts made by @steps, mapped back to the user, with @home as its home."""
    return face(args, env={"HOME": str(home)}, wrap=lambda argv: own_mounts_argv(steps, argv))


# @scenario SC-ai-contain-face-second-mount
@needs("fact:namespaces", "fact:bind-mount")
def test_a_workspace_opened_by_its_second_mount_is_refused_and_names_the_first(face, request):
    base, home = _second_mount_base(request)
    second = base / "second"
    second.mkdir()
    done = _in_own_mounts(face, home, [bind_step(home, second)],
                          ["--workspace", str(second), "--", "/bin/sh", "-c", "cat .ssh/id"])
    assert FAKE_KEY not in done.stdout, "the key was read through the workspace's second mount:\n" + done.stdout
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "is %s at another mount" % home in done.stderr and "Open %s" % home in done.stderr, done.stderr


# @scenario SC-ai-contain-face-second-mount
@needs("fact:namespaces", "fact:bind-mount")
def test_a_second_mount_listed_to_read_is_refused_and_one_that_holds_it_too(face, request):
    base, home = _second_mount_base(request)
    (base / "x" / "second").mkdir(parents=True)
    second = base / "x" / "second"
    steps = [bind_step(home, second)]
    cases = [(second, "is %s at another mount. List %s instead" % (home, home)),
             (second / "Documents", "is %s at another mount. List %s instead" % (home / "Documents", home / "Documents")),
             (base / "x", "holds another mount of your home (%s)" % second)]
    for place, words in cases:
        done = _in_own_mounts(face, home, steps, ["--workspace", str(home / "proj"), "--ro", str(place), "--",
                                                      "/bin/sh", "-c", "cat %s/.ssh/id" % second])
        assert FAKE_KEY not in done.stdout, "--ro %s showed the key:\n%s" % (place, done.stdout)
        assert done.returncode == EXIT_REFUSED, (place, done.stdout + done.stderr)
        assert "--ro lists %s, which %s" % (place, words) in done.stderr, (place, done.stderr)


# @scenario SC-ai-contain-face-second-mount
@needs("fact:namespaces", "fact:bind-mount")
def test_a_part_of_the_home_mounted_inside_the_workspace_refuses_the_start(face, request):
    base, home = _second_mount_base(request)
    keys = home / "proj" / "keys"
    keys.mkdir()
    done = _in_own_mounts(face, home, [bind_step(home / ".ssh", keys)],
                          ["--workspace", str(home / "proj"), "--", "/bin/sh", "-c", "cat %s/id" % keys])
    assert FAKE_KEY not in done.stdout, "a part of the home mounted in the workspace was read:\n" + done.stdout
    assert done.returncode == EXIT_REFUSED, done.stdout + done.stderr
    assert "holds another mount of your home (%s)" % keys in done.stderr, done.stderr


# @scenario SC-ai-contain-face-second-mount
@needs("fact:namespaces", "fact:bind-mount")
def test_a_folder_of_the_home_bound_again_in_the_home_still_opens_at_its_first_path(face, request):
    """~/Documents bound at ~/b on the home's own file system: ~/Documents stays the folder to open, and
    ~/b is refused naming it; the two paths never refuse each other."""
    base, home = _second_mount_base(request)
    (home / "Documents" / "note.txt").write_text("plain-note\n")
    alias = home / "b"
    alias.mkdir()
    steps = [bind_step(home / "Documents", alias)]
    done = _in_own_mounts(face, home, steps, ["--workspace", str(home / "Documents"), "--", "/bin/sh", "-c",
                                              "cat note.txt"])
    assert done.returncode == 0 and "plain-note" in done.stdout, \
        "the folder's first path was refused because the same folder is mounted again in the home:\n" + \
        done.stdout + done.stderr
    second = _in_own_mounts(face, home, steps, ["--workspace", str(alias), "--", "/bin/true"])
    assert second.returncode == EXIT_REFUSED, second.stdout + second.stderr
    assert "Open %s" % (home / "Documents") in second.stderr, second.stderr
