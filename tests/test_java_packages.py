"""Java in packages: Run and the debugger start the class javac made, with its
package, from the folder the packages lie in, and a breakpoint is told to jdb
by the class its line belongs to."""

import os

import pytest

from host_tools import needs
from wpe_driver import CURRENT_LINE_BG, WpeSession, wait_until

pytestmark = needs("jdb", "javac")

CTRL_G = "\x07"         # debugger command prefix
RUN_IT = "\033r"        # the box's answer "Run it"
FOLDER_BOX = "Command from ./xwperc"
# what each box before a start of a folder's "-d" sets, in turn
BOXES = {"run": ("the Java compiler to", "the program to run to"),
         "debug": ("the Java compiler to", "jdb")}
CTRL_F9 = "\033[20;5~"  # Run
DOWN = "\033OB"
HOME_KEY = "\033OH"

START_S = 60            # build + debugger start, before scaling
STOP_S = 20

MAIN = ("package app;\n"
        "public class Main {\n"
        "    public static void main(String[] args) {\n"
        "        int seen = 6 * 7;\n"
        "        System.out.println(\"ans=\" + seen);\n"
        "    }\n"
        "}\n")
MAIN_BREAK = 4

CALLER = ("package app;\n"
          "import lib.Util;\n"
          "public class Main {\n"
          "    public static void main(String[] args) {\n"
          "        System.out.println(\"ans=\" + Util.sq(3));\n"
          "    }\n"
          "}\n")
UTIL = ("package lib;\n"
        "public class Util {\n"
        "    public static int sq(int v) {\n"
        "        int in_lib = v * v;\n"
        "        return in_lib;\n"
        "    }\n"
        "}\n")
UTIL_BREAK = 4


def _put(root, name, text):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def _java_options(root, options):
    """The user's own compile options for Java."""
    _put(root, ".config/xwpe/xwperc",
         "[Language/Java]\nCompiler : javac\nCompilerOptions : %s\n" % options)


def _shown(w):
    return "\n".join(w.display(drain=0.1))


def _marked(w):
    """The text of the row that carries the current-line mark, or ""."""
    rows = w.rows_with_bg(CURRENT_LINE_BG)
    return w.display()[rows[0]] if rows else ""


def _wait_marked(w, words, timeout=START_S):
    there = lambda: words in _marked(w)
    assert wait_until(w, there, timeout) or there(), \
        "no stop at %r (marked: %r):\n%s" % (words, _marked(w), _shown(w))


def _wait_shown(w, words, timeout=START_S):
    there = lambda: words in _shown(w)
    assert wait_until(w, there, timeout) or there(), \
        "%r is not shown:\n%s" % (words, _shown(w))


def _break_on(w, line):
    """A breakpoint on @line of the window on top, whose cursor is on row 1."""
    for _ in range(line - 1):
        w.key(DOWN, delay=0.05)
    w.key(CTRL_G, "b", delay=0.5)
    assert w.breakpoint_lines(), "no breakpoint mark:\n%s" % _shown(w)


def _main_session(tmp_path, where, text=MAIN):
    """An editor on app/Main.java, started in the folder of the packages or in
    the file's own."""
    _put(tmp_path, "app/Main.java", text)
    if where == "from-the-root":
        return WpeSession(str(tmp_path), text, filename="app/Main.java",
                          wait=1.5)
    return WpeSession(str(tmp_path / "app"), text, filename="Main.java",
                      env_extra={"HOME": str(tmp_path)}, wait=1.5)


WHERE = ("from-the-root", "from-its-folder")


@pytest.mark.parametrize("where", WHERE)
def test_run_starts_a_main_class_of_a_package(tmp_path, where):
    with _main_session(tmp_path, where) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "ans=42")


@pytest.mark.parametrize("where", WHERE)
def test_a_breakpoint_in_a_main_class_of_a_package_stops(tmp_path, where):
    with _main_session(tmp_path, where) as w:
        _break_on(w, MAIN_BREAK)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int seen = 6 * 7")
        w.key(CTRL_G, "r", delay=1.0)
        _wait_shown(w, "ans=42", STOP_S)


@pytest.mark.parametrize("where", WHERE)
def test_the_start_stops_in_a_main_class_of_a_package(tmp_path, where):
    with _main_session(tmp_path, where) as w:
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int seen = 6 * 7")


@pytest.mark.parametrize("where", WHERE)
@pytest.mark.parametrize("out", ("../out", "classes", "/ABS"))
def test_classes_written_to_a_folder_of_their_own_are_found(tmp_path, where,
                                                           out):
    out = out.replace("/ABS", str(tmp_path / "abs-out"))  # split at blanks
    folder = os.path.join(str(tmp_path / "app"), out)
    os.makedirs(folder)
    _java_options(tmp_path, "-g -d %s" % out)
    with _main_session(tmp_path, where) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "ans=42")
        assert os.path.exists(os.path.join(folder, "app", "Main.class"))
        _break_on(w, MAIN_BREAK)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int seen = 6 * 7")


@pytest.mark.parametrize("where", WHERE)
def test_a_class_of_another_package_is_built_run_and_stopped_in(tmp_path,
                                                               where):
    _put(tmp_path, "lib/Util.java", UTIL)
    _put(tmp_path, "app/Main.java", CALLER)
    util = str(tmp_path / "lib" / "Util.java")
    cwd, main = ((tmp_path, "app/Main.java") if where == "from-the-root"
                 else (tmp_path / "app", "Main.java"))
    with WpeSession(str(cwd), CALLER, filename=main, wait=1.5,
                    env_extra={"HOME": str(tmp_path)}) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "ans=9")
    with WpeSession(str(cwd), CALLER, filename=main, args=(util,), wait=1.5,
                    env_extra={"HOME": str(tmp_path)}) as w:
        if "int in_lib" not in _shown(w):
            w.key("\x1b1", delay=0.5)     # the file named on the command line
        _break_on(w, UTIL_BREAK)
        w.key("\x17", delay=0.8)            # close it: Main is on top
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int in_lib = v * v")


# One file with a type in every place javac names apart; each comment names
# the row that puts its breakpoint there.
TYPES = ("/* package not.this.one; */ class Types {\n"
         "    static String s = \"package nor.this; class Not { \";\n"
         "    static char c = '{', d = '\\'';\n"
         "    static String t = \"\"\"\n"
         "        class Text { \\\"\"\" \"\n"
         "        \"\"\";\n"
         "    interface Greets { int greet(int v); }\n"
         "    static class Inner {\n"
         "        static class Deep {\n"
         "            static int f(int v) {\n"
         "                return v + 10;  // deep\n"
         "            }\n"
         "        }\n"
         "        static int f(int v) {\n"
         "            return v + 20;  // inner\n"
         "        }\n"
         "    }\n"
         "    enum Kind {\n"
         "        ONE { int f(int v) {\n"
         "            return v + 30;  // constant\n"
         "        } };\n"
         "        abstract int f(int v);\n"
         "    }\n"
         "    record Pair(int a, int b) {\n"
         "        int sum() {\n"
         "            return a + b;  // record\n"
         "        }\n"
         "    }\n"
         "    public static void main(String[] args) {\n"
         "        int[] some = new int[] { 1, 2 };\n"
         "        Class<?> k = String.class;\n"
         "        Greets g = new Greets() { public int greet(int v) {\n"
         "            return v + 40;  // anonymous\n"
         "        } };\n"
         "        Greets h = v -> {\n"
         "            return v + 50;  // lambda\n"
         "        };\n"
         "        class Local { int f(int v) {\n"
         "            return v + 60;  // local\n"
         "        } }\n"
         "        int all = Inner.Deep.f(1) + Inner.f(1) + Kind.ONE.f(1);\n"
         "        all += new Pair(3, 4).sum() + g.greet(1) + h.greet(1);\n"
         "        all += new Local().f(1) + Second.f(1);\n"
         "        System.out.println(\"all=\" + all);\n"
         "    }\n"
         "}\n"
         "class Second {\n"
         "    static int f(int v) {\n"
         "        return v + 70;  // second\n"
         "    }\n"
         "}\n")
PLACES = ("deep", "inner", "constant", "record", "anonymous", "lambda",
          "local", "second")


@pytest.mark.parametrize("package", ("", "app"), ids=("no-package", "package"))
@pytest.mark.parametrize("place", PLACES)
def test_a_breakpoint_stops_in_whatever_class_of_the_file_it_is(tmp_path,
                                                               place, package):
    text = "package app; " * bool(package) + TYPES
    line = [i for i, row in enumerate(text.splitlines(), 1)
            if row.endswith("// " + place)][0]
    name = os.path.join(package, "Types.java")
    _put(tmp_path, name, text)
    with WpeSession(str(tmp_path), text, filename=name, wait=1.5, rows=50) as w:
        _break_on(w, line)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "// " + place)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_shown(w, "all=", STOP_S)


# javac reads what a lambda holds after the other arguments of its call, so
# the class of the Runnable is Lam$1 and the one written above it Lam$2.
LAMBDA = ("import java.util.function.Supplier;\n"
          "public class Lam {\n"
          "    static <T> void take(Supplier<T> s, Runnable r) {\n"
          "        s.get();\n"
          "        r.run();\n"
          "    }\n"
          "    public static void main(String[] a) {\n"
          "        take(() -> new Object() {\n"
          "            int n = 1;  // held\n"
          "            { new Thread() { public void run() {\n"
          "                n = 2;  // deeper\n"
          "            } }.run(); }\n"
          "        }, new Runnable() {\n"
          "            public void run() {\n"
          "                System.out.println(\"ru\" + \"ns\");  // beside\n"
          "            }\n"
          "        });\n"
          "    }\n"
          "}\n")
# where the classes go: the package of the file and javac's options
LAMBDA_BUILDS = {"beside-the-file": ("", "-g"), "package": ("app", "-g"),
                 "folder-of-their-own": ("app", "-g -d ../out"),
                 "own-folder-no-package": ("", "-g -d out")}


@pytest.mark.parametrize("build", LAMBDA_BUILDS)
@pytest.mark.parametrize("place", ("held", "deeper", "beside"))
def test_a_breakpoint_beside_a_lambda_that_holds_a_class_stops(tmp_path, place,
                                                               build):
    package, options = LAMBDA_BUILDS[build]
    text = "package app; " * bool(package) + LAMBDA
    line = [i for i, row in enumerate(text.splitlines(), 1)
            if row.endswith("// " + place)][0]
    _java_options(tmp_path, options)
    folder = tmp_path / package
    (tmp_path / "out").mkdir()
    _put(folder, "Lam.java", text)
    with WpeSession(str(folder), text, filename="Lam.java", wait=1.5,
                    env_extra={"HOME": str(tmp_path)}) as w:
        _break_on(w, line)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "// " + place)
        w.key(CTRL_G, "b", delay=1.0)       # the same name takes it away
        assert not w.breakpoint_lines(), _shown(w)
        assert "not set" not in _shown(w), _shown(w)


def test_a_breakpoint_in_two_files_of_one_name_stops_in_both(tmp_path):
    caller = ("public class P {\n"
              "    public static void main(String[] args) {\n"
              "        System.out.println(\"sum=\" + (a.Util.sq(1)\n"
              "            + b.Util.sq(2)));\n"
              "    }\n"
              "}\n")
    _put(tmp_path, "P.java", caller)
    for name in "ab":
        _put(tmp_path, name + "/Util.java",
             UTIL.replace("lib", name))
    with WpeSession(str(tmp_path), UTIL.replace("lib", "b"),
                    filename="b/Util.java", args=("P.java", "a/Util.java"),
                    wait=1.5) as w:
        for name in "ba":
            assert "int in_%s" % name in _shown(w), _shown(w)
            _break_on(w, UTIL_BREAK)
            w.key("\x17", delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int in_a = v * v")
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int in_b = v * v", STOP_S)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_shown(w, "sum=5", STOP_S)


def test_a_package_typed_and_not_saved_is_the_one_debugged(tmp_path):
    """The build saves the window; the class is the one of the saved text."""
    (tmp_path / "app").mkdir()
    old = MAIN.replace("package app;", "package old;")
    with WpeSession(str(tmp_path), old, filename="app/Main.java",
                    wait=1.5) as w:
        w.key(*(["\033[3~"] * len("package old;")), delay=0.05)
        w.key(*"package app;", delay=0.05)
        w.key(HOME_KEY, delay=0.2)
        _break_on(w, MAIN_BREAK)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int seen = 6 * 7")
        assert (tmp_path / "app" / "Main.java").read_text() == MAIN


@pytest.mark.parametrize("start", ("run", "debug"))
def test_a_folders_classes_folder_is_asked_about_once_and_works(tmp_path,
                                                               start):
    """The start folder's xwperc holds "-d out": asked before javac and before
    what runs its classes, once each, and after the yes it works.  The build
    runs in the file's folder, so the classes are below app/out."""
    out = tmp_path / "app" / "out"
    out.mkdir(parents=True)
    _put(tmp_path, "xwperc",
         "[Language/Java]\nCompiler : javac\nCompilerOptions : -g -d out\n")
    with _main_session(tmp_path, "from-the-root") as w:
        if start == "debug":
            _break_on(w, MAIN_BREAK)
        keys = (CTRL_F9,) if start == "run" else (CTRL_G, "r")
        arrived = (lambda: "ans=42" in _shown(w)) if start == "run" \
            else (lambda: "int seen = 6 * 7" in _marked(w))
        w.key(*keys, delay=1.0)
        boxes = []
        while True:
            assert wait_until(w, lambda: FOLDER_BOX in _shown(w) or arrived(),
                              START_S), _shown(w)
            if FOLDER_BOX not in _shown(w):
                break
            boxes.append(_shown(w))
            assert len(boxes) <= len(BOXES[start]), "\n".join(boxes)
            w.key(RUN_IT, delay=2.0)
        assert len(boxes) == len(BOXES[start]), "\n".join(boxes)
        for box, words in zip(boxes, BOXES[start]):
            assert words in box and "CompilerOptions = -g -d out" in box, box
        assert (out / "app" / "Main.class").exists()


def test_a_package_that_does_not_match_its_folder_still_runs(tmp_path):
    """javac alone would write the class beside the source, where no class
    path makes java find app.Main."""
    with WpeSession(str(tmp_path), MAIN, filename="Main.java", wait=1.5) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "ans=42")
        _break_on(w, MAIN_BREAK)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "int seen = 6 * 7")
