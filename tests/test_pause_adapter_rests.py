"""Pause under the debug adapters next to another command: Run or Finish
pressed while a Pause is being asked, and a second program debugged after the
first in the same editor."""

import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
DOWN = "\033[B"
F3_FILES = "\033OR"
START_S = 90
STOP_S = 30

RUST = ('fn work(n: u64) -> u64 {\n'
        '    let s = n + 1;\n'
        '    std::thread::sleep(std::time::Duration::from_millis(20));\n'
        '    s\n'
        '}\n'
        'fn main() {\n'
        '    let mut n = 0;\n'
        '    while n < 1000000 {\n'
        '        n = work(n);\n'
        '    }\n'
        '}\n')
GO = ('package main\n\nimport "time"\n\n'
      'func work(n int) int {\n\ts := n + 1\n\ttime.Sleep(20 * time.Millisecond)\n\treturn s\n}\n\n'
      'func main() {\n\tn := 0\n\tfor n < 1000000 {\n\t\tn = work(n)\n\t}\n}\n')
# adapter: file, text, a line in work(), his lines, tools, environment
CASES = {
    "gdb-dap": ("a.rs", RUST, 2, range(1, 12), ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    "lldb-dap": ("a.rs", RUST, 2, range(1, 12), ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
    "dlv": ("a.go", GO, 6, range(5, 17), ("dlv", "go"), None),
}


def _text(w):
    return "\n".join(w.display())


def _session(tmp_path, adapter):
    name, text, _, _, tools, env = CASES[adapter]
    require(*tools)
    if adapter == "dlv":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    return WpeSession(str(tmp_path), text, filename=name, wait=2.0, env_extra=env)


def _runs(w):
    return w.mark_line() is None and "Pause" in w.display()[-1]


def _run_free(w, line, lower=0):
    """The program running in his loop with no breakpoint left: stopped on one
    at @line first, which is then removed.  @lower: the rows a window on top of
    another stands below the first one's (the mark is counted from there)."""
    for _ in range(line - 1):
        w.key(DOWN, delay=0.2)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() == line + lower, START_S, what="the first stop"), _text(w)
    w.key(CTRL_G, "b", delay=0.6)
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: _runs(w), STOP_S, what="the program running"), _text(w)


def _paused_on_his_line(w, lines):
    assert wait_until(w, lambda: w.mark_line() is not None, STOP_S, what="the stop"), _text(w)
    assert w.mark_line() in lines, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter", ["gdb-dap", "lldb-dap"])
def test_a_run_pressed_behind_the_pause_takes_it_back_under_an_adapter(tmp_path, adapter):
    line = CASES[adapter][2]
    with _session(tmp_path, adapter) as w:
        for _ in range(line - 1):
            w.key(DOWN, delay=0.2)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G + "r" + CTRL_G + "i" + CTRL_G + "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == line, START_S, what="the breakpoint"), _text(w)
        assert "Paused" not in w.display()[-1], _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter", sorted(CASES))
def test_run_in_one_write_with_pause_of_a_running_program(tmp_path, adapter):
    """Whatever it ends as, the row and the mark agree, and Pause works."""
    lines = CASES[adapter][3]
    with _session(tmp_path, adapter) as w:
        _run_free(w, CASES[adapter][2])
        w.key(CTRL_G + "i" + CTRL_G + "r", delay=4.0)
        if w.mark_line() is None:
            assert "Paused" not in w.display()[-1], _text(w)
            w.key(CTRL_G, "i", delay=0.5)
        _paused_on_his_line(w, lines)


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter", sorted(CASES))
def test_finish_in_one_write_with_pause_ends_on_his_line(tmp_path, adapter):
    lines = CASES[adapter][3]
    with _session(tmp_path, adapter) as w:
        _run_free(w, CASES[adapter][2])
        w.key(CTRL_G + "i" + CTRL_G + "f", delay=6.0)
        if w.mark_line() is None:
            assert "Paused" not in w.display()[-1], _text(w)
            w.key(CTRL_G, "i", delay=0.5)
        _paused_on_his_line(w, lines)


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter", sorted(CASES))
def test_a_second_program_after_the_first_is_paused_on_its_own_line(tmp_path, adapter):
    name, text, _, lines, _, _ = CASES[adapter]
    second = "b" + name[1:]
    (tmp_path / second).write_text("// the second\n\n" + text if adapter != "dlv" else
                                   text.replace("package main\n", "package main\n\n// the second\n"))
    first = tmp_path / "one"                         # a folder of its own: two Go programs
    first.mkdir()
    env = CASES[adapter][5]
    require(*CASES[adapter][4])
    if adapter == "dlv":
        (tmp_path / "go.mod").write_text("module second\n\ngo 1.21\n")
        (first / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), text, filename="one/" + name, wait=2.0, env_extra=env) as w:
        _run_free(w, CASES[adapter][2])
        w.key(CTRL_G, "i", delay=0.5)
        _paused_on_his_line(w, lines)
        w.key(CTRL_G, "q", delay=3.0)
        w.key(F3_FILES, delay=0.8)
        w.key(second, delay=0.6)
        w.key("\r", delay=1.5)
        assert "the second" in _text(w), _text(w)
        _run_free(w, CASES[adapter][2] + 2, lower=1)     # two lines were put in front
        w.key(CTRL_G, "i", delay=0.5)
        _paused_on_his_line(w, range(lines.start + 3, lines.stop + 3))
        assert "the second" in _text(w), _text(w)
