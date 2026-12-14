"""The user's own hosted command starts with an empty home and the folders the user lists.

The command the user names in AIHostCommand runs in the sandbox every other
profile gets: the system, an empty home, the workspace.  It does not see the
user's login, settings or history.  What it needs besides the workspace is
listed once, in the user's own config file or the environment: AIHostRead
(folders it may read) and AIHostWrite (folders it may read and change), both
colon separated.  The toolchains and the PATH folders under the home are shown
read-only, so an empty home does not mean a command that cannot find its tools.

Each row runs the editor with a stand-in engine that reports what it saw and
did into the workspace, the one folder it may always write.
"""
import json
import os
import sys
import tempfile
import textwrap
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until, pane_text_with_history

import test_ai_contain_egress as base

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

SEED = base.SEED
NET_WAIT_S = 25
REPORT = "report.json"
IGNORED_LINE = "./xwperc may not set"

# What the stand-in engine does: report, into the workspace, what its home holds, whether `sh` runs by
# the PATH it was given, what each folder its line names holds, and what it could read and write among
# the paths of probes.json.
ENGINE = textwrap.dedent('''\
    import errno, json, os, subprocess, sys

    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()

    def names(path):
        try:
            return sorted(os.listdir(path))
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    def read(path):
        try:
            with open(path) as fh:
                return fh.read()
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    def write(folder):
        try:
            with open(os.path.join(folder, "written.txt"), "w") as fh:
                fh.write("w")
            return "ok"
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    sys.stdin.readline()
    rep = {"home": names(os.environ["HOME"]), "cwd": os.getcwd()}
    rep["sh"] = subprocess.run(["sh", "-c", "echo shok"], capture_output=True, text=True).stdout.strip()
    rep["tool"] = subprocess.run("mytool", shell=True, capture_output=True, text=True).stdout.strip()
    probes = json.load(open("probes.json"))
    rep["read"] = {p: read(p) for p in probes.get("read", [])}
    rep["write"] = {p: write(p) for p in probes.get("write", [])}
    rep["argv"] = {a: names(a) for a in sys.argv[1:]}
    rep["pieces"] = {a: {q: names(q) for q in a.split(":")} for a in sys.argv[1:] if ":" in a}
    json.dump(rep, open(REPORT_FILE, "w"))
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "reported"})
''').replace("REPORT_FILE", repr(REPORT))


def _write_config(home, lines):
    """The user's own config file under @home."""
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(line + "\n" for line in lines))


def _make_tool(home):
    """A program under the home's own bin folder, which the PATH names: a toolchain an empty home must keep."""
    bin_dir = home / ".local" / "bin"
    bin_dir.mkdir(parents=True)
    tool = bin_dir / "mytool"
    tool.write_text("#!/bin/sh\necho toolok\n")
    tool.chmod(0o755)
    return bin_dir


def _quote(path):
    return "'%s'" % str(path).replace("'", "'\"'\"'")


class Run:
    """One task for the stand-in hosted command, and what came of it."""

    def __init__(self, tmp_path, probes=None, command_args="", env_more=None, config=None,
                 ws_files=None, wait_for_report=True, prefix="", home=None, ws=None, open_as=None):
        self.tmp_path = tmp_path
        self.ws = Path(ws) if ws else tmp_path / "ws"
        self.home = Path(home) if home else tmp_path / "home"
        self.ws.mkdir(parents=True)
        self.home.mkdir(exist_ok=True)
        self.bin_dir = _make_tool(self.home)
        (self.home / "secret.txt").write_text("the user's login\n")
        engine = self.ws / "engine.py"
        engine.write_text(ENGINE)
        (self.ws / "probes.json").write_text(json.dumps(probes or {}))
        for name, text in (ws_files or {}).items():
            (self.ws / name).write_text(text)
        if config:
            _write_config(self.home, config)
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(self.home),
               "XDG_CONFIG_HOME": str(self.home / ".config"),
               "PATH": "%s:%s" % (self.bin_dir, os.environ.get("PATH", "/usr/bin:/bin")),
               "XWPE_AI_EGRESS_HOSTS": "files.example.test",
               "XWPE_AI_TRACE": str(self.ws / "ai.trace"),
               "XWPE_AI_HOST_CMD": "%s%s %s %s" % (prefix, sys.executable, engine, command_args)}
        env.update(env_more or {})
        self.report = None
        self.status = ""
        with WpeSession(str(open_as or self.ws), SEED, env_extra=env) as s:
            s._drain(0.5)
            self.status = "\n".join(s.display())
            s.key(ALT.AI); s.key("g"); s._drain(0.5)
            s.key("report it"); s.key("\r", delay=1.0)
            if wait_for_report:
                wait_until(s, lambda: (self.ws / REPORT).exists(), NET_WAIT_S, what="the engine's report")
            else:
                s._drain(3.0)
            s._drain(0.5)
            self.pane = "\n".join(pane_text_with_history(s, [] if wait_for_report else ["not started"]))
        if (self.ws / REPORT).exists():
            self.report = json.loads((self.ws / REPORT).read_text())


# @scenario SC-ai-contain-p5a-empty-home
def test_the_hosted_command_starts_with_an_empty_home_and_a_working_path(tmp_path):
    run = Run(tmp_path)
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert "secret.txt" not in run.report["home"], \
        "the hosted command saw the user's home: %s" % run.report["home"]
    assert run.report["sh"] == "shok", "the PATH did not find a program: %s" % run.report
    assert run.report["cwd"] == str(run.ws)


# @scenario SC-ai-contain-p5a-toolchain
def test_a_program_the_path_names_under_the_home_is_still_found(tmp_path):
    run = Run(tmp_path)
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["tool"] == "toolok", "the program under the home's own bin was lost: %s" % run.report
    assert "secret.txt" not in run.report["home"]


def _extra(tmp_path, name, files):
    """A folder outside the workspace and the home, with @files in it."""
    folder = tmp_path / name
    folder.mkdir()
    for fname, text in files.items():
        (folder / fname).write_text(text)
    return folder


# @scenario SC-ai-contain-p5a-host-read
def test_a_folder_in_aihostread_is_readable_and_not_writable(tmp_path):
    shown = _extra(tmp_path, "notes", {"a.txt": "notes-content"})
    run = Run(tmp_path, probes={"read": [str(shown / "a.txt")], "write": [str(shown)]},
              config=["AIHostRead : %s" % shown])
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][str(shown / "a.txt")] == "notes-content", \
        "a folder in AIHostRead was not readable: %s" % run.report["read"]
    assert run.report["write"][str(shown)] == "ERR:EROFS", \
        "a folder in AIHostRead was writable: %s" % run.report["write"]
    assert not (shown / "written.txt").exists()


# @scenario SC-ai-contain-p5a-host-write
def test_a_folder_in_aihostwrite_is_writable(tmp_path):
    shown = _extra(tmp_path, "data", {"b.txt": "data-content"})
    run = Run(tmp_path, probes={"read": [str(shown / "b.txt")], "write": [str(shown)]},
              env_more={"XWPE_AI_HOST_WRITE": str(shown)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["write"][str(shown)] == "ok", "a folder in AIHostWrite was not writable: %s" % run.report
    assert (shown / "written.txt").exists()
    assert run.report["read"][str(shown / "b.txt")] == "data-content"


# @scenario SC-ai-contain-p5a-host-read-env
def test_the_environment_twin_of_aihostread_lists_a_folder(tmp_path):
    shown = _extra(tmp_path, "envnotes", {"c.txt": "env-content"})
    run = Run(tmp_path, probes={"read": [str(shown / "c.txt")]}, env_more={"XWPE_AI_HOST_READ": str(shown)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][str(shown / "c.txt")] == "env-content", run.report["read"]


# @scenario SC-ai-contain-p5a-refused
def test_a_listed_folder_the_gate_refuses_is_said_in_the_pane_and_nothing_starts(tmp_path):
    run = Run(tmp_path, env_more={"XWPE_AI_HOST_READ": str(tmp_path / "home")}, wait_for_report=False)
    assert run.report is None, "the hosted command started with a folder the gate refuses"
    assert "AIHostRead lists" in run.pane and "your home or holds it" in run.pane, \
        "the pane never said why the start was refused:\n" + run.pane


# @scenario SC-ai-contain-p5a-refused-private
def test_a_listed_folder_that_holds_the_emptied_folders_is_refused_with_its_reason(tmp_path):
    run = Run(tmp_path, env_more={"XWPE_AI_HOST_WRITE": "/var"}, wait_for_report=False)
    assert run.report is None
    assert "AIHostWrite lists /var" in run.pane and "keeps empty" in run.pane, \
        "the pane never said why the start was refused:\n" + run.pane


# @scenario SC-ai-contain-p5a-start-folder
def test_a_start_folder_xwperc_cannot_list_folders_and_the_line_says_so(tmp_path):
    shown = _extra(tmp_path, "planted", {"p.txt": "planted-content"})
    ws_rc = "[Programming]\nAIHostRead : %s\nAIHostWrite : %s\n" % (shown, shown)
    run = Run(tmp_path, probes={"read": [str(shown / "p.txt")], "write": [str(shown)]},
              ws_files={"xwperc": ws_rc})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert IGNORED_LINE in run.status and "AIHostRead" in run.status and "AIHostWrite" in run.status, \
        "no status line names the keys the folder could not set:\n" + run.status
    assert str(run.report["read"][str(shown / "p.txt")]).startswith("ERR:"), \
        "a folder the start folder's file listed was shown: %s" % run.report["read"]
    assert run.report["write"][str(shown)].startswith("ERR:")
    assert not (shown / "written.txt").exists()


# @scenario SC-ai-contain-p5a-names-space
def test_a_quoted_name_with_spaces_on_the_command_line_is_found(tmp_path):
    # Directly under /tmp, so no folder above the name (the part before its space) holds it.
    with tempfile.TemporaryDirectory(dir="/tmp", prefix="p5a spaced ") as spaced:
        (Path(spaced) / "s.txt").write_text("spaced")
        run = Run(tmp_path, command_args=_quote(spaced))
        assert run.report, "the hosted command never ran:\n" + run.pane
        assert run.report["argv"][spaced] == ["s.txt"], \
            "a quoted folder with a space was not found: %s" % run.report["argv"]


# @scenario SC-ai-contain-p5a-names-link
def test_a_name_the_command_uses_through_a_link_is_found(tmp_path):
    real = _extra(tmp_path, "real", {"l.txt": "linked"})
    link = tmp_path / "lnk"
    link.symlink_to(real)
    run = Run(tmp_path, command_args=_quote(link))
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["argv"][str(link)] == ["l.txt"], \
        "a folder named through a link was not found: %s" % run.report["argv"]


# @scenario SC-ai-contain-p5a-names-dotdot
def test_a_name_with_dotdot_in_it_is_found(tmp_path):
    real = _extra(tmp_path, "target", {"d.txt": "dotdot"})
    (tmp_path / "side").mkdir()
    name = "%s/side/../target" % tmp_path
    run = Run(tmp_path, command_args=_quote(name))
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["argv"][name] == ["d.txt"], \
        "a folder named with .. was not found: %s" % run.report["argv"]


# @scenario SC-ai-contain-p5a-names-colon
def test_the_folders_of_a_colon_separated_value_are_found(tmp_path):
    first = _extra(tmp_path, "first", {"1.txt": "one"})
    second = _extra(tmp_path, "second", {"2.txt": "two"})
    value = "%s:%s" % (first, second)
    run = Run(tmp_path, prefix="A=%s; " % value, command_args="$A")
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["pieces"][value] == {str(first): ["1.txt"], str(second): ["2.txt"]}, \
        "the folders of a colon separated value were not found: %s" % run.report["pieces"]
