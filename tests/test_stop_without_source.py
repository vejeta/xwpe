"""A stop in a source that is not on this disk opens no box.

A library names the sources it was built from (/rustc/<hash>/library/..., the C
library's own), and they are seldom here.  A step that ends in one goes on to the
user's line.  A stop that is to be shown there (a source of his own folder that
has gone) is named on the status row, and the mark, the Watches and the Stack
window stand on the innermost frame whose file is here.
"""
import re

import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
F7 = "\033[18~"
F8 = "\033[19~"
START_S = 90               # a build, a debugger and the program's first stop
STOP_S = 20                # the stop after a key
NOT_HERE = "which is not on this disk"
BOX_WORDS = "Can't find file"
WATCHED = "41"             # what the caller's own variable holds

# In each program the helper is a source that is not on the disk once the program is built: a line directive names one
# that never was, and a file is removed at the first stop where the language has no such directive.
C_CALLER = ('#line 10 "%(gone)s"\n'
            'static int helper(int v)\n{\n  int inside = v;\n  return inside + 1;\n}\n'
            '#line 8 "p.c"\n'
            'int main(void)\n{\n  int mine = 41;\n  int a = helper(mine);\n  return a - 42;\n}\n')
GO_CALLER = ('package main\n\nfunc main() {\n\tmine := 41\n\ta := helper(mine)\n\tprintln(a, mine)\n}\n\n'
             '//line %(gone)s:10\n'
             'func helper(v int) int {\n\tinside := v\n\treturn inside + 1\n}\n')
RUST_CALLER = ('#[path = "%(gone)s"]\nmod helper;\nfn main() {\n    let mine = 41;\n'
               '    let a = helper::helper(mine);\n    println!("{} {}", a, mine);\n}\n')
RUST_HELPER = 'pub fn helper(v: i32) -> i32 {\n    let inside = v;\n    inside + 1\n}\n'
PY_CALLER = ('import importlib.util\n'
             's = importlib.util.spec_from_file_location("helper", "%(gone)s")\n'
             'h = importlib.util.module_from_spec(s); s.loader.exec_module(h)\n'
             'mine = 41\na = h.helper(mine)\nprint(a, mine)\n')
PY_HELPER = 'def helper(v):\n    inside = v\n    return inside + 1\n'
JAVA_CALLER = ('public class p {\n    public static void main(String[] a) {\n        int mine = 41;\n'
               '        int b = Helper.helper(mine);\n        System.out.println(b + mine);\n    }\n}\n')
JAVA_HELPER = ('class Helper {\n    static int helper(int v) {\n        int inside = v;\n'
               '        return inside + 1;\n    }\n}\n')

# id: the program's file, its text, the line of the call, the helper's name, its text (None: it never was), the tools,
# the environment
DEBUGGERS = {
    "gdb": ("p.c", C_CALLER, 10, "helper.c", None, ("gcc", "gdb"), {"XWPE_GDB_INTERFACE": "cli"}),
    "gdb-mi": ("p.c", C_CALLER, 10, "helper.c", None, ("gcc", "gdb"), {"XWPE_GDB_INTERFACE": "mi"}),
    "gdb-rust": ("main.rs", RUST_CALLER, 5, "helper.rs", RUST_HELPER, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    "lldb-rust": ("main.rs", RUST_CALLER, 5, "helper.rs", RUST_HELPER, ("rustc", "lldb-dap"),
                  {"XWPE_DAP_ADAPTER": "lldb"}),
    "dlv": ("main.go", GO_CALLER, 5, "helper.go", None, ("go", "dlv"), {}),
    "pdb": ("p.py", PY_CALLER, 5, "helper.py", PY_HELPER, ("python3",), {}),
    "jdb": ("p.java", JAVA_CALLER, 4, "Helper.java", JAVA_HELPER, ("jdb",), {}),
}
WITH_A_LIBRARY = [name for name in DEBUGGERS if name != "jdb"]     # jdb names a class, never where its source was


def _text(w):
    return "\n".join(w.display())


def _at_the_call(tmp_path, debugger, folder):
    """The editor at a stop on the call of the helper, whose source lay in @folder and is not there any more."""
    filename, source, call, helper, text, tools, env = DEBUGGERS[debugger]
    require(*tools)
    home = tmp_path / "home"
    home.mkdir()
    gone = folder / helper
    folder.mkdir(exist_ok=True)
    if text:
        gone.write_text(text)
    if filename.endswith(".go"):
        (home / "go.mod").write_text("module p\n\ngo 1.21\n")
    source = source % {"gone": gone} if "%(gone)s" in source else source
    w = WpeSession(str(home), source, filename=filename, wait=1.5, cols=120, env_extra=env)
    return w, gone, call


def _stop_at_the_call(w, gone, call):
    row = _row_of_the_call(w)
    w.key(F8, delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the stop at the start"), _text(w)
    for _ in range(call):
        if w.mark_line() == row:
            break
        before = w.mark_line()
        w.key(F8, delay=0.3)
        assert wait_until(w, lambda: w.mark_line() not in (before, None), STOP_S, what="the next line"), _text(w)
    assert w.mark_line() == row, _text(w)
    if gone.exists():
        gone.unlink()


def _row_of_the_call(w):
    """The row of the source window with the call of the helper in it."""
    rows = [row for row in w.display() if row.startswith("x")]
    return 1 + next(i for i, row in enumerate(rows) if "helper(mine)" in row)


# @scenario SC-debug-05
@pytest.mark.parametrize("debugger", WITH_A_LIBRARY)
def test_a_step_into_a_library_whose_source_is_not_here_comes_back_to_his_line(tmp_path, debugger):
    """F7 on the call: no box, no window of the library, and the mark on the call or behind it."""
    w, gone, call = _at_the_call(tmp_path, debugger, tmp_path / "library")
    with w:
        row = _row_of_the_call(w)
        _stop_at_the_call(w, gone, call)
        for _ in range(2):         # the call's own line may be met once more on the way out
            w.key(F7, delay=0.8)
            assert wait_until(w, lambda: BOX_WORDS in _text(w) or "F8" in w.display()[-1], STOP_S,
                              what="the step's end"), _text(w)
            assert BOX_WORDS not in _text(w), _text(w)
            assert NOT_HERE not in _text(w), _text(w)
            if w.mark_line() == row + 1:
                break
        assert wait_until(w, lambda: w.mark_line() == row + 1, STOP_S, what="the line behind the call"), _text(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("debugger", list(DEBUGGERS))
def test_a_stop_in_a_source_of_his_that_is_gone_names_it_and_stands_on_the_caller(tmp_path, debugger):
    """F7 into a helper of his own folder whose file was removed: the row names the place, the mark stays on the
    call, the Watches read the caller's variable, and F8 comes back behind the call."""
    w, gone, call = _at_the_call(tmp_path, debugger, tmp_path / "home")
    with w:
        row = _row_of_the_call(w)
        _stop_at_the_call(w, gone, call)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("mine", delay=0.3)
        w.key("\r", delay=0.8)
        assert wait_until(w, lambda: "mine: " + WATCHED in _text(w), STOP_S, what="the caller's variable"), _text(w)
        w.key(F7, delay=0.8)
        named = re.compile(r"Stopped in %s:\d+, %s" % (re.escape(gone.name), NOT_HERE))
        assert wait_until(w, lambda: named.search(w.display()[-1]), STOP_S, what="the row that names the place"), \
            _text(w)
        assert BOX_WORDS not in _text(w), _text(w)
        assert w.mark_line() == row, _text(w)
        assert "mine: " + WATCHED in _text(w), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == row + 1 or w.mark_line() == row
                          and NOT_HERE not in w.display()[-1], STOP_S, what="the step out of the helper"), _text(w)
        assert BOX_WORDS not in _text(w), _text(w)
