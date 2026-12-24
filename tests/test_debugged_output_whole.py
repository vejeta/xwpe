"""A program under the debugger writes as it does in a terminal, and the end of what it wrote is there.

Under dlv the end of a long output was lost: the program writes to dlv's own terminal, which was not read to its
end when the program ended.  Under pdb and a68g, which run the program in their own process, the debugger's error
pipe did not wait: a program that wrote more to stderr than the pipe holds got "write could not complete without
blocking", which it never gets in a terminal.

Each program notes in a file how far it came and whether a write failed, so a row asserts what happened to the
program and not only what the screen shows.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_debugged_output_whole.py
"""
import re

import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
ALT_F5 = "\033[15;3~"
USER_SCREEN = "press any key to return to the editor"
START_S = 90                    # a build, a debugger and the program's first stop
RUN_S = 60                      # a megabyte through the debugger
NOTED = "noted.txt"
OWN_CODE = 3                    # the exit code every program here ends with
PAD = 90                        # a line is about 100 bytes
LINES_64K = 700
LINES_1M = 10000
LINES_100K = 1000
LINES_3M = 30000

C = """#include <errno.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
  int n, bad = 0;
  FILE *out;
  for (n = 1; n <= %(lines)d; n++)
    if (fprintf(%(stream)s, "L%%06d %%0%(pad)dd\\n", n, 0) < 0) { bad = errno; break; }
  if (fflush(%(stream)s)) bad = errno;
  out = fopen("%(noted)s", "w");
  fprintf(out, "%%d %%s", n - 1, bad ? strerror(bad) : "none");
  fclose(out);
  return %(code)d;
}
"""
GO = """package main

import (
\t"fmt"
\t"os"
)

func main() {
\tn, why := 0, "none"
\tfor n = 1; n <= %(lines)d; n++ {
\t\tif _, e := fmt.Fprintf(os.%(Stream)s, "L%%06d %%0%(pad)dd\\n", n, 0); e != nil {
\t\t\twhy = e.Error()
\t\t\tbreak
\t\t}
\t}
\tos.WriteFile("%(noted)s", []byte(fmt.Sprintf("%%d %%s", n-1, why)), 0644)
\tos.Exit(%(code)d)
}
"""
RUST = """use std::io::Write;
fn main() {
    let mut n = 0;
    let mut why = String::from("none");
    for i in 1..=%(lines)d {
        if let Err(e) = writeln!(std::io::%(stream)s(), "L{:06} {:0%(pad)d}", i, 0) { why = e.to_string(); break; }
        n = i;
    }
    std::fs::write("%(noted)s", format!("{} {}", n, why)).unwrap();
    std::process::exit(%(code)d);
}
"""
JAVA = """import java.nio.file.*;
public class P {
  public static void main(String[] args) throws Exception {
    int n;
    String pad = "0".repeat(%(pad)d);
    for (n = 1; n <= %(lines)d; n++)
      System.%(short)s.println(String.format("L%%06d ", n) + pad);
    Files.writeString(Path.of("%(noted)s"), (n - 1) + (System.%(short)s.checkError() ? " failed" : " none"));
    System.exit(%(code)d);
  }
}
"""
PY = """import sys
n, why = 0, 'none'
def burst():
    global n, why
    try:
        for n in range(1, %(lines)d + 1):
            sys.%(stream)s.write('L%%06d ' %% n + 'x' * %(pad)d + '\\n')
        sys.%(stream)s.flush()
    except BaseException as e:
        why = repr(e)
burst()
with open('%(noted)s', 'w') as out:
    out.write('%%d %%s' %% (n, why))
sys.exit(%(code)d)
"""
# Algol 68: a failed write to stand error ends the program before it makes the note.
A68 = """BEGIN
  FOR n TO %(lines)d DO
    put(%(stream68)s, ("L", whole(n + 1000000, 0)[2:7], " ", %(pad)d * "0", new line))
  OD;
  FILE f;
  VOID(open(f, "%(noted)s", stand out channel));
  put(f, ("%(lines)d none"));
  close(f)
END
"""
# name: (file, source, tools, environment, does the debugger tell the exit code)
PROGRAMS = {
    "pdb": ("p.py", PY, ("python3",), {}, True),
    "a68g": ("p.a68", A68, ("a68g",), {}, False),
    "gdb": ("p.c", C, ("gcc", "gdb"), {}, True),
    "dlv": ("main.go", GO, ("dlv", "go"), {}, True),
    "lldb-dap": ("main.rs", RUST, ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}, True),
    "jdb": ("P.java", JAVA, ("jdb", "javac"), {}, False),
}


def _text(w):
    return "\n".join(w.display())


def _run_to_its_end(w):
    """Run the program: past the stop at its start, where its debugger makes one, to the line of its end."""
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None or "exited" in _text(w), START_S,
                      what="the stop at the start, or the end"), _text(w)
    if "exited" not in _text(w):
        w.key(CTRL_G, "r", delay=0.5)
    assert wait_until(w, lambda: "Program exited" in _text(w), RUN_S, what="the program's end"), _text(w)


def _shown_numbers(w):
    """The numbers of the program's lines on the screen, top to bottom."""
    return [int(n) for n in re.findall(r"L(\d{6}) ", _text(w))]


def _see_the_output(w, name):
    """Messages, or for pdb, whose program's text is not there, the User Screen."""
    if name == "pdb":
        w.key(ALT_F5, delay=0.8)
        assert wait_until(w, lambda: USER_SCREEN in _text(w), RUN_S, what="the User Screen"), _text(w)
        return
    w.key(CTRL_G, "p", delay=0.8)


def _whole(tmp_path, name, stream, lines):
    filename, source, tools, env, tells_code = PROGRAMS[name]
    require(*tools)
    words = {"lines": lines, "stream": stream, "Stream": stream.capitalize(), "short": stream[3:],
             "pad": PAD, "noted": NOTED, "code": OWN_CODE,
             "stream68": "stand error" if stream == "stderr" else "stand out"}
    if filename.endswith(".go"):
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), source % words, filename=filename, wait=2.0, env_extra=env) as w:
        _run_to_its_end(w)
        assert (tmp_path / NOTED).read_text() == "%d none" % lines, "the program was not left alone by its debugger"
        if tells_code:
            assert "Program exited with code %d" % OWN_CODE in _text(w), _text(w)
        _see_the_output(w, name)
        shown = _shown_numbers(w)
        assert shown and shown[-1] == lines, "the end of the output is not shown: %s\n%s" % (shown, _text(w))
        assert shown == list(range(shown[0], lines + 1)), "lines are missing or out of order: %s" % shown


# @scenario SC-debug-173
@pytest.mark.parametrize("stream,lines", [("stderr", LINES_64K), ("stderr", LINES_1M), ("stdout", LINES_3M)],
                         ids=["stderr-64-KB", "stderr-1-MB", "stdout-3-MB"])
def test_a_script_that_writes_much_under_pdb_runs_as_in_a_terminal(tmp_path, stream, lines):
    _whole(tmp_path, "pdb", stream, lines)


# @scenario SC-debug-173
def test_an_algol_program_that_writes_much_to_stderr_runs_as_in_a_terminal(tmp_path):
    """a68g runs the program in its own process too, as pdb does."""
    _whole(tmp_path, "a68g", "stderr", LINES_64K)


# @scenario SC-debug-173
@pytest.mark.parametrize("name", ["gdb", "dlv", "lldb-dap", "jdb"])
def test_a_megabyte_on_stderr_is_whole(tmp_path, name):
    _whole(tmp_path, name, "stderr", LINES_1M)


# @scenario SC-debug-173
@pytest.mark.parametrize("lines", [LINES_100K, LINES_3M], ids=["1000-lines", "30000-lines"])
@pytest.mark.parametrize("name", ["dlv", "gdb"])
def test_the_end_of_a_long_output_is_there(tmp_path, name, lines):
    _whole(tmp_path, name, "stdout", lines)
