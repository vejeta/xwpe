"""A breakpoint in a file of a subfolder whose window the user closed before
the session started: the next run stops on it, in that very file, with every
debugger.  Two files of one name in two folders keep their own breakpoint."""

import os

import pytest

from host_tools import needs
from wpe_driver import CURRENT_LINE_BG, WpeSession, wait_until

BREAK_TEXT = "v * v"    # what line BREAK_LINE of every helper holds

CTRL_G = "\x07"         # debugger command prefix
CTRL_W = "\x17"         # close the window on top
DOWN = "\033OB"
F8 = "\033[19~"

BREAK_LINE = 3
START_S = 60            # build + debugger start, before scaling
STEP_S = 10

# Each helper says in its first line which folder it lies in.
PY_HELPER = ("# IN_{0}\n"
             "def sq_{0}(v):\n"
             "    w = v * v\n"
             "    return w\n")
C_HELPER = ("/* IN_{0} */\n"
            "int sq_{0}(int v) {{\n"
            "    int w = v * v;\n"
            "    return w;\n"
            "}}\n")
GO_HELPER = ("// IN_{0}\n"
             "package {0}\n"
             "func Sq(v int) int {{ w := v * v\n"
             "\treturn w\n"
             "}}\n")
RUST_HELPER = ("// IN_{0}\n"
               "pub fn sq(v: i32) -> i32 {{\n"
               "    let w = v * v;\n"
               "    w\n"
               "}}\n")
JAVA_HELPER = ("package {0};  // IN_{0}\n"
               "public class Util {{\n"
               "    public static int sq(int v) {{ int w = v * v;\n"
               "        return w;\n"
               "    }}\n"
               "}}\n")


def _py_main(folders):
    body = "".join("import %s.util\n" % f for f in folders)
    calls = "".join("print(%s.util.sq_%s(3))\n" % (f, f) for f in folders)
    return body + calls


def _c_main(folders):
    body = "#include <stdio.h>\n"
    body += "".join('#include "%s/util.c"\n' % f for f in folders)
    calls = "".join('    printf("%%d\\n", sq_%s(3));\n' % f for f in folders)
    return body + "int main(void) {\n" + calls + "    return 0;\n}\n"


def _go_main(folders):
    body = "package main\nimport (\n\t\"fmt\"\n"
    body += "".join('\t"m/%s"\n' % f for f in folders)
    calls = "".join("\tfmt.Println(%s.Sq(3))\n" % f for f in folders)
    return body + ")\nfunc main() {\n" + calls + "}\n"


def _rust_main(folders):
    body = "".join('#[path = "%s/util.rs"]\nmod %s;\n' % (f, f)
                   for f in folders)
    calls = "".join('    println!("{}", %s::sq(3));\n' % f for f in folders)
    return body + "fn main() {\n" + calls + "}\n"


def _java_main(folders):
    calls = "".join("        System.out.println(%s.Util.sq(3));\n" % f
                    for f in folders)
    return ("public class P {\n"
            "    public static void main(String[] args) {\n"
            + calls + "    }\n}\n")


DEBUGGERS = {
    "pdb": {"main": ("main.py", _py_main), "helper": ("util.py", PY_HELPER),
            "need": ("python3",), "env": {}},
    "gdb": {"main": ("main.c", _c_main), "helper": ("util.c", C_HELPER),
            "need": ("gdb", "gcc"), "env": {}},
    "dlv": {"main": ("main.go", _go_main), "helper": ("util.go", GO_HELPER),
            "need": ("dlv", "go"), "env": {},
            "extra": {"go.mod": "module m\n\ngo 1.22\n"}},
    "lldb-dap": {"main": ("main.rs", _rust_main),
                 "helper": ("util.rs", RUST_HELPER),
                 "need": ("rustc", "lldb-dap"),
                 "env": {"XWPE_DAP_ADAPTER": "lldb"}},
    "gdb-dap": {"main": ("main.rs", _rust_main),
                "helper": ("util.rs", RUST_HELPER),
                "need": ("rustc", "gdb"),
                "env": {"XWPE_DAP_ADAPTER": "gdb"}},
    "jdb": {"main": ("P.java", _java_main),
            "helper": ("Util.java", JAVA_HELPER),
            "need": ("jdb", "javac"), "env": {}},
}


def _rows():
    """Each debugger as a row that skips where its tools are missing."""
    return [pytest.param(name, marks=needs(*d["need"]), id=name)
            for name, d in DEBUGGERS.items()]


def _put(root, name, text):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def _session(tmp_path, debugger, folders, program=None):
    """An editor with the helper of @folders[0] on top, the other helpers and
    the program opened under it, the program nearest.  @program replaces the
    program that calls the helpers."""
    d = DEBUGGERS[debugger]
    main_name, main_of = d["main"]
    leaf, helper = d["helper"]
    for f in folders:
        _put(tmp_path, os.path.join(f, leaf), helper.format(f))
    for name, text in d.get("extra", {}).items():
        _put(tmp_path, name, text)
    _put(tmp_path, main_name, program or main_of(folders))
    others = tuple(os.path.join(f, leaf) for f in folders[1:])
    return WpeSession(str(tmp_path), helper.format(folders[0]),
                      filename=os.path.join(folders[0], leaf),
                      args=others + (main_name,), env_extra=d["env"],
                      wait=1.5)


def _break_and_close(w):
    """A breakpoint on BREAK_LINE of the window on top, then close it."""
    for _ in range(BREAK_LINE - 1):
        w.key(DOWN, delay=0.1)
    w.key(CTRL_G, "b", delay=0.5)
    assert w.breakpoint_lines(), "no breakpoint mark:\n%s" % w.display()
    w.key(CTRL_W, delay=0.8)


def _assert_stops_in(w, folder, timeout):
    """The mark is on BREAK_LINE of the helper that lies in @folder."""
    there = lambda: (BREAK_TEXT in _marked_text(w)
                     and "IN_%s" % folder in "\n".join(w.display(drain=0.1)))
    assert wait_until(w, there, timeout) or there(), \
        "no stop on line %d of %s's helper (marked: %r):\n%s" \
        % (BREAK_LINE, folder, _marked_text(w), "\n".join(w.display()))


def _marked_text(w):
    """The text of the row that carries the current-line mark, or ""."""
    rows = w.rows_with_bg(CURRENT_LINE_BG)
    return w.display()[rows[0]] if rows else ""


# one folder of his own; then two files of one name, the closed one first
# and second among those the program calls
CASES = {"subfolder": (("pkg",), "pkg"),
         "first-of-two": (("a", "b"), "a"),
         "second-of-two": (("b", "a"), "b")}


@pytest.mark.parametrize("case", list(CASES))
@pytest.mark.parametrize("debugger", _rows())
def test_run_stops_in_the_file_whose_window_was_closed(tmp_path, debugger,
                                                       case):
    folders, marked = CASES[case]
    with _session(tmp_path, debugger, folders) as w:
        _break_and_close(w)
        w.key(CTRL_G, "r", delay=1.0)
        _assert_stops_in(w, marked, START_S)


# a program that needs none of the helpers, for the rows about a gone file
ALONE = {"pdb": "print(1)\n",
         "gdb": "int main(void) {\n    return 0;\n}\n",
         "dlv": "package main\nfunc main() {\n}\n",
         "lldb-dap": "fn main() {\n}\n",
         "gdb-dap": "fn main() {\n}\n",
         "jdb": _java_main(())}


@pytest.mark.parametrize("debugger", _rows())
def test_a_breakpoint_whose_file_is_gone_is_named_at_the_start(tmp_path,
                                                              debugger):
    leaf = DEBUGGERS[debugger]["helper"][0]
    with _session(tmp_path, debugger, ("pkg",), ALONE[debugger]) as w:
        _break_and_close(w)
        os.remove(tmp_path / "pkg" / leaf)
        w.key(CTRL_G, "r", delay=1.0)
        wanted = "pkg/%s:%d" % (leaf, BREAK_LINE)
        named = lambda: wanted in "\n".join(w.display(drain=0.1))
        assert wait_until(w, named, START_S) or named(), \
            "nothing names %s:\n%s" % (wanted, "\n".join(w.display()))


@needs("python3")
def test_pdb_f8_over_the_call_stops_in_the_closed_file(tmp_path):
    with _session(tmp_path, "pdb", ("pkg",)) as w:
        _break_and_close(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S), \
            "F8 started nothing:\n%s" % w.display()
        w.key(F8, delay=1.0)
        second = lambda: "sq_pkg(3)" in _marked_text(w)
        assert wait_until(w, second, STEP_S) or second(), \
            "F8 should reach the call:\n%s" % "\n".join(w.display())
        w.key(F8, delay=1.0)
        _assert_stops_in(w, "pkg", STEP_S)
