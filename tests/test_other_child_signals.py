"""Servers, assistant commands and scripts start with their signals at the defaults.

The editor ignores SIGINT and SIGPIPE itself, and a signal set to ignore stays
ignored through fork and exec.  A language server, a command the assistant
runs, or a script run from the Run menu must not inherit that: an ignored
SIGPIPE makes a program print broken-pipe errors or spin after the editor
closes its pipe, and an ignored SIGINT makes Ctrl-C do nothing.  Each stand-in
here runs the sigstate program, which records the names of the signals it
ignores; neither signal may be among them.  (The build and Run children are
covered in test_child_signals.py.)
"""
import os
import stat
import subprocess
import time

import pytest

import gui_owner
import procinfo
import program_gate
from wpe_driver import WpeSession, ALT, WPE_BIN

LSP_ALT_Q = "\033q"
SCRIPT_CTRL_F9 = "\033[20;5~"
ENTER = "\r"
RECORD_WAIT_S = 20
RECORD_POLL_S = 0.25
SEED_C_SOURCE = "int main(void){return 0;}\n"
FILES_F3 = "\033OR"
CTRL_C = "\x03"
CTRL_C_SETTLE_S = 2.0
# A script that writes its PID and then waits at the gate's line: it runs
# until the terminal's Ctrl-C stops it.
LOOPING_SCRIPT = ("#!/bin/sh\necho $$ > script.pid\n"
                  + program_gate.STAY_MARKER + "\n")
# A stand-in language server that writes its PID and then waits at the gate's
# line: alive for as long as the row needs, and out of the terminal's process
# group, so the Ctrl-C meant for the script does not reach it.
SLEEPING_SERVER = ("#!/bin/sh\necho $$ > %s\n"
                   + program_gate.STAY_MARKER + "\n")


def _ai_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"autonomous coding agent" in out
    except Exception:
        return False


def _write_executable(path, text):
    with open(path, "w") as fh:
        fh.write(text)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)


def _record_arrives(w, path):
    """Drain the editor until `path` holds a line, or the wait ends."""
    end = time.time() + RECORD_WAIT_S
    while time.time() < end:
        w._drain(RECORD_POLL_S)
        if os.path.exists(path) and os.path.getsize(path) > 0:
            return True
    return False


def _standin_record(tmp_path):
    """The shell line a stand-in runs to write the signals it started with
    ignored to $STANDIN_OUT: the sigstate program, which names them."""
    return "\"%s\" > \"$STANDIN_OUT\"\n" % procinfo.sigstate_program(tmp_path)


def _assert_defaults(path, who):
    """Neither SIGINT nor SIGPIPE is ignored in what `who` recorded."""
    with open(path) as fh:
        ignored = procinfo.signal_names(fh.read(), procinfo.SIGSTATE_IGNORED)
    assert "INT" not in ignored, "%s inherited SIGINT ignored (%s)" % (who, ignored)
    assert "PIPE" not in ignored, "%s inherited SIGPIPE ignored (%s)" % (who, ignored)


def test_a_language_server_starts_with_default_signals(tmp_path):
    """Alt-Q E starts the server for a C file; the stand-in named clangd
    records the dispositions it was started with."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    out = tmp_path / "lsp-sigign.txt"
    _write_executable(str(bindir / "clangd"),
                      "#!/bin/sh\n" + _standin_record(tmp_path) + "cat > /dev/null\n")
    env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
           "STANDIN_OUT": str(out)}
    with WpeSession(str(tmp_path), SEED_C_SOURCE, filename="demo.c",
                    wait=1.5, env_extra=env) as w:
        w.key(LSP_ALT_Q, delay=0.4)
        w.key("e", delay=1.0)
        assert _record_arrives(w, str(out)), \
            "the stand-in server never started"
    _assert_defaults(str(out), "the language server")


@pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")
def test_a_command_the_assistant_runs_starts_with_default_signals(tmp_path):
    """The assistant's run_command tool runs a shell command; it records the
    dispositions it was started with."""
    out = tmp_path / "tool-sigign.txt"
    reply = ("TOOL run_command \"%s\" > %s"
             "@@TURN@@DONE recorded" % (procinfo.sigstate_program(tmp_path), out))
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto"}
    with WpeSession(str(tmp_path), SEED_C_SOURCE, env_extra=env) as w:
        w.key(ALT.AI)
        w.key("g")
        w.key("record it")
        w.key(ENTER, delay=0.5)
        assert _record_arrives(w, str(out)), \
            "the assistant's command never ran"
    _assert_defaults(str(out), "the assistant's command")


def test_a_script_run_from_the_editor_starts_with_default_signals(tmp_path):
    """Ctrl-F9 on a shell script runs it in the terminal; the script records
    the dispositions it was started with."""
    out = tmp_path / "script-sigign.txt"
    script = "#!/bin/sh\n\"%s\" > %s\n" % (procinfo.sigstate_program(tmp_path), out)
    with WpeSession(str(tmp_path), script, filename="run.sh",
                    wait=1.5) as w:
        w.key(SCRIPT_CTRL_F9, delay=0.8)
        assert _record_arrives(w, str(out)), "the script never ran"
        w.key(ENTER, delay=0.4)
    _assert_defaults(str(out), "the script")


def _kill_quietly(pid):
    """End a stand-in the row started; it may already be gone."""
    try:
        os.kill(pid, 9)
    except OSError:
        pass


def test_ctrl_c_that_stops_a_script_leaves_the_language_server_running(
        tmp_path):
    """A script run from the editor gets the terminal, and Ctrl-C stops it.
    The language server started earlier for a C file runs on: the Ctrl-C
    was meant for the script, and losing the server would silently end
    completion and diagnostics."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    server_pid = tmp_path / "server.pid"
    script_pid = tmp_path / "script.pid"
    gate = program_gate.ProgramGate(tmp_path)
    _write_executable(str(bindir / "clangd"),
                      gate.fill_markers(SLEEPING_SERVER % server_pid, "sh"))
    _write_executable(str(tmp_path / "run.sh"),
                      gate.fill_markers(LOOPING_SCRIPT, "sh"))
    env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    with WpeSession(str(tmp_path), SEED_C_SOURCE, filename="demo.c",
                    wait=1.5, env_extra=env) as w:
        w.key(LSP_ALT_Q, delay=0.4)
        w.key("e", delay=1.0)
        assert _record_arrives(w, str(server_pid)), \
            "the stand-in server never started"
        server = int(server_pid.read_text())
        w.key(FILES_F3, delay=0.8)
        w.key("run.sh", delay=0.3)
        w.key(ENTER, delay=1.0)
        w.key(SCRIPT_CTRL_F9, delay=0.5)
        assert _record_arrives(w, str(script_pid)), "the script never ran"
        script = int(script_pid.read_text())
        assert gui_owner.process_running(server), "the server ended before the Ctrl-C"
        w.key(CTRL_C, delay=0.5)
        w._drain(CTRL_C_SETTLE_S)
        script_ran_on = gui_owner.process_running(script)
        server_ran_on = gui_owner.process_running(server)
        w.key(ENTER, delay=0.5)
        _kill_quietly(script)
        _kill_quietly(server)
    assert not script_ran_on, "Ctrl-C did not stop the script"
    assert server_ran_on, \
        "the Ctrl-C that stopped the script also ended the language server"
