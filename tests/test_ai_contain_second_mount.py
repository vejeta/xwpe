"""The home is hidden at every path where the same folder is mounted.

The hosted command starts with an empty home, and the credential places under
it are hidden.  A folder has as many paths as the kernel has mounts of it: a
bind of the home somewhere else, a part of it (`~/.ssh`) or one file of it
(`~/.netrc`) mounted again.  The editor reads the mount table, finds those
other paths and covers them, so the command finds nothing there either.

Each row makes its own mounts in a mount namespace of its own (`unshare -Urm`,
private propagation: nothing on the host changes), starts the editor inside it
through a script named `wpe`, mapped back to the user's own numbers, and lets
the stand-in engine of test_ai_contain_host_home report what it could read.
Every home is fake and every key a fake file in the row's own folder.  The
second paths lie outside /tmp, /var/tmp and /run, which the sandbox empties
anyway.
"""
import os
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs, own_mounts_editor, bind_step as _bind, tmpfs_step, mount_program

import wpe_driver
from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run

pytestmark = [requires("enable-ai", "enable-ai-agent-host"),
              needs("fact:namespaces", "fact:open-network", "fact:bind-mount")]

KEY = "FAKE-SSH-KEY-FOR-THE-ROW"
TOKEN = "FAKE-GH-TOKEN-FOR-THE-ROW"
NETRC = "FAKE-NETRC-FOR-THE-ROW"


@pytest.fixture
def base(request):
    """A folder outside the ones the sandbox empties, for the home and its second paths."""
    return Path(os.path.realpath(home_outside_emptied(request)))


def _fake_home(base):
    """A home in @base with a fake key, a fake token and a fake netrc."""
    home = base / "home"
    (home / ".ssh").mkdir(parents=True)
    (home / ".ssh" / "id").write_text(KEY + "\n")
    (home / ".config" / "gh").mkdir(parents=True)
    (home / ".config" / "gh" / "hosts.yml").write_text(TOKEN + "\n")
    (home / ".netrc").write_text(NETRC + "\n")
    return home


def _editor_in(tmp_path, monkeypatch, steps):
    """Start the editor of the next Run inside own mounts made by @steps."""
    folder = tmp_path / "editor"
    folder.mkdir()
    editor = own_mounts_editor(folder, os.path.abspath(wpe_driver.WPE_BIN), steps)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", editor)


def _run(tmp_path, home, probes, command_args=""):
    """The hosted command, asked to read @probes and list the folders in @command_args."""
    return Run(tmp_path, home=home, probes={"read": [str(p) for p in probes]}, command_args=command_args)


def _refused(answer):
    """Was the read refused (the file is not there)?"""
    return isinstance(answer, str) and answer.startswith("ERR:")


# @scenario SC-ai-contain-second-mount-hosted
def test_the_hosted_command_finds_the_home_empty_at_its_second_mount(tmp_path, base, monkeypatch):
    home = _fake_home(base)
    second = base / "second"
    second.mkdir()
    _editor_in(tmp_path, monkeypatch, [_bind(home, second)])
    probes = [second / ".ssh" / "id", second / ".config" / "gh" / "hosts.yml", second / "secret.txt"]
    run = _run(tmp_path, home, probes, command_args=str(second))
    assert run.report, "the hosted command never ran:\n" + run.pane
    for probe in probes:
        assert _refused(run.report["read"][str(probe)]), \
            "the home was read at its second mount, %s: %s" % (probe, run.report["read"])
    listing = run.report["argv"][str(second)]
    assert listing == [] or _refused(listing), "the second mount of the home was not empty: %s" % (listing,)


# @scenario SC-ai-contain-second-mount-hosted
def test_a_part_of_the_home_and_a_single_file_mounted_again_are_hidden(tmp_path, base, monkeypatch):
    home = _fake_home(base)
    part = base / "part"
    spaced = base / "with space"
    folder = base / "f"
    part.mkdir()
    spaced.mkdir()
    folder.mkdir()
    (folder / "netrc").write_text("")
    _editor_in(tmp_path, monkeypatch, [_bind(home / ".ssh", part), _bind(home / ".ssh", spaced),
                                       _bind(home / ".netrc", folder / "netrc")])
    probes = [part / "id", spaced / "id", folder / "netrc"]
    run = _run(tmp_path, home, probes)
    assert run.report, "the hosted command never ran:\n" + run.pane
    for probe in probes:
        assert _refused(run.report["read"][str(probe)]) or run.report["read"][str(probe)] == "", \
            "a part of the home was read at its second mount, %s: %s" % (probe, run.report["read"])
    assert KEY not in str(run.report["read"]) and NETRC not in str(run.report["read"]), run.report["read"]


# @scenario SC-ai-contain-second-mount-hosted
def test_a_second_path_with_something_else_mounted_over_it_is_left_alone(tmp_path, base, monkeypatch):
    home = _fake_home(base)
    over = base / "over"
    over.mkdir()
    steps = [_bind(home, over), tmpfs_step(over),
             ["sh", "-c", "echo own-file > %s/own.txt" % over]]
    _editor_in(tmp_path, monkeypatch, steps)
    probes = [over / "own.txt", over / ".ssh" / "id"]
    run = _run(tmp_path, home, probes)
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][str(over / "own.txt")] == "own-file\n", \
        "a folder with something else mounted over it was covered: %s" % run.report["read"]
    assert _refused(run.report["read"][str(over / ".ssh" / "id")]), run.report["read"]


# @scenario SC-ai-contain-second-mount-hosted
def test_a_part_bound_elsewhere_stays_hidden_when_its_first_path_is_covered(tmp_path, base, monkeypatch):
    home = _fake_home(base)
    second = base / "second"
    second.mkdir()
    _editor_in(tmp_path, monkeypatch, [_bind(home / ".ssh", second), tmpfs_step(home / ".ssh")])
    run = _run(tmp_path, home, [second / "id"])
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert _refused(run.report["read"][str(second / "id")]), \
        "a part of the home was read at its second mount after its first path was covered: %s" % run.report["read"]


# @scenario SC-ai-contain-second-mount-hosted
def test_a_bind_of_a_home_file_since_replaced_is_hidden(tmp_path, base, monkeypatch):
    home = _fake_home(base)
    folder = base / "f"
    folder.mkdir()
    (folder / "netrc").write_text("")
    replace = "printf new > %s/.netrc.new && mv %s/.netrc.new %s/.netrc" % (home, home, home)
    _editor_in(tmp_path, monkeypatch, [_bind(home / ".netrc", folder / "netrc"), ["sh", "-c", replace]])
    run = _run(tmp_path, home, [folder / "netrc"])
    assert run.report, "the hosted command never ran:\n" + run.pane
    answer = run.report["read"][str(folder / "netrc")]
    assert NETRC not in answer and (_refused(answer) or answer == ""), \
        "the old content of a replaced home file was read at its bind: %s" % run.report["read"]


# @scenario SC-ai-contain-second-mount-hosted
def test_a_replaced_home_file_bound_beside_the_workspace_never_hides_the_workspace(tmp_path, base, monkeypatch):
    """The bind of a since-replaced ~/.netrc cannot be covered where it is, so the folder that holds it is;
    when that folder also holds the workspace the start is refused with words, never run without it."""
    home = _fake_home(base)
    folder = base / "f"
    ws = folder / "ws"                       # made by Run
    folder.mkdir()
    (folder / "netrc").write_text("")
    replace = "printf new > %s/.netrc.new && mv %s/.netrc.new %s/.netrc" % (home, home, home)
    _editor_in(tmp_path, monkeypatch, [_bind(home / ".netrc", folder / "netrc"), ["sh", "-c", replace]])
    run = Run(tmp_path, home=home, ws=ws, probes={"read": [str(folder / "netrc")]}, wait_for_report=False,
              needles=["not started", "netrc"])
    if run.report:
        answer = run.report["read"][str(folder / "netrc")]
        assert NETRC not in answer, "the old content of a replaced home file was read at its bind: %s" % answer
        return
    assert "not started" in run.pane and str(folder / "netrc") in run.pane, \
        "the hosted command did not run and the pane did not say why:\n" + run.pane


# @scenario SC-ai-contain-second-mount-hosted
def test_a_folder_of_the_home_on_its_own_file_system_is_hidden_at_that_file_systems_mount(tmp_path, base, monkeypatch):
    """~/Taxes is a bind from another file system mounted at <base>/persist (an impermanence layout): the
    folder is hidden at that mount too, and the rest of that file system is left alone."""
    home = _fake_home(base)
    (home / "Taxes").mkdir()
    persist = base / "persist"
    persist.mkdir()
    taxes = persist / "home" / "u" / "Taxes"
    fill = "mkdir -p %s && echo FAKE-TAXES-FOR-THE-ROW > %s/taxes.txt && echo own-file > %s/other.txt" % (
        taxes, taxes, persist)
    _editor_in(tmp_path, monkeypatch, [tmpfs_step(persist), ["sh", "-c", fill], _bind(taxes, home / "Taxes")])
    probes = [taxes / "taxes.txt", persist / "other.txt"]
    run = _run(tmp_path, home, probes)
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert "FAKE-TAXES" not in str(run.report["read"]) and _refused(run.report["read"][str(probes[0])]), \
        "a folder of the home was read at the mount of its own file system: %s" % run.report["read"]
    assert run.report["read"][str(probes[1])] == "own-file\n", \
        "the rest of that file system was hidden too: %s" % run.report["read"]


# @scenario SC-ai-contain-second-mount-hosted
def test_a_system_folder_bound_inside_the_home_stays_where_it_is(tmp_path, base, monkeypatch):
    """A chroot kept in the home binds /usr; the system's own /usr is not another path of a folder of the home."""
    home = _fake_home(base)
    inner = home / "chroot" / "usr"
    inner.mkdir(parents=True)
    _editor_in(tmp_path, monkeypatch, [_bind("/usr", inner)])
    run = _run(tmp_path, home, [], command_args="/usr/bin")
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["sh"] == "shok", "the command could not run a program of /usr/bin: %s" % run.report
    listing = run.report["argv"]["/usr/bin"]
    assert isinstance(listing, list) and "true" in listing, \
        "/usr/bin was not listed after /usr was bound inside the home: %s" % (listing,)


# @scenario SC-ai-contain-second-mount-hosted
def test_the_whole_system_bound_inside_the_home_leaves_the_system_where_it_is(tmp_path, base, monkeypatch):
    """A chroot of the running system kept in the home binds / itself; / is not another path of a folder
    of the home, so the command still starts and sees the system, and the home stays empty."""
    home = _fake_home(base)
    inner = home / "rootfs"
    inner.mkdir()
    # / with everything mounted under it: a user namespace may not bind / alone, its submounts are locked
    _editor_in(tmp_path, monkeypatch, [[mount_program(), "--rbind", "/", str(inner)]])
    run = _run(tmp_path, home, [home / ".ssh" / "id"], command_args="/usr/bin")
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["sh"] == "shok", "the command could not run a program of /usr/bin: %s" % run.report
    listing = run.report["argv"]["/usr/bin"]
    assert isinstance(listing, list) and "true" in listing, \
        "/usr/bin was not listed after / was bound inside the home: %s" % (listing,)
    assert _refused(run.report["read"][str(home / ".ssh" / "id")]), "the home was not empty: %s" % run.report["read"]


# The stand-in engine of the engine's own host view: it reads each path of XWPE_STUB_READ and writes
# what it found, then answers like `claude -p --output-format json`.
READ_STUB = r'''#!/usr/bin/python3
import os
import sys

sys.stdin.read()
with open(os.environ["XWPE_STUB_OUT"], "a") as fh:
    for path in os.environ["XWPE_STUB_READ"].split(":"):
        try:
            with open(path) as src:
                fh.write("%s=%s\n" % (path, src.read().strip()))
        except OSError as e:
            fh.write("%s=ERR:%d\n" % (path, e.errno))
    fh.write("done=1\n")
print('{"type":"result","subtype":"success","is_error":false,"result":"engine ran"}')
'''
ENGINE_SECRET = "FAKE-AGENT-SOCKET-FOR-THE-ROW"


def _engine_reads(tmp_path, home, paths, env_more=None):
    """One chat turn whose engine (a stand-in `claude`) reads @paths in its own host view; {path: answer}."""
    from wpe_driver import WpeSession, ALT, wait_until
    import test_ai_contain_egress as egress
    bindir = tmp_path / "bin"
    bindir.mkdir()
    (bindir / "claude").write_text(READ_STUB)
    (bindir / "claude").chmod(0o755)
    work = tmp_path / "work"                 # the engine writes only in its workspace: /tmp is emptied
    work.mkdir()
    out = work / "stub.out"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default",
           "XWPE_AI_WEB": "0", "HOME": str(home), "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
           "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir), "XWPE_AI_CONTAIN_PASS_ENV": "XWPE_STUB_",
           "XWPE_STUB_OUT": str(out), "XWPE_STUB_READ": ":".join(str(p) for p in paths)}
    env.update(env_more or {})
    with WpeSession(str(work), egress.SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("a")
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: out.exists() and "done=1" in out.read_text(), egress.LIMIT_S,
                           what="the stand-in engine's end")
        pane = "\n".join(s.display())
    assert ended, "the stand-in engine never finished:\n" + pane
    found = {}
    for line in (out.read_text() if out.exists() else "").splitlines():
        name, _, value = line.partition("=")
        found[name] = value
    return found, pane


# @scenario SC-ai-contain-second-mount-engine
def test_the_engine_does_not_read_a_hidden_folder_at_its_second_mount(tmp_path, base, monkeypatch):
    """The engine's own host view empties /tmp (where an agent keeps its socket folder); a second mount
    of a folder of it, outside the folders the view empties, shows nothing of it to the engine."""
    home = base / "home"
    home.mkdir()
    agent = tmp_path / "agent"
    agent.mkdir()
    (agent / "sock.txt").write_text(ENGINE_SECRET + "\n")
    alias = base / "alias"
    alias.mkdir()
    _editor_in(tmp_path, monkeypatch, [_bind(agent, alias)])
    probes = [alias / "sock.txt"]
    found, pane = _engine_reads(tmp_path, home, probes)
    assert "done" in found, "the engine never ran:\n" + pane
    for probe in probes:
        assert ENGINE_SECRET not in found.get(str(probe), ""), \
            "the engine read a hidden folder at its second mount, %s: %s" % (probe, found)
