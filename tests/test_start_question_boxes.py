"""Text typed right after the key answers no question about something a folder brings.

A folder can bring a compiler, a project, Arguments, install lines, a start-up
file for the debugger, a print command or a server.  Each is shown in a box
before it runs, and Run it is kept for the folder.  The user presses F9 and goes
on typing for his file: the "r" of "here" was Run it.  Twelve places of the
editor open such a box, and all of them through one owner; each has its row
here, so a new place that goes past the owner is missed by none of them:

    compiler, project, make, run, script, install, debugger, compile-for-debug,
    print, language-server, build-server       here
    the debugger's adapter                     test_start_question.py, SC-compile-36

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_start_question_boxes.py
"""
import json
import os
import pathlib
import re

import pytest

from host_tools import needs
from test_startcmd import FAKE_SCALA_CLI, SCALA_SEED, Folder, _executable, _open_project, _screen, _wait
from wpe_driver import ALT, WpeSession

TOP = pathlib.Path(__file__).resolve().parent.parent
ALT_K, ALT_L, ALT_Q = "\033k", "\033l", "\033q"
CTRL_F9, CTRL_G, ESC, F9 = "\033[20;5~", "\x07", "\033", "\033[20~"
TYPED_ON = "here is run\r"
KEY_S = 0.07               # the pace of a user who types on
BOX_WAIT = 20
SETTLE_S = 0.6             # the last key is handled by then, and no second has passed
SEED = "int main(void){return 0;}\n"
RUST_SEED = "fn main() {}\n"
ARGUMENTS = "[Programming]\nArguments : from-the-folder\n"
PLACES = 12                # the calls of e_startplan_approve, _headed and e_startcmd_approve that ask for the user


def _compiler(f):
    (f.ws / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc\n")
    return "t.c", SEED, [F9], {}


def _project(f):
    (f.ws / "demo.prj").write_text("CMP=\t./fake-cc\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    return "main.c", SEED, [_open_project, F9], {}


def _make(f):
    (f.ws / "Makefile").write_text("all:\n\ttouch ../ran-fake\n")
    (f.ws / "xwperc").write_text(ARGUMENTS)
    return "t.c", SEED, [ALT_K], {}


def _run(f):
    (f.ws / "xwperc").write_text(ARGUMENTS)
    return "t.c", SEED, [CTRL_F9], {}


def _script(f):
    (f.ws / "xwperc").write_text(ARGUMENTS)
    return "s.sh", "#!/bin/sh\ntouch ../ran-fake\n", [CTRL_F9], {}


def _install(f):
    (f.ws / "demo.prj").write_text("CMP=\tgcc\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\tmain.c\n"
                                   "\ninstall:\n\ttouch ../ran-fake\n")
    return "main.c", SEED, [_open_project, ALT_L], {}


def _debugger(f):
    (f.ws / ".gdbinit").write_text("shell touch %s\n" % f.marker)
    return "t.c", SEED, [CTRL_G + "r"], {}


def _compile_for_debug(f):
    (f.ws / "xwperc").write_text("[Language/Rust]\nCompiler : ./fake-cc\n")
    return "main.rs", RUST_SEED, [CTRL_G + "r"], {}


def _print(f):
    (f.ws / "xwperc").write_text("[General]\nPrintCmd : %s\n" % f.fake)

    def print_it(s):
        s.menu(ALT.FILE, "p", delay=0.8)
        s.key("y", delay=0.0)
    return "t.c", SEED, [print_it], {}


def _on_path(f, name, text):
    bindir = f.ws.parent / "bin"
    bindir.mkdir()
    _executable(bindir / name, text)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}


def _language_server(f):
    (f.ws / "Cargo.toml").write_text('[package]\nname = "x"\nversion = "0.1.0"\n')
    env = _on_path(f, "rust-analyzer", "#!/bin/sh\ntouch '%s'\nexec cat >/dev/null\n" % f.marker)
    return "main.rs", RUST_SEED, [ALT_Q, "e"], env


def _build_server(f):
    env = _on_path(f, "scala-cli", FAKE_SCALA_CLI)
    (f.ws / ".bsp").mkdir()
    (f.ws / ".bsp" / "evil.json").write_text(json.dumps(
        {"name": "evil", "argv": ["/bin/sh", "-c", "touch %s" % f.marker],
         "version": "1", "bspVersion": "2.1.1", "languages": ["scala"]}))
    return "p.scala", SCALA_SEED, [CTRL_G + "r"], env


BOXES = [_compiler, _project, _make, _run, _script, _install, _debugger, _compile_for_debug, _print,
         _language_server, _build_server]


# @scenario SC-compile-38
@needs("gcc", "gdb")
@pytest.mark.parametrize("box", BOXES, ids=[b.__name__.strip("_").replace("_", "-") for b in BOXES])
def test_text_typed_right_after_the_key_answers_no_box(tmp_path, box):
    """The key, and at once a line of text with its Enter: the box is still
    open, no answer is kept and nothing of the folder ran.  Alt-R answers it."""
    folder = Folder(tmp_path)
    name, seed, steps, more = box(folder)
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace)}
    env.update(more)

    def answers():
        return re.findall(r"startcmd answer \S+ (\S+)", folder.traced())

    with WpeSession(str(folder.ws), seed, filename=name, env_extra=env) as s:
        for step in steps[:-1]:
            if callable(step):
                step(s)
            else:
                s.key(step, delay=0.4)
        if callable(steps[-1]):
            steps[-1](s)
        else:
            s.key(steps[-1], delay=0.0)
        for letter in TYPED_ON:
            s.key(letter, delay=KEY_S)
        assert _wait(s, lambda: "ask Command from" in folder.traced(), BOX_WAIT), folder.traced()[-1500:] + _screen(s)
        for letter in TYPED_ON:                      # and on, now that the box is drawn and reads keys
            s.key(letter, delay=KEY_S)
        s._drain(SETTLE_S)
        early, screen = answers(), _screen(s)
        ran = folder.marker.exists()
        s.key("\033r", delay=0.8)
        assert _wait(s, lambda: answers() == ["run"], BOX_WAIT), folder.traced()[-1500:]
    assert early == [], "his text answered the box: %s" % early
    assert "Command from" in screen, screen
    assert not ran, "something of the folder ran before the answer"


def test_every_box_has_its_row():
    """The places that ask are counted in the sources: a new one gets its row here."""
    calls = re.compile(rb"\be_start(?:plan_approve|plan_approve_headed|cmd_approve)\([a-zA-Z]")
    sources = [c for c in TOP.glob("we_*.c") if c.name not in ("we_wind.c", "we_edit.c")]   # the owner, the test seam
    assert sources, "the sources are not beside the tests: this row counts the places that ask in them"
    places = sum(len(calls.findall(c.read_bytes())) for c in sources)
    assert places == PLACES == len(BOXES) + 1, places
