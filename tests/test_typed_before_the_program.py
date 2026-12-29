"""Letters typed between Run under the debugger and the program's start belong to the program.

A terminal keeps what is typed ahead and gives it to the program that reads next.  The editor builds the program and
loads the debugger first, and refused those letters as "Read-only window".

The debugger (or the compiler) of a row waits for a file the row makes, so the letters are typed while the start waits
and not at a guessed moment.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_typed_before_the_program.py
"""
import os
import shutil

import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
CTRL_F2 = "\x1b[1;5Q"
ESC = "\x1b"
ALT_1 = "\0331"
F8 = "\033[19~"
START_S = 60
SHOW_S = 20
KEPT = "Kept for the program: %d letter"
NOT_GIVEN = "never reached the program"
C = '#include <stdio.h>\nint main(void)\n{\n  char n[40], m[40];\n  printf("name? ");\n  fflush(stdout);\n' \
    '  scanf("%39s", n);\n  scanf("%39s", m);\n  printf("got %s and %s\\n", n, m);\n  return 0;\n}\n'
PY = "name = input('name? ')\nmore = input()\nprint('got', name, 'and', more)\n"
GO = 'package main\n\nimport "fmt"\n\nfunc main() {\n\tvar n, m string\n\tfmt.Print("name? ")\n\tfmt.Scanln(&n)\n' \
     '\tfmt.Scanln(&m)\n\tfmt.Println("got", n, "and", m)\n}\n'
RUST = ('use std::io::Write;\nfn main() {\n    let (mut n, mut m) = (String::new(), String::new());\n'
        '    print!("name? ");\n    std::io::stdout().flush().unwrap();\n    std::io::stdin().read_line(&mut n).unwrap();\n'
        '    std::io::stdin().read_line(&mut m).unwrap();\n    println!("got {} and {}", n.trim(), m.trim());\n}\n')
# The debugger, its file and text, the program that waits, what else the row needs.
CASES = {"gdb": ("p.c", C, "gdb", ("gcc",), {}),
         "gdb-mi": ("p.c", C, "gdb", ("gcc",), {"XWPE_GDB_INTERFACE": "mi"}),
         "pdb": ("p.py", PY, "python3", (), {}),
         "dlv": ("main.go", GO, "dlv", ("go",), {}),
         "gdb-dap": ("main.rs", RUST, "gdb", ("rustc",), {"XWPE_DAP_ADAPTER": "gdb"}),
         "lldb-dap": ("main.rs", RUST, "lldb-dap", ("rustc",), {"XWPE_DAP_ADAPTER": "lldb"})}
START_LEAVES_HIM_IN_THE_SOURCE = ("gdb-dap", "lldb-dap")
EACH = pytest.mark.parametrize("name", list(CASES))
WAITS = '#!/bin/sh\ncase "$*" in %s) exec %s "$@";; esac\n' \
        ': > %s\n[ -e %s ] || read go < %s\nexec %s "$@"\n'
NOT_HELD = "*--version*|*-dumpversion*"
QUESTION = "|*-batch*"          # the editor asks gdb which folders the user trusts, before the start
CALLS = 64                      # more calls of one tool than a start makes


class Held:
    """A session whose @tool waits until the row lets it go, at its start or, with @question, before it is asked."""

    def __init__(self, tmp_path, name, tool=None, question=False):
        filename, self.source, own, more, env = CASES[name]
        tool = tool or own
        require(own, tool, *more)
        folder = tmp_path / "his"
        folder.mkdir()
        stubs = tmp_path / "stubs"
        stubs.mkdir()
        self.arrived, self.open = tmp_path / "arrived", tmp_path / "open"
        gate = tmp_path / "gate"
        os.mkfifo(str(gate))
        self.gate = os.open(str(gate), os.O_RDWR)     # held open, so a call that comes late still finds its line
        real, stub = shutil.which(tool), stubs / tool
        passes = NOT_HELD if question else NOT_HELD + QUESTION
        stub.write_text(WAITS % (passes, real, self.arrived, self.open, gate, real))
        stub.chmod(0o755)
        if filename.endswith(".go"):
            (folder / "go.mod").write_text("module asks\n\ngo 1.21\n")
        self.w = WpeSession(str(folder), self.source, filename=filename, wait=2.0,
                            env_extra=dict(env, PATH="%s:%s" % (stubs, os.environ.get("PATH", ""))))

    def __enter__(self):
        self.w.__enter__()
        return self

    def __exit__(self, *how):
        self.go()
        try:
            return self.w.__exit__(*how)
        finally:
            os.close(self.gate)

    def go(self):
        if not self.open.exists():
            self.open.write_text("")
            os.write(self.gate, b"\n" * CALLS)

    def text(self):
        return "\n".join(self.w.display())

    def bottom(self):
        return self.w.display()[-1]

    def sees(self, words, seconds=SHOW_S):
        assert wait_until(self.w, lambda: words in self.text(), seconds, what=words), \
            "%r never shows:\n%s" % (words, self.text())

    def run(self):
        self.w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(self.w, self.arrived.exists, START_S, what="the start to wait"), self.text()

    def source_is_whole(self):
        assert self.w.text() == self.source, "the letters went into the file"


def _to_the_answer(h, words):
    """Run on, from the stop at the start of main where the debugger makes one, to @words."""
    assert wait_until(h.w, lambda: h.w.mark_line() is not None or words in h.text(), START_S, what="the start"), h.text()
    if words not in h.text():
        h.w.key(CTRL_G, "r", delay=0.5)
    h.sees(words, START_S)


# @scenario SC-debug-174
@EACH
def test_letters_typed_while_the_debugger_starts_reach_the_program(tmp_path, name):
    with Held(tmp_path, name) as h:
        h.run()
        if name in START_LEAVES_HIM_IN_THE_SOURCE:
            h.w.key(CTRL_G, "p", delay=0.5)           # Messages, where he types to the program
        h.w.key("Ann\r", delay=0.3)
        h.w.key("Bob\r", delay=0.3)
        assert KEPT % 8 in h.bottom(), h.text()
        h.go()
        _to_the_answer(h, "got Ann and Bob")
        h.source_is_whole()


# @scenario SC-debug-174
def test_letters_typed_while_gdb_reads_his_set_up_reach_the_program(tmp_path):
    """A long ~/.gdbinit: the editor waits for gdb's answer before it starts the debugger."""
    with Held(tmp_path, "gdb", question=True) as h:
        h.run()
        h.w.key("Ann\r", delay=0.3)
        h.w.key("Bob\r", delay=0.3)
        h.go()
        _to_the_answer(h, "got Ann and Bob")
        h.source_is_whole()


# @scenario SC-debug-174
def test_letters_typed_while_it_is_built_reach_the_program_in_order(tmp_path):
    with Held(tmp_path, "gdb", tool="gcc") as h:
        h.run()
        h.w.key("Ann\r", delay=0.3)
        h.go()
        h.w.key("Bob\r", delay=0.3)
        _to_the_answer(h, "got Ann and Bob")
        h.source_is_whole()


# @scenario SC-debug-174
def test_a_failed_build_says_how_many_letters_went_nowhere(tmp_path):
    with Held(tmp_path, "gdb", tool="gcc") as h:
        h.w.key("x", delay=0.2)                  # no C any more
        h.source = "x" + h.source
        h.run()
        h.w.key("Ann\r", delay=0.3)
        assert KEPT % 4 in h.bottom(), h.text()
        h.go()
        h.sees("4 letters " + NOT_GIVEN, START_S)
        assert h.w.text() == h.source


# @scenario SC-debug-174
@pytest.mark.parametrize("keys", [(CTRL_F2,), (ESC,)], ids=["quit", "esc"])
@pytest.mark.parametrize("tool", ["gcc", "gdb"], ids=["built", "loaded"])
def test_a_start_given_up_drops_the_letters_and_the_next_one_has_none(tmp_path, tool, keys):
    with Held(tmp_path, "gdb", tool=tool) as h:
        h.run()
        h.w.key("Ann\r", delay=0.3)
        h.w.key(*keys, delay=0.5)
        h.sees("4 letters " + NOT_GIVEN)
        h.source_is_whole()
        h.go()
        h.w.key(ALT_1, delay=0.4)
        h.w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(h.w, lambda: h.w.mark_line() is not None, START_S, what="the next session"), h.text()
        h.w.key(CTRL_G, "r", delay=0.5)
        h.sees("name?", START_S)
        h.w.key(CTRL_G, "p", delay=0.4)
        h.w.key("Cid\rDan\r", delay=0.3)
        h.sees("got Cid and Dan")


# @scenario SC-debug-174
def test_a_key_of_the_editors_keeps_its_meaning_while_it_starts(tmp_path):
    with Held(tmp_path, "gdb") as h:
        h.run()
        h.w.key("An", delay=0.3)
        h.w.key(F8, delay=0.4)
        assert "debugger is starting" in h.bottom(), h.text()
        h.w.key("\x7f", "nn\rBob\r", delay=0.3)
        h.go()
        _to_the_answer(h, "got Ann and Bob")


# @scenario SC-debug-174
def test_more_than_the_terminal_holds_is_not_kept_and_the_row_says_so(tmp_path):
    with Held(tmp_path, "gdb") as h:
        h.run()
        for _ in range(42):
            h.w.key("n" * 99 + "\r", delay=0.05)
        h.sees("Kept for the program: 4096 letters, no more fit")
        h.source_is_whole()
