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
F3 = "\033OR"
F8 = "\033[19~"

ALT_1 = "\0331"
ALT_2 = "\0332"
ALT_R = "\033r"
STEPS_TO_THE_CALL = 4   # F8 from the program's first line to over the call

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


TOP = "."               # the program's own folder, as a helper's folder


def _word(folder):
    """The word a helper in @folder is told apart by."""
    return "top" if folder == TOP else folder


def _helper_text(debugger, folder):
    """The helper of @folder; a Go or Java one beside the program is of the
    program's own package."""
    text = DEBUGGERS[debugger]["helper"][1].format(_word(folder))
    if folder == TOP:
        text = text.replace("package top;", "").replace("package top",
                                                        "package main")
    return text


def _py_main(folders):
    body = "".join("import %sutil\n" % ("" if f == TOP else f + ".")
                   for f in folders)
    calls = "".join("print(%sutil.sq_%s(3))\n"
                    % ("" if f == TOP else f + ".", _word(f)) for f in folders)
    return body + calls


def _c_main(folders):
    body = "#include <stdio.h>\n"
    body += "".join('#include "%s"\n' % os.path.normpath(f + "/util.c")
                    for f in folders)
    calls = "".join('    printf("%%d\\n", sq_%s(3));\n' % _word(f)
                    for f in folders)
    return body + "int main(void) {\n" + calls + "    return 0;\n}\n"


def _go_main(folders):
    body = "package main\nimport (\n\t\"fmt\"\n"
    body += "".join('\t"m/%s"\n' % f for f in folders if f != TOP)
    calls = "".join("\tfmt.Println(%sSq(3))\n" % ("" if f == TOP else f + ".")
                    for f in folders)
    return body + ")\nfunc main() {\n" + calls + "}\n"


def _rust_main(folders):
    body = "".join('#[path = "%s"]\nmod %s;\n'
                   % (os.path.normpath(f + "/util.rs"), _word(f))
                   for f in folders)
    calls = "".join('    println!("{}", %s::sq(3));\n' % _word(f)
                    for f in folders)
    return body + "fn main() {\n" + calls + "}\n"


def _java_main(folders):
    calls = "".join("        System.out.println(%sUtil.sq(3));\n"
                    % ("" if f == TOP else f + ".") for f in folders)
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


def _session(tmp_path, debugger, folders, program=None, **size):
    """An editor with the helper of @folders[0] on top, the other helpers and
    the program opened under it, the program nearest.  @program replaces the
    program that calls the helpers; @size: the terminal's rows, when a row
    reads more of Messages than the usual ones show."""
    d = DEBUGGERS[debugger]
    main_name, main_of = d["main"]
    leaf = d["helper"][0]
    for f in folders:
        _put(tmp_path, os.path.normpath(os.path.join(f, leaf)),
             _helper_text(debugger, f))
    for name, text in d.get("extra", {}).items():
        _put(tmp_path, name, text)
    _put(tmp_path, main_name, program or main_of(folders))
    others = tuple(os.path.normpath(os.path.join(f, leaf))
                   for f in folders[1:])
    return WpeSession(str(tmp_path), _helper_text(debugger, folders[0]),
                      filename=os.path.normpath(
                          os.path.join(folders[0], leaf)),
                      args=others + (main_name,), env_extra=d["env"],
                      wait=1.5, **size)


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
                     and "IN_%s" % _word(folder)
                     in "\n".join(w.display(drain=0.1)))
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


# the marked helper lies beside the program and its namesake in a folder, and
# the other way round; the program calls the namesake first
BESIDE = {"beside-the-program": (TOP, "a"), "in-the-folder": ("a", TOP)}


@pytest.mark.parametrize("case", list(BESIDE))
@pytest.mark.parametrize("debugger", _rows())
def test_run_passes_the_namesake_and_stops_in_the_marked_file(
        tmp_path, debugger, case):
    marked, namesake = BESIDE[case]
    program = DEBUGGERS[debugger]["main"][1]((namesake, marked))
    with _session(tmp_path, debugger, (marked,), program) as w:
        _put(tmp_path, os.path.normpath(os.path.join(
            namesake, DEBUGGERS[debugger]["helper"][0])),
            _helper_text(debugger, namesake))
        _break_and_close(w)
        w.key(CTRL_G, "r", delay=1.0)
        _await_first_stop(w)
        _assert_stops_in(w, marked, STEP_S)


def _await_first_stop(w):
    """The program stands somewhere: the first stop is the one judged."""
    stands = lambda: BREAK_TEXT in _marked_text(w)
    assert wait_until(w, stands, START_S) or stands(), \
        "the run should stop:\n%s" % "\n".join(w.display())


@needs("gcc", "gdb")
@pytest.mark.parametrize("interface", ["cli", "mi"])
def test_gdb_goes_to_the_cursor_in_the_file_beside_the_program(tmp_path,
                                                               interface):
    """No breakpoint is set: Go to cursor in util.c passes a/util.c, which the
    program calls first."""
    program = _c_main(("a", TOP))
    _put(tmp_path, "a/util.c", _helper_text("gdb", "a"))
    _put(tmp_path, "util.c", _helper_text("gdb", TOP))
    _put(tmp_path, "main.c", program)
    with WpeSession(str(tmp_path), _helper_text("gdb", TOP), filename="util.c",
                    args=("main.c",), wait=1.5,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(ALT_1, delay=0.5)              # the program's window
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S), \
            "F8 started nothing:\n%s" % "\n".join(w.display())
        w.key(ALT_2, delay=0.5)
        assert "IN_top" in "\n".join(w.display()), "\n".join(w.display())
        _down(w, BREAK_LINE - 1)
        w.key(*CTRL_G_CURSOR, delay=1.0)
        _await_first_stop(w)
        _assert_stops_in(w, TOP, STEP_S)


# built as if in another place: gdb does not know the file by its whole path
BUILT_ELSEWHERE = ("#\n# xwpe - project-file: p.prj\nCMP=\tgcc\n"
                   "CMPFLAGS=\t-g -ffile-prefix-map=%s=/elsewhere\n"
                   "EXENAME=\tp\nFILES=\tmain.c pkg/util.c\n"
                   "BREAKPOINTS=\tpkg/util.c:3\n")


BOXES_OF_A_PROJECT = 3   # its compiler, its debug session, and that once built


def _allow_the_project(w):
    """Allow each command the project brings."""
    asked = lambda: "Command from p.prj" in "\n".join(w.display(drain=0.1))
    for _ in range(BOXES_OF_A_PROJECT):
        assert wait_until(w, asked, START_S) or asked(), \
            "the project's command is not asked:\n%s" % "\n".join(w.display())
        w.key(ALT_R, delay=1.0)


@needs("gcc", "gdb")
@pytest.mark.parametrize("interface", ["cli", "mi"])
def test_gdb_stops_at_a_breakpoint_in_a_program_built_elsewhere(tmp_path,
                                                                interface):
    """gdb knows pkg/util.c by the shorter name only, and the file it then
    names is not on this disk: the breakpoint stays and stops the program."""
    _put(tmp_path, "pkg/util.c", _helper_text("gdb", "pkg"))
    _put(tmp_path, "main.c", "int sq_pkg(int v);\n"
                             "int main(void) {\n    return sq_pkg(0);\n}\n")
    project = BUILT_ELSEWHERE % tmp_path
    with WpeSession(str(tmp_path), project, filename="p.prj", wait=1.5,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key("\r", delay=0.8)               # main.c of the project's files
        w.key(CTRL_G, "r", delay=1.0)
        _allow_the_project(w)
        _assert_stops_in(w, "pkg", START_S)


@needs("gcc", "gdb")
@pytest.mark.parametrize("interface", ["cli", "mi"])
def test_gdb_goes_to_the_cursor_in_a_program_built_elsewhere(tmp_path,
                                                             interface):
    """gdb does not know pkg/util.c by its whole path: it is asked once more
    by the shorter name, and the program stops on the cursor's line."""
    _put(tmp_path, "pkg/util.c", _helper_text("gdb", "pkg"))
    _put(tmp_path, "main.c", "int sq_pkg(int v);\n"
                             "int main(void) {\n    return sq_pkg(0);\n}\n")
    project = BUILT_ELSEWHERE.split("BREAKPOINTS")[0] % tmp_path
    with WpeSession(str(tmp_path), project, filename="p.prj", wait=1.5,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key("\r", delay=0.8)               # main.c of the project's files
        w.key(F8, delay=1.0)
        _allow_the_project(w)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S), \
            "F8 started nothing:\n%s" % "\n".join(w.display())
        w.key(F3, delay=1.0)
        w.key("pkg/util.c", delay=0.5)
        w.key("\r", delay=1.0)               # into the folder
        w.key("\r", delay=1.0)               # the file
        assert "IN_pkg" in "\n".join(w.display()), "\n".join(w.display())
        _down(w, BREAK_LINE - 1)
        w.key(*CTRL_G_CURSOR, delay=1.0)
        _assert_stops_in(w, "pkg", STEP_S)


# a file the program does not hold, what lies in it, and what the row says
NOT_IN_THE_PROGRAM = {
    "unknown": ("other.c", "gdb does not know the file other.c"),
    "a-namesake": ("util.c", "util.c is another file for gdb: a/util.c")}


@needs("gcc", "gdb")
@pytest.mark.parametrize("interface", ["cli", "mi"])
@pytest.mark.parametrize("case", list(NOT_IN_THE_PROGRAM))
def test_gdb_says_why_it_does_not_go_to_the_cursor(tmp_path, case, interface):
    """The file under the cursor is not in the program: it stays where it
    stands, also when a file of the same name is in it."""
    leaf, said = NOT_IN_THE_PROGRAM[case]
    _put(tmp_path, "a/util.c", _helper_text("gdb", "a"))
    _put(tmp_path, "main.c", _c_main(("a",)))
    with WpeSession(str(tmp_path), _helper_text("gdb", TOP), filename=leaf,
                    args=("main.c",), wait=1.5,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(ALT_1, delay=0.5)              # the program's window
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S), \
            "F8 started nothing:\n%s" % "\n".join(w.display())
        stands = _marked_text(w)
        w.key(ALT_2, delay=0.5)
        _down(w, BREAK_LINE - 1)
        w.key(*CTRL_G_CURSOR, delay=0.5)
        told = lambda: said in w.display(drain=0.1)[-1]
        assert wait_until(w, told, STEP_S) or told(), \
            "the reason is not said:\n%s" % "\n".join(w.display())
        w.key(ALT_1, delay=0.5)
        assert _marked_text(w) == stands, "\n".join(w.display())


@needs("gcc", "gdb")
@pytest.mark.parametrize("interface", ["cli", "mi"])
def test_a_projects_breakpoint_stops_in_a_program_built_elsewhere(tmp_path,
                                                                  interface):
    """The project is opened with a breakpoint in a file that has no window,
    and its program names its sources from a folder that is not there."""
    _put(tmp_path, "pkg/util.c", _helper_text("gdb", "pkg"))
    _put(tmp_path, "main.c", "int sq_pkg(int v);\n"
                             "int main(void) {\n    return sq_pkg(0);\n}\n")
    with WpeSession(str(tmp_path), BUILT_ELSEWHERE % tmp_path,
                    filename="p.prj", wait=1.5,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key("\r", delay=0.8)               # main.c of the project's files
        w.key(CTRL_G, "r", delay=1.0)
        _allow_the_project(w)
        _await_first_stop(w)
        _assert_stops_in(w, "pkg", STEP_S)


@pytest.mark.parametrize("debugger", _rows())
def test_a_window_closed_at_a_stop_opens_again_at_its_breakpoint(tmp_path,
                                                                 debugger):
    """The helper's window is closed while the program stands, at its start or
    in the first of two calls, as the debugger's first F8 has it."""
    once = DEBUGGERS[debugger]["main"][1](("pkg",))
    twice = "".join(line * (1 + ("(3)" in line))
                    for line in once.splitlines(True))
    with _session(tmp_path, debugger, ("pkg",), twice) as w:
        for _ in range(BREAK_LINE - 1):
            w.key(DOWN, delay=0.1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(ALT_1, delay=0.5)              # the program's window
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S), \
            "F8 started nothing:\n%s" % "\n".join(w.display())
        w.key(ALT_2, delay=0.5)
        assert "IN_pkg" in "\n".join(w.display()), "\n".join(w.display())
        w.key(CTRL_W, delay=0.8)
        assert "IN_pkg" not in "\n".join(w.display()), "\n".join(w.display())
        w.key(CTRL_G, "r", delay=1.0)
        _assert_stops_in(w, "pkg", START_S)


@pytest.mark.parametrize("debugger", _rows())
def test_f8_over_the_call_stops_in_the_closed_file(tmp_path, debugger):
    """F8 from the program's start to the call, and over it."""
    with _session(tmp_path, debugger, ("pkg",)) as w:
        _break_and_close(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S), \
            "F8 started nothing:\n%s" % "\n".join(w.display())
        for _ in range(STEPS_TO_THE_CALL):
            if BREAK_TEXT in _marked_text(w):
                break
            before = _marked_text(w)
            w.key(F8, delay=1.0)
            moved = lambda: _marked_text(w) not in ("", before)
            assert wait_until(w, moved, STEP_S) or moved(), \
                "F8 did not move the mark:\n%s" % "\n".join(w.display())
        _assert_stops_in(w, "pkg", STEP_S)


@needs("python3")
def test_pdb_runs_past_line_1_marked_in_a_namesake(tmp_path):
    """The mark is on line 1 of pkg/main.py; main.py, the script, has none."""
    _put(tmp_path, "main.py", "word = 'ran-' + 'on'\nprint(word)\n")
    (tmp_path / "pkg").mkdir()
    with WpeSession(str(tmp_path), "a = 1\nprint(a)\n",
                    filename="pkg/main.py", args=("main.py",),
                    wait=1.5) as w:
        w.key(CTRL_G, "b", delay=0.5)
        assert w.breakpoint_lines(), "no breakpoint mark"
        w.key(CTRL_W, delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        ran = lambda: "ran-on" in "\n".join(w.display(drain=0.1))
        assert wait_until(w, ran, START_S) or ran(), \
            "the script should run on:\n%s" % "\n".join(w.display())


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
    with _session(tmp_path, debugger, ("pkg",), ALONE[debugger], rows=50) as w:
        _break_and_close(w)
        os.remove(tmp_path / "pkg" / leaf)
        w.key(CTRL_G, "r", delay=1.0)
        wanted = "pkg/%s:%d" % (leaf, BREAK_LINE)
        named = lambda: wanted in "\n".join(w.display(drain=0.1))
        assert wait_until(w, named, START_S) or named(), \
            "nothing names %s:\n%s" % (wanted, "\n".join(w.display()))


# ---- Algol 68: a68g is told a line and names no file at a stop ------------

A68_MAIN = ("BEGIN\n"
            "  PR read \"util.a68\" PR\n"
            "  INT a := 1;\n"
            "  INT b := twice (a);\n"
            "  print ((\"b is \", whole (b, 0), new line))\n"
            "END\n")
A68_UTIL = ("PROC twice = (INT n) INT:\n"
            "BEGIN\n"
            "  INT r := n * 2;\n"
            "  r\n"
            "END;\n")
A68_SAME_LINE = "  print (new line);\n"
A68_MAIN_SAME_LINE = A68_MAIN.replace("  INT a := 1;\n",
                                      A68_SAME_LINE).replace("(a)", "(1)")
A68_UTIL_SAME_LINE = A68_UTIL.replace("  INT r := n * 2;\n  r\n",
                                      A68_SAME_LINE + "  n * 2\n")
A68_CALL = "INT b := twice"
F7 = "\033[18~"
CTRL_G_CURSOR = (CTRL_G, "u")


def _a68_session(tmp_path, util=A68_UTIL, main=A68_MAIN):
    """The file main.a68 reads on top, main.a68 under it."""
    _put(tmp_path, "main.a68", main)
    return WpeSession(str(tmp_path), util, filename="util.a68",
                      args=("main.a68",), wait=1.5)


def _marks(w, text, timeout, title=None):
    """The mark comes to a line that holds @text, in the window @title."""
    there = lambda: (text in _marked_text(w)
                     and (title is None or
                          title in "\n".join(w.display(drain=0.1))))
    assert wait_until(w, there, timeout) or there(), \
        "no stop on %r (marked: %r):\n%s" \
        % (text, _marked_text(w), "\n".join(w.display()))


def _down(w, lines):
    for _ in range(lines):
        w.key(DOWN, delay=0.1)


@needs("a68g")
def test_a68g_passes_the_same_line_of_the_program(tmp_path):
    """util.a68:3 is marked: the run passes main.a68:3 and stops there, and
    the next continue runs to the end."""
    with _a68_session(tmp_path) as w:
        _break_and_close(w)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, "INT r := n * 2", START_S, "util.a68")
        w.key(CTRL_G, "r", delay=1.0)
        ended = lambda: "Program exited" in "\n".join(w.display(drain=0.1))
        assert wait_until(w, ended, STEP_S) or ended(), \
            "the program should end:\n%s" % "\n".join(w.display())


@needs("a68g")
def test_a68g_passes_the_same_line_of_the_file_it_reads(tmp_path):
    """main.a68:3 is marked: it stops there and not on util.a68:3 after it."""
    with _a68_session(tmp_path) as w:
        w.key(CTRL_W, delay=0.8)
        _down(w, BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, "INT a := 1", START_S)
        w.key(CTRL_G, "r", delay=1.0)
        ended = lambda: "Program exited" in "\n".join(w.display(drain=0.1))
        assert wait_until(w, ended, STEP_S) or ended(), \
            "the program should end:\n%s" % "\n".join(w.display())


@needs("a68g")
def test_a68g_shows_the_marked_file_when_two_lines_read_the_same(tmp_path):
    """Line 3 is the same text in both files: the stop shows the marked one,
    and no mark is run past."""
    with _a68_session(tmp_path, A68_UTIL_SAME_LINE,
                      A68_MAIN_SAME_LINE) as w:
        _break_and_close(w)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, "print (new line)", START_S, "PROC twice")


@needs("a68g")
def test_a68g_shows_the_programs_own_numbered_lines(tmp_path):
    """A line the program prints that begins with a number is its text, not a
    place a68g stopped at: it is in Messages."""
    main = A68_MAIN.replace("(\"b is \"", "(\"3 apples\", new line, \"b is \"")
    with _a68_session(tmp_path, A68_UTIL, main) as w:
        _break_and_close(w)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, "INT r := n * 2", START_S)
        w.key(CTRL_G, "r", delay=1.0)
        said = lambda: "3 apples" in "\n".join(
            row for row in w.display(drain=0.1) if "new line" not in row)
        assert wait_until(w, said, STEP_S) or said(), \
            "the program's line is lost:\n%s" % "\n".join(w.display())


@needs("a68g")
def test_a68g_f7_into_a_file_it_reads_shows_that_file(tmp_path):
    """No mark in util.a68: F7 on the call shows util.a68 all the same."""
    with _a68_session(tmp_path) as w:
        w.key(CTRL_W, delay=0.8)
        _down(w, BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, A68_CALL, START_S)
        w.key(F7, delay=0.5)       # to twice (a), a unit of the same line
        w.key(F7, delay=0.5)
        _marks(w, "INT r := n * 2", STEP_S, "PROC twice")


@needs("a68g")
@pytest.mark.parametrize("key", ["f8", "finish"])
def test_a68g_a_step_passes_the_same_line_inside_the_call(tmp_path, key):
    """main.a68:4 is marked, and util.a68:4 is not: F8 on the call in
    main.a68:4 passes it, and Finish from util.a68:3 too.  Both end on
    main.a68:5."""
    with _a68_session(tmp_path) as w:
        if key == "finish":
            _down(w, BREAK_LINE - 1)
            w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_W, delay=0.8)
        _down(w, 3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, A68_CALL, START_S)
        if key == "finish":
            w.key(CTRL_G, "r", delay=1.0)
            _marks(w, "INT r := n * 2", STEP_S, "PROC twice")
            w.key(CTRL_G, "f", delay=0.5)
        else:
            w.key(F8, delay=0.5)
        _marks(w, "b is", STEP_S)


@needs("a68g")
def test_a68g_go_to_cursor_passes_the_same_line_of_the_program(tmp_path):
    """At the stop in main.a68:3, Go to cursor on main.a68:5 passes
    util.a68:5, which runs before it."""
    main = A68_MAIN.replace("  INT b := twice (a);\n",
                            "  INT b := twice (a);\n  INT c := b;\n"
                            ).replace("whole (b", "whole (c")
    util = A68_UTIL.replace("  r\n", "  INT s := r;\n  s\n")
    with _a68_session(tmp_path, util, main) as w:
        w.key(CTRL_W, delay=0.8)
        _down(w, BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, "INT a := 1", START_S)
        _down(w, 2)
        w.key(*CTRL_G_CURSOR, delay=1.0)
        _marks(w, "INT c := b", STEP_S)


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
