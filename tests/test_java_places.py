"""Java programs laid out as users lay them out: where their classes are looked
for and written, what the program sees as its folder, and the files whose main
has no class around it."""

import os
import re

import pytest

import gui_owner
from host_tools import needs
from test_java_packages import (CTRL_F9, CTRL_G, FOLDER_BOX, RUN_IT, STOP_S, _break_on,
                                _java_options, _put, _shown, _wait_marked,
                                _wait_shown)
from wpe_driver import WpeSession

pytestmark = needs("jdb", "javac")

LOOSE_MAIN_SINCE = 25       # the first Java with a main outside a class


JAVAC_S = 60                # one javac, scaled by the owner


def _javac_version():
    said = gui_owner.run_tool(["javac", "-version"], JAVAC_S)
    found = re.search(r"\d+", said.stdout.decode())    # "javac 25.0.1", "javac 27-ea"
    return int(found.group()) if found else 0


def _tree(root):
    """The files below @root, without the editor's own."""
    found = set()
    for top, folders, names in os.walk(str(root)):
        folders[:] = [name for name in folders if not name.startswith(".")]
        found.update(os.path.relpath(os.path.join(top, name), str(root))
                     for name in names if not name.startswith("."))
    return found


HERE = ("package %s;\n"
        "public class Main {\n"
        "    public static void main(String[] args) {\n"
        "        String at = System.getProperty(\"user.dir\");\n"
        "        System.out.println(at.endsWith(\"%s\") ? \"in-its-folder\" : at);\n"
        "    }\n"
        "}\n")


@pytest.mark.parametrize("start", ("run", "debug"))
@pytest.mark.parametrize("package", ("app", "com.big.app"))
def test_a_packaged_program_works_in_the_folder_of_its_file(tmp_path, package,
                                                            start):
    """As a program without a package does; and the one new file is the class
    beside its source."""
    folder = package.replace(".", "/")
    text = HERE % (package, folder)
    _put(tmp_path, folder + "/Main.java", text)
    with WpeSession(str(tmp_path), text, filename=folder + "/Main.java",
                    wait=1.5) as w:
        if start == "run":
            w.key(CTRL_F9, delay=1.0)
        else:
            _break_on(w, 5)
            w.key(CTRL_G, "r", delay=1.0)
            _wait_marked(w, "System.out.println(at")
            w.key(CTRL_G, "r", delay=1.0)
        _wait_shown(w, "in-its-folder")
    made = {name for name in _tree(tmp_path) if not name.endswith(".log")}
    assert made == {folder + "/Main.java", folder + "/Main.class"}, made


LIBRARY = "package ext; public class Ext { public static int one() { return 1; } }\n"
USER = ("package app;\n"
        "public class Main {\n"
        "    public static void main(String[] args) {\n"
        "        System.out.println(\"both=\" + (ext.Ext.one() + lib.Two.two()));\n"
        "    }\n"
        "}\n")
TWO = "package lib; public class Two { public static int two() { return 2; } }\n"


def _library(tmp_path):
    """A compiled class in vendor/, which is not beside the packages."""
    _put(tmp_path, "vendor-src/Ext.java", LIBRARY)
    vendor = tmp_path / "src" / "app" / "vendor"
    vendor.mkdir(parents=True)
    gui_owner.run_tool(["javac", "-d", str(vendor),
                        str(tmp_path / "vendor-src" / "Ext.java")], JAVAC_S,
                       check=True)
    return vendor


@pytest.mark.parametrize("told", ("-cp", "--class-path", "CLASSPATH"))
def test_a_library_and_a_second_package_are_both_found(tmp_path, told):
    """The class path the user gives, relative or from his shell, adds his
    library; the folder of the packages is still found."""
    vendor = _library(tmp_path)
    env = {"HOME": str(tmp_path)}
    if told == "CLASSPATH":
        env["CLASSPATH"] = str(vendor)
    else:
        blanks = "  " if told == "-cp" else " "
        _java_options(tmp_path, blanks.join(("-g", told, "vendor")))
    _put(tmp_path, "src/lib/Two.java", TWO)
    _put(tmp_path, "src/app/Main.java", USER)
    with WpeSession(str(tmp_path / "src"), USER, filename="app/Main.java",
                    env_extra=env, wait=1.5) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "both=3")
        _break_on(w, 4)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "System.out.println(\"both=")


def test_two_blanks_in_a_folders_options_build_what_the_box_shows(tmp_path):
    text = HERE % ("app", "app")
    _put(tmp_path, "app/Main.java", text)
    _put(tmp_path, "app/xwperc", "[Language/Java]\nCompilerOptions : -g  -Xlint:all\n")
    with WpeSession(str(tmp_path / "app"), text, filename="Main.java",
                    env_extra={"HOME": str(tmp_path)}, wait=1.5) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, FOLDER_BOX)
        w.key(RUN_IT, delay=1.0)
        _wait_shown(w, "in-its-folder")


def test_of_two_mains_the_one_in_the_window_starts(tmp_path):
    text = "package %s;\nclass Main {\n    public static void main(String[] a) {\n" \
           "        System.out.println(\"of \" + Main.class);\n    }\n}\n"
    for package in ("one", "two"):
        _put(tmp_path, package + "/Main.java", text % package)
    with WpeSession(str(tmp_path), text % "two", filename="two/Main.java",
                    args=("one/Main.java",), wait=1.5) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "of class two.Main")
        w.key("\x1b1", delay=0.5)
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "of class one.Main")


def test_an_executable_the_user_names_is_the_class_that_runs(tmp_path):
    other = ("package app;\n"
             "public class Other {\n"
             "    public static void main(String[] args) {\n"
             "        System.out.println(\"other \" + Main.class);\n"
             "    }\n"
             "}\n")
    main = HERE % ("app", "app")
    _put(tmp_path, "app/Other.java", other)
    _put(tmp_path, "app/Main.java", main.replace("at.endsWith", "Other.class != null && at.endsWith"))
    _put(tmp_path, ".config/xwpe/xwperc",
         "[Language/Java]\nCompiler : javac\nCompilerOptions : -g\n"
         "Executable : app.Other\n")
    with WpeSession(str(tmp_path / "app"),
                    (tmp_path / "app" / "Main.java").read_text(),
                    filename="Main.java", env_extra={"HOME": str(tmp_path)},
                    wait=1.5) as w:
        w.key(CTRL_F9, delay=1.0)
        _wait_shown(w, "other class app.Main")


LOOSE = ("void main() {\n"
         "    IO.println(\"sum=\" + (new In().f() + g.get()));\n"
         "    int last = 7;  // main\n"
         "}\n"
         "static class In {\n"
         "    int f() {\n"
         "        return 3;  // nested\n"
         "    }\n"
         "}\n"
         "java.util.function.Supplier<Integer> g = new java.util.function.Supplier<>() {\n"
         "    public Integer get() {\n"
         "        return 4;  // anonymous\n"
         "    }\n"
         "};\n")


@pytest.mark.skipif(_javac_version() < LOOSE_MAIN_SINCE,
                    reason="this javac needs a class around main")
@pytest.mark.parametrize("place", ("main", "nested", "anonymous"))
def test_a_main_without_a_class_around_it_stops_everywhere(tmp_path, place):
    line = [i for i, row in enumerate(LOOSE.splitlines(), 1)
            if row.endswith("// " + place)][0]
    with WpeSession(str(tmp_path), LOOSE, filename="Loose.java", wait=1.5) as w:
        _break_on(w, line)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "// " + place)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_shown(w, "sum=7", STOP_S)


def test_a_class_named_with_accents_stops(tmp_path):
    text = ("package añb;\n"
            "public class Ñandú {\n"
            "    public static void main(String[] args) {\n"
            "        System.out.println(\"ran\");\n"
            "    }\n"
            "}\n")
    _put(tmp_path, "añb/Ñandú.java", text)
    with WpeSession(str(tmp_path), text, filename="añb/Ñandú.java", wait=1.5) as w:
        _break_on(w, 4)
        w.key(CTRL_G, "r", delay=1.0)
        _wait_marked(w, "System.out.println(\"ran")
        assert "not set" not in _shown(w), _shown(w)
