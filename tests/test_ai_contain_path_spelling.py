"""A PATH folder reached through a link finds its programs inside the sandbox.

A user whose PATH names a folder through a link (~/bin that is a link to the dotfiles, a home that is itself
a link, /tmp or /var on a Mac) runs the same programs in the editor's commands as outside them.  The sandbox
shows the folder by its real name, so the name the user wrote has to reach it there too; the PATH entry stays
as written (a program looks at its own path), and a link never shows a folder that its real name would not.

The program is a script in a folder beside the workspace; the commands are the assistant's run_command, the
review's commit with the user's pre-commit hook, and the edit hook.  The first row is the control: the same
program reached by its real name.
"""
import os
import shutil
import tempfile

import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession
from test_ai_contain_credentials import _agent_env, _read, _run_agent, _wait_text

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces"),
]

TOOL = "xwpe-linktool"
ANSWER = "xwpe-linktool-said-ok"
SEED = "int main(void){return 0;}\n"


def _real_folder(tmp_path):
    """The real folder that holds the program, beside the workspace."""
    real = tmp_path.parent / (tmp_path.name + ".tools") / "real" / "bin"
    real.mkdir(parents=True)
    prog = real / TOOL
    prog.write_text("#!/bin/sh\necho %s\n" % ANSWER)
    prog.chmod(0o755)
    return real


def _entry_last(tmp_path, real):
    """The entry is a link to the real folder (~/bin to the dotfiles)."""
    link = tmp_path.parent / (tmp_path.name + ".tools") / "last"
    os.symlink(str(real), str(link))
    return str(link)


def _entry_middle(tmp_path, real):
    """A folder above the entry is a link (a home that is itself a link)."""
    link = tmp_path.parent / (tmp_path.name + ".tools") / "middle"
    os.symlink(str(real.parent), str(link))
    return str(link / "bin")


def _entry_chain(tmp_path, real):
    """A link to a link to the real folder."""
    first = tmp_path.parent / (tmp_path.name + ".tools") / "first"
    second = tmp_path.parent / (tmp_path.name + ".tools") / "second"
    os.symlink(str(real), str(first))
    os.symlink(str(first), str(second))
    return str(second)


def _entry_relative(tmp_path, real):
    """A link whose target is written relative to the link's own folder."""
    base = tmp_path.parent / (tmp_path.name + ".tools")
    link = base / "relative"
    os.symlink(os.path.relpath(str(real), str(base)), str(link))
    return str(link)


def _entry_real(tmp_path, real):
    return str(real)


SHAPES = [
    pytest.param(_entry_real, id="control-the-real-name"),
    pytest.param(_entry_last, id="last-part-a-link"),
    pytest.param(_entry_middle, id="a-part-in-the-middle"),
    pytest.param(_entry_chain, id="link-to-a-link"),
    pytest.param(_entry_relative, id="relative-link"),
]


def _path_with(entry):
    return entry + ":" + os.environ.get("PATH", "")


# @scenario SC-ai-contain-path-spelling
@pytest.mark.parametrize("shape", SHAPES)
def test_run_command_finds_a_program_on_a_path_folder_reached_through_a_link(tmp_path, shape):
    out = tmp_path / "found.txt"
    entry = shape(tmp_path, _real_folder(tmp_path))
    reply = "TOOL run_command (%s; echo rc=$?) > %s@@TURN@@DONE ran" % (TOOL, out)
    env = _agent_env(tmp_path, reply, PATH=_path_with(entry))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run the tool")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    text = _read(out)
    assert ANSWER in text and "rc=0" in text, "the program on the PATH folder was not found:\n" + text


# @scenario SC-ai-contain-path-spelling-kernel
@pytest.mark.parametrize("proc", ["/proc", "//proc", "/./proc", "/tmp/../proc", "/proc/./self/../self"],
                         ids=["plain", "double-slash", "dot", "dotdot", "inner-dots"])
def test_a_path_entry_below_proc_does_not_stop_every_command(tmp_path, proc):
    """/proc/self/root/... names a folder through the kernel's own link, spelt however the user spelt /proc: no
    link is laid below /proc, and the commands still run (the sandbox used to refuse to start for the name)."""
    out = tmp_path / "ran.txt"
    real = _real_folder(tmp_path)
    env = _agent_env(tmp_path, "TOOL run_command (echo ran; echo rc=$?) > %s@@TURN@@DONE ran" % out,
                     PATH=_path_with(proc + ("/self/root" if proc != "/proc/./self/../self" else "/root") + str(real)))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run it")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    assert "ran" in _read(out), _read(out)


# @scenario SC-ai-contain-path-spelling-kernel
@pytest.mark.parametrize("spelling", ["double-slash", "dot", "dotdot", "double-slash-link", "dot-link"])
def test_a_path_entry_spelt_with_slashes_dots_or_dotdots_is_the_folder_it_names(tmp_path, spelling):
    """//bin, /./bin and x/../bin name the folder as much as its plain name does: no link is laid for the spelling,
    and the commands still run."""
    real = _real_folder(tmp_path)
    link = _entry_last(tmp_path, real)
    entry = {"double-slash": "/" + str(real), "dot": str(real.parent) + "/./bin",
             "dotdot": str(real.parent) + "/bin/../bin", "double-slash-link": "/" + link,
             "dot-link": os.path.dirname(link) + "/./last"}[spelling]
    out = tmp_path / "ran.txt"
    env = _agent_env(tmp_path, "TOOL run_command (%s; echo rc=$?) > %s@@TURN@@DONE ran" % (TOOL, out),
                     PATH=_path_with(entry))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run it")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    assert ANSWER in _read(out) and "rc=0" in _read(out), _read(out)


# @scenario SC-ai-contain-path-spelling-kernel
@pytest.mark.parametrize("shape", ["pair", "pair-reversed", "same-twice", "link-inside-linked",
                                   "pair-then-other", "other-then-pair", "dotdot-and-link"])
def test_path_entries_that_lead_to_one_folder_run_what_the_shell_finds(tmp_path, shape):
    """A link to a folder and a folder in it, the same entry twice, a link inside a linked folder: the names
    lead to places the sandbox lays once, nothing is refused, and the program that runs is the one the user's
    own shell finds on the same PATH."""
    base = tmp_path.parent / (tmp_path.name + ".tools")
    for name in ("real", "other"):
        folder = base / name
        folder.mkdir(parents=True)
        prog = folder / TOOL
        prog.write_text("#!/bin/sh\necho %s-answer\n" % name)
        prog.chmod(0o755)
    lk = base / "lk"
    lk.mkdir()
    os.symlink(str(base / "real"), str(lk / "bin"))
    os.symlink(str(lk), str(base / "lk2"))
    one, two, other = str(base / "lk2"), str(base / "lk2" / "bin"), str(base / "other")
    entries = {"pair": [one, two], "pair-reversed": [two, one], "same-twice": [two, two],
               "link-inside-linked": [two], "pair-then-other": [two, one, other],
               "other-then-pair": [other, one, two],
               "dotdot-and-link": [str(lk / "bin" / ".." / "real"), str(lk / "bin")]}[shape]
    path = ":".join(entries)
    shell = gui_owner.run_tool(["sh", "-c", TOOL], 30, extra_env={"PATH": path + ":/usr/bin:/bin"})
    found = shell.stdout.decode() if isinstance(shell.stdout, bytes) else shell.stdout
    out = tmp_path / "ran.txt"
    env = _agent_env(tmp_path, "TOOL run_command (%s; echo rc=$?) > %s@@TURN@@DONE ran" % (TOOL, out),
                     PATH=_path_with(path))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run it")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    assert found.strip() and found.strip() in _read(out) and "rc=0" in _read(out), \
        "the shell finds %r, the sandbox ran: %r" % (found, _read(out))


# @scenario SC-ai-contain-path-spelling-kernel
@pytest.mark.parametrize("shape", ["climb-then-other", "other-then-climb", "climb-alone", "climb-twice-then-other"])
def test_a_dotdot_that_climbs_out_of_a_link_runs_what_the_shell_finds(tmp_path, shape):
    """lk/into is a link to deep/in: lk/into/.. is deep, and lk/into/../../real is the folder `real` beside deep's
    parent.  The entry is decided by opening it, as the kernel does, never by folding its text: the program that
    runs is the user's shell's, and an entry that leads nowhere new stops nothing."""
    base = tmp_path.parent / (tmp_path.name + ".tools")
    for name in ("real", "other", "deep/in"):
        folder = base / name
        folder.mkdir(parents=True)
    for name in ("real", "other", "deep"):
        prog = base / name / TOOL
        prog.write_text("#!/bin/sh\necho %s-answer\n" % name)
        prog.chmod(0o755)
    (base / "lk").mkdir()
    os.symlink(str(base / "deep" / "in"), str(base / "lk" / "into"))
    into = base / "lk" / "into"
    climb, up_twice = "%s/.." % into, "%s/../../real" % into
    entries = {"climb-then-other": [up_twice, str(base / "other")],
               "other-then-climb": [str(base / "other"), up_twice],
               "climb-alone": [climb],
               "climb-twice-then-other": [climb, up_twice, str(base / "other")]}[shape]
    path = ":".join(entries)
    shell = gui_owner.run_tool(["sh", "-c", TOOL], 30, extra_env={"PATH": path + ":/usr/bin:/bin"})
    found = shell.stdout.decode() if isinstance(shell.stdout, bytes) else shell.stdout
    out = tmp_path / "ran.txt"
    env = _agent_env(tmp_path, "TOOL run_command (%s; echo rc=$?) > %s@@TURN@@DONE ran" % (TOOL, out),
                     PATH=_path_with(path))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run it")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    assert found.strip() and found.strip() in _read(out) and "rc=0" in _read(out), \
        "the shell finds %r, the sandbox ran: %r" % (found, _read(out))


# @scenario SC-ai-contain-path-spelling-kernel
def test_a_dotdot_after_a_link_in_a_path_entry_is_the_kernels_answer_not_the_text(tmp_path):
    """link/../bin leads where the link's target's parent leads: the program found is that one's, and the folder
    that the text alone would name is never taken for it."""
    base = tmp_path.parent / (tmp_path.name + ".tools")
    kernel_bin = base / "elsewhere" / "bin"
    text_bin = base / "bin"
    deep = base / "elsewhere" / "deep"
    for folder, said in ((kernel_bin, ANSWER), (text_bin, "the-text-answer")):
        folder.mkdir(parents=True)
        prog = folder / TOOL
        prog.write_text("#!/bin/sh\necho %s\n" % said)
        prog.chmod(0o755)
    deep.mkdir()
    os.symlink(str(deep), str(base / "mid"))
    out = tmp_path / "ran.txt"
    env = _agent_env(tmp_path, "TOOL run_command (%s; echo rc=$?) > %s@@TURN@@DONE ran" % (TOOL, out),
                     PATH=_path_with(str(base / "mid" / ".." / "bin")))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run it")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    assert ANSWER in _read(out) and "the-text-answer" not in _read(out), _read(out)


# @scenario SC-ai-contain-path-spelling-kernel
@pytest.mark.parametrize("through", ["direct", "link"])
def test_a_program_in_dev_shm_is_found_on_the_path_as_in_any_other_folder(tmp_path, through):
    """/dev/shm holds real folders of the user's own (shared memory as files): a PATH entry there, or a link to
    one, is shown, unlike /dev/fd and the device nodes."""
    folder = tempfile.mkdtemp(prefix="xwpe-path-row-", dir="/dev/shm")
    try:
        prog = os.path.join(folder, TOOL)
        with open(prog, "w") as f:
            f.write("#!/bin/sh\necho %s\n" % ANSWER)
        os.chmod(prog, 0o755)
        entry = folder
        if through == "link":
            beside = tmp_path.parent / (tmp_path.name + ".tools")
            beside.mkdir()
            entry = str(beside / "shm-link")
            os.symlink(folder, entry)
        out = tmp_path / "ran.txt"
        env = _agent_env(tmp_path, "TOOL run_command (%s; echo rc=$?) > %s@@TURN@@DONE ran" % (TOOL, out),
                         PATH=_path_with(entry))
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            _run_agent(s, "run it")
            assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
        assert ANSWER in _read(out) and "rc=0" in _read(out), _read(out)
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# @scenario SC-ai-contain-path-spelling-kernel
@pytest.mark.parametrize("entry", ["/dev/fd", "/proc/self", "/proc/self/fd"])
def test_a_path_entry_that_is_a_kernel_link_itself_does_not_stop_every_command(tmp_path, entry):
    """/dev/fd and /proc/self are links into the folders the sandbox mounts by itself: they are no folder to show,
    and the commands still run."""
    out = tmp_path / "ran.txt"
    env = _agent_env(tmp_path, "TOOL run_command (echo ran; echo rc=$?) > %s@@TURN@@DONE ran" % out,
                     PATH=_path_with(entry))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _run_agent(s, "run it")
        assert _wait_text(s, out, "rc="), _read(tmp_path / "ai.trace")[-600:]
    assert "ran" in _read(out), _read(out)
