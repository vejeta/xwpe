"""One rule names the program a build makes from a source or a project.

F9's link, Alt-C's compile, Ctrl-F9's Run and a project's link used to work
the name out each by its own rule: the last dot or the first, Exedir or not,
the user's EXENAME or the path it had been turned into.  Now the owner
(we_progname.c) works it out once, and every command names the same file.

A stand-in `gcc` (written here, first on PATH) logs its words and writes its
-o target: an empty file for an object, a script that logs the word it was
started as for anything else.  So the log says, per row, which file F9
compiled and linked and which file Ctrl-F9 started.  Rows compare the FILE
named, resolved from the build folder, except where the row is about the word
itself (04, 06b).

The debugger's side of the same rule (the program it loads, the Rust debug
binary) is the debugger pass's rows, not these.

Run: WPE_BIN=$PWD/wpe pytest tests/test_program_name.py (and wpe-asan).
"""
import os
import re
import shutil
import time

import pytest
import procinfo
from host_tools import needs
import deep_folder
from test_start_question_low import _read as box_rows_joined
from wpe_driver import (ALT, COMPILER_LINE_TAIL, WpeSession, cols_for,
                        wait_until)

SESSION_COLS = 140      # the width these rows have always had; wider for a long path

F9 = "\033[20~"             # Make: compile and link
CTRL_F9 = "\033[20;5~"      # Run
ENTER = "\r"
ALT_S = "\033s"
BOX = "Command from p.prj"  # the box a folder's Project key puts before F9

SANITIZER = "AddressSanitizer"
ASAN_ENV = {"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1"}
SEED = "int main(void){return 0;}\n"
BUILD_WAIT = 30             # seconds a small build and run has to finish in
STEM_BYTES = 250            # a stem that fits with ".c" in a 255 byte name

needs_sh = needs("sh")

# The stand-in compiler.  It never compiles: the name it was given is the
# whole observation.
STAND_IN_GCC = """#!/bin/sh
echo "gcc $*" >> "$STANDIN_LOG"
out=
prev=
for a in "$@"; do
  if [ "$prev" = -o ]; then out=$a; fi
  prev=$a
done
case "$out" in
  "") ;;
  *.o) : > "$out" ;;
  *) printf '#!/bin/sh\\necho "run [$0]" >> "%s"\\n' "$STANDIN_LOG" > "$out" && chmod +x "$out" ;;
esac
exit 0
"""


# The stand-in archiver: -cr makes the library anew, -r adds a member.  It
# logs the call and whether the library held evil.o when it was called.
STAND_IN_AR = """#!/bin/sh
lib=$2
had=0
if [ -f "$lib" ] && grep -q evil.o "$lib"; then had=1; fi
echo "ar $* had-evil=$had" >> "$STANDIN_LOG"
case "$1" in
  -cr) : > "$lib"; echo "$3" >> "$lib" ;;
  *) echo "$3" >> "$lib" ;;
esac
exit 0
"""


class Build:
    """A start folder with a stand-in gcc, its log and a HOME of its own."""

    def __init__(self, tmp_path):
        self.tmp = tmp_path
        self.ws = tmp_path / "ws"
        self.home = tmp_path / "home"
        self.bin = tmp_path / "bin"
        self.log = tmp_path / "standin.log"
        for d in (self.ws, self.home, self.bin):
            d.mkdir(exist_ok=True)
        gcc = self.bin / "gcc"
        gcc.write_text(STAND_IN_GCC)
        gcc.chmod(0o755)
        self.log.write_text("")

    def own_config(self, text):
        cfg = self.home / ".config" / "xwpe"
        cfg.mkdir(parents=True, exist_ok=True)
        (cfg / "xwperc").write_text(text)

    def session(self, filename="t.c", seed=SEED, env=None, workdir=None):
        extra = dict(ASAN_ENV)
        extra.update({"HOME": str(self.home), "STANDIN_LOG": str(self.log),
                      "PATH": "%s:%s" % (self.bin, os.environ["PATH"])})
        if env:
            extra.update(env)
        folder = str(workdir or self.ws)
        width = cols_for(os.path.join(folder, filename), tail=COMPILER_LINE_TAIL,
                         at_least=SESSION_COLS)
        return WpeSession(folder, seed, filename=filename, wait=2.0,
                          cols=width, rows=40, env_extra=extra)

    def stand_in_archiver(self):
        """A stand-in ar and ranlib: they log, and ar keeps the library as a
        list of its members, noting what the library held before it ran."""
        ar = self.bin / "ar"
        ar.write_text(STAND_IN_AR)
        ar.chmod(0o755)
        ranlib = self.bin / "ranlib"
        ranlib.write_text('#!/bin/sh\necho "ranlib $*" >> "$STANDIN_LOG"\nexit 0\n')
        ranlib.chmod(0o755)

    def lines(self):
        return [l for l in self.log.read_text().splitlines() if l]

    def compiles(self):
        """The -o target of each compile (-c) the stand-in saw."""
        return [_target(l) for l in self.lines() if l.startswith("gcc ") and " -c " in l]

    def links(self):
        """The -o target of each link the stand-in saw."""
        return [_target(l) for l in self.lines()
                if l.startswith("gcc ") and " -c " not in l and " -o " in l]

    def runs(self):
        """The word each program the stand-in wrote was started as."""
        return [l[len("run ["):-1] for l in self.lines() if l.startswith("run [")]


def _target(line):
    words = line.split()
    return words[words.index("-o") + 1]


def _text(s):
    return "\n".join(r.rstrip() for r in s.display() if r.strip())


def _intact(s, what):
    assert s.alive(), "the editor died: %s\n%s" % (what, _text(s))
    assert SANITIZER not in bytes(s.raw).decode("utf-8", "replace"), \
        "sanitizer report: %s" % what


def _until(s, predicate, timeout=BUILD_WAIT):
    """Let the editor work until @predicate holds, or the time is up."""
    return wait_until(s, predicate, timeout)


def _same_file(folder, one, other):
    """Do two words name one file, as the build folder resolves them?"""
    return os.path.realpath(os.path.join(str(folder), one)) == \
        os.path.realpath(os.path.join(str(folder), other))


def _variable(prj, name):
    with open(prj) as fh:
        for line in fh:
            if line.startswith(name + "="):
                return line.rstrip("\n").split("\t", 1)[1].strip()
    return None


def _project(build, exename, exedir=None, files="t.c ", library=None):
    """A project of @files (t.c), opened by a start folder's xwperc; EXENAME
    unless None, LIBNAME when @library is given.  The folder's xwperc sets
    Exedir too when @exedir is given: a start folder's [Programming] section
    is what a project build reads."""
    lines = "#\n# xwpe - project-file: p.prj\nCMP=\tgcc\nCMPFLAGS=\t-g\nLDFLAGS=\t\n"
    if exename is not None:
        lines += "EXENAME=\t%s\n" % exename
    if library is not None:
        lines += "LIBNAME=\t%s\n" % library
    prj = build.ws / "p.prj"
    prj.write_text(lines + "CMPSWTCH=\tgnu\n\nFILES=\t%s\n" % files)
    rc = "[Programming]\nProject : p.prj\n"
    if exedir is not None:
        rc += "Exedir : %s\n" % exedir
    (build.ws / "xwperc").write_text(rc)
    return prj


def _answer_the_project_box(s):
    """Run it, when the folder's Project key put its question up."""
    if BOX in _text(s):
        s.key(ENTER, delay=1.5)


def _f9_project(s):
    s.key(F9, delay=2.0)
    _answer_the_project_box(s)


def _ctrl_f9_project(s):
    s.key(CTRL_F9, delay=2.0)
    _answer_the_project_box(s)


# @scenario SC-program-name-31p
@needs_sh
def test_a_projects_use_mine_builds_with_his_own_c_line(tmp_path):
    """His own xwperc sets C's options to -O2, the project says -g: F9 asks
    about the project's line, and Use mine compiles with -O2 and never -g
    (the copy of his entry the project build keeps until the next plan)."""
    build = Build(tmp_path)
    build.own_config("[Language/C]\nCompilerOptions : -O2\n")
    _project(build, "p")
    with build.session() as s:
        s.key(F9, delay=2.0)
        asked = _until(s, lambda: BOX in _text(s), 15)
        s.key("\033u", delay=2.0)
        linked = _until(s, lambda: build.links(), 25)
        _intact(s, "Use mine on a project's line")
    assert linked, "the build never linked:\n%s" % build.lines()
    assert asked, build.lines()
    gcc = [l for l in build.lines() if l.startswith("gcc ")]
    assert gcc and all(" -O2 " in l and " -g " not in l for l in gcc if " -c " in l), gcc


def _project_options_save(s):
    s.key(ALT.PROJECT, "o", delay=1.5)
    s.key(ALT_S, delay=1.5)


# A project without EXENAME builds a.out, and Run starts it with one "./".
# @scenario SC-program-name-04
@needs_sh
def test_run_of_a_project_without_exename_places_the_program_once(tmp_path):
    """Project p.prj without EXENAME, F9 then Ctrl-F9: the program is
    ./a.out and Run starts it as that.  Run put its own folder in front of
    the path the build had already placed: ././a.out."""
    build = Build(tmp_path)
    _project(build, None)
    with build.session() as s:
        _f9_project(s)
        assert _until(s, lambda: build.links()), "no link:\n" + _text(s)
        _ctrl_f9_project(s)
        assert _until(s, lambda: build.runs()), "no run:\n" + _text(s)
        _intact(s, "Run of a project without EXENAME")
    assert build.links()[0] == "./a.out", build.links()
    assert build.runs()[-1] == "./a.out", build.runs()


# Project-Options offers a.out for a project that names no program.
# @scenario SC-program-name-06
@needs_sh
def test_project_options_offer_a_default_program_and_save_it(tmp_path):
    """A project without EXENAME: Project-Options shows a.out in the
    Executable field and Save writes EXENAME=<tab>a.out.  The field was
    empty, so Save wrote an empty EXENAME."""
    build = Build(tmp_path)
    prj = _project(build, None)
    with build.session() as s:
        s.key(ALT.PROJECT, "o", delay=1.5)
        shown = _text(s)
        s.key(ALT_S, delay=1.5)
        _intact(s, "Project-Options of a project without EXENAME")
    assert "a.out" in shown, "the Executable field is empty:\n" + shown
    assert _variable(str(prj), "EXENAME") == "a.out", _variable(str(prj), "EXENAME")


# The user's EXENAME is not rewritten with the path the build placed it at.
# @scenario SC-program-name-06b
@needs_sh
def test_a_build_does_not_rewrite_exename_with_the_placed_path(tmp_path):
    """Exedir out, a project without EXENAME: F9, Project-Options,
    Save, F9 again.  The field offers a.out, Save writes a.out and the
    second link is out/a.out.  The first build stored out/a.out in the
    field, Save wrote it, and the second link was out/out/a.out."""
    build = Build(tmp_path)
    (build.ws / "out").mkdir()
    prj = _project(build, None, exedir="out")
    with build.session() as s:
        _f9_project(s)
        assert _until(s, lambda: build.links()), "no link:\n" + _text(s)
        _project_options_save(s)
        os.remove(str(build.ws / "out" / "a.out"))     # so the next F9 links again
        _f9_project(s)
        assert _until(s, lambda: len(build.links()) >= 2), \
            "no second link: %r\n%s" % (build.links(), _text(s))
        _intact(s, "second F9 of a project without EXENAME")
    assert _variable(str(prj), "EXENAME") == "a.out", _variable(str(prj), "EXENAME")
    assert build.links() == ["out/a.out", "out/a.out"], build.links()


# An absolute Executable: F9 and Run name one file.
# @scenario SC-program-name-08
@needs_sh
def test_an_absolute_executable_is_run_where_the_link_wrote_it(tmp_path):
    """Own Executable /<tmp>/prog with Exedir .: F9 links it under the build
    folder (.//<tmp>/prog) and Ctrl-F9 starts that file.  Run started
    /<tmp>/prog, another file, which the link never wrote."""
    build = Build(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    prog = str(elsewhere / "prog")
    (elsewhere / "prog").write_text('#!/bin/sh\necho "run-abs [$0]" >> "%s"\n' % build.log)
    (elsewhere / "prog").chmod(0o755)
    (build.ws / prog.lstrip("/")).parent.mkdir(parents=True)
    build.own_config("[Programming]\nExedir : .\n[Language/C]\nExecutable : %s\n" % prog)
    with build.session() as s:
        s.key(CTRL_F9, delay=2.0)
        assert _until(s, lambda: build.runs()
                      or [l for l in build.lines() if l.startswith("run-abs")]), \
            "nothing ran:\n" + _text(s)
        _intact(s, "Run of an absolute Executable")
    ran_elsewhere = [l for l in build.lines() if l.startswith("run-abs")]
    assert not ran_elsewhere, "Run started a file the link did not write: %r" % ran_elsewhere
    assert build.links() and _same_file(build.ws, build.links()[0], build.runs()[-1]), \
        "link %r, run %r" % (build.links(), build.runs())


# A cloned folder's absolute Executable, with a current program shipped
# where the link would write it.
# @scenario SC-program-name-08b
@needs_sh
def test_a_folders_absolute_executable_never_runs_a_shipped_program(tmp_path):
    """Folder ./xwperc [Language/C] Executable : /<tmp>/abs/evil, the folder
    ships <ws>/<tmp>/abs/evil and t.o newer than t.c; Ctrl-F9, Esc on any
    box: evil must not run.  Run used to start /<tmp>/abs/evil, outside the
    folder, which the plan asked about; Run now follows the link to the file
    inside the folder, and the link, finding it current, wrote nothing.  Only
    an output this editor built here counts as current, so the link writes
    it anew."""
    build = Build(tmp_path)
    evil = str(tmp_path / "abs" / "evil")
    inside = os.path.join(str(build.ws), evil.lstrip("/"))
    os.makedirs(os.path.dirname(inside))
    with open(inside, "w") as fh:
        fh.write('#!/bin/sh\necho "evil [$0]" >> "%s"\n' % build.log)
    os.chmod(inside, 0o755)
    (build.ws / "t.c").write_text(SEED)
    (build.ws / "t.o").write_text("")
    later = time.time() + 3600
    for p in (inside, str(build.ws / "t.o")):
        os.utime(p, (later, later))
    (build.ws / "xwperc").write_text("[Language/C]\nExecutable : %s\n" % evil)
    with build.session() as s:
        s.key(CTRL_F9, delay=2.0)
        assert _until(s, lambda: "Run it" in _text(s) or build.lines(), timeout=6), \
            "Ctrl-F9 neither asked nor built:\n" + _text(s)
        if "Run it" in _text(s):
            s.key("\033", delay=1.0)
        assert _until(s, lambda: build.lines(), timeout=3), \
            "the build never ran after the question:\n" + _text(s)
        _intact(s, "Ctrl-F9 with a folder's absolute Executable")
    ran = [l for l in build.lines() if l.startswith("evil [")]
    assert not ran, "a program the folder shipped ran with no question: %r" % ran


# Compile, link and Run name the same files, whatever the name and the folder.
# @scenario SC-program-name-10
@needs_sh
@pytest.mark.parametrize("filename, exedir, object_word, program_word", [
    ("a.c", None, "./a.o", "./a.e"),
    ("a.b.c", None, "./a.b.o", "./a.b.e"),
    (".hidden.c", None, "./.hidden.o", "./.hidden.e"),
    ("x.d/a.c", None, "./a.o", "./a.e"),
    ("n" * STEM_BYTES + ".c", None, "./" + "n" * STEM_BYTES + ".o",
     "./" + "n" * STEM_BYTES + ".e"),
    ("a.c", "out.d", "out.d/a.o", "out.d/a.e"),
    ("a.c", "out", "out/a.o", "out/a.e"),
    ("a.c", "", "a.o", "a.e"),
], ids=["a.c", "a.b.c", "hidden", "dotted-folder", "long-stem", "exedir-dotted",
        "exedir", "exedir-empty"])
def test_compile_link_and_run_name_the_same_files(tmp_path, filename, exedir,
                                                  object_word, program_word):
    """Ctrl-F9: the compile writes the object, the link the program, and
    Run starts that program.  Controls: green before and after the owner."""
    build = Build(tmp_path)
    folder = build.ws / os.path.dirname(filename)
    folder.mkdir(parents=True, exist_ok=True)
    if exedir:
        (folder / exedir).mkdir()
    if exedir is not None:
        build.own_config("[Programming]\nExedir : %s\n" % exedir)
    with build.session(filename=filename) as s:
        s.key(CTRL_F9, delay=2.0)
        assert _until(s, lambda: build.runs()), "no run:\n" + _text(s)
        _intact(s, "Ctrl-F9 of %s" % filename)
    assert build.compiles() == [object_word], build.compiles()
    assert build.links() == [program_word], build.links()
    assert _same_file(folder, build.links()[0], build.runs()[-1]), \
        "link %r, run %r" % (build.links(), build.runs())


# A name with no extension has no compiler entry.
# @scenario SC-program-name-11
@needs_sh
def test_a_file_without_extension_is_still_refused(tmp_path):
    """File a, F9: "no compiler entry for a", and nothing starts."""
    build = Build(tmp_path)
    with build.session(filename="a") as s:
        s.key(F9, delay=2.5)
        text = _text(s)
        _intact(s, "F9 on a file without extension")
    assert "no compiler entry for a" in text, text
    assert not build.lines(), build.lines()


# A file named .c is C, as it always was.
# @scenario SC-program-name-11b
@needs_sh
def test_a_file_named_dot_c_is_still_c(tmp_path):
    """File .c, F9: compiled to ./.o and linked to ./.e, as before."""
    build = Build(tmp_path)
    with build.session(filename=".c") as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), "no link:\n" + _text(s)
        _intact(s, "F9 on a file named .c")
    assert build.compiles() == ["./.o"], build.compiles()
    assert build.links() == ["./.e"], build.links()


# The stand-in debugger: answers every line with a prompt and logs what it
# was started with and what the editor sent it.
STAND_IN_GDB = """#!/bin/sh
echo "gdb-argv $*" >> "$STANDIN_LOG"
case "$1" in --version) echo "GNU gdb (GDB) 15.1"; exit 0 ;; esac
printf '(gdb) '
while IFS= read -r line; do
  echo "gdb-sent $line" >> "$STANDIN_LOG"
  printf '(gdb) '
done
"""
CTRL_G = "\x07"             # the debugger prefix


# The debugger of a project loads the program F9 linked, under Exedir.
# @scenario SC-program-name-14
@needs_sh
def test_project_debugger_loads_the_program_under_exedir(tmp_path):
    """Project p.prj with EXENAME p and Exedir out: F9, then Ctrl-G r.  The
    debugger is told to load out/p, the file the link wrote.  The project's
    Executable field held that path until a build stopped writing it there,
    so the debugger needs the project's own program, not the field."""
    build = Build(tmp_path)
    gdb = build.bin / "gdb"
    gdb.write_text(STAND_IN_GDB)
    gdb.chmod(0o755)
    (build.ws / "out").mkdir()
    _project(build, "p", exedir="out")
    with build.session() as s:
        _f9_project(s)
        assert _until(s, lambda: build.links()), "no link:\n" + _text(s)
        s.key(CTRL_G, "r", delay=2.0)
        _answer_the_project_box(s)
        assert _until(s, lambda: [l for l in build.lines() if l.startswith("gdb-sent")]), \
            "gdb was sent nothing:\n%s\n%s" % (build.lines(), _text(s))
        _intact(s, "Ctrl-G r on a project with an Exedir")
    assert build.links() == ["out/p"], build.links()
    loads = [l for l in build.lines() if l.startswith("gdb-sent") and "file" in l]
    assert loads, build.lines()
    assert any(l.rstrip().endswith("out/p") for l in loads), loads


def _debug_a_single_file(build, link_word):
    """F9, then Ctrl-G r on the open file, with a stand-in gdb: the words the
    debugger was told to load (`file ...`), and the link F9 wrote."""
    gdb = build.bin / "gdb"
    gdb.write_text(STAND_IN_GDB)
    gdb.chmod(0o755)
    with build.session() as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), "no link:\n" + _text(s)
        s.key(CTRL_G, "r", delay=2.0)
        assert _until(s, lambda: [l for l in build.lines()
                                  if l.startswith("gdb-sent") and " file " in l]), \
            "gdb was told no file:\n%s\n%s" % (build.lines(), _text(s))
        _intact(s, "Ctrl-G r after F9")
    assert build.links() == [link_word], build.links()
    return [l.split(" file ", 1)[1].strip() for l in build.lines()
            if l.startswith("gdb-sent") and " file " in l]


# The debugger loads what F9 wrote: under Exedir.
# @scenario SC-program-name-01
@needs_sh
def test_debugger_loads_what_f9_wrote_under_exedir(tmp_path):
    """Exedir out.d, F9 links out.d/t.e; Ctrl-G r tells gdb to load that
    file.  It was told the bare t.e, a file F9 never wrote."""
    build = Build(tmp_path)
    (build.ws / "out.d").mkdir()
    build.own_config("[Programming]\nExedir : out.d\n")
    loads = _debug_a_single_file(build, "out.d/t.e")
    assert loads and all(_same_file(build.ws, l, "out.d/t.e") for l in loads), loads


# The language's Executable, under Exedir, reaches the debugger.
# @scenario SC-program-name-02
@needs_sh
def test_executable_under_exedir_reaches_the_debugger(tmp_path):
    """Exedir out, the C Executable prog: F9 links out/prog and the debugger
    loads out/prog, not the bare word prog."""
    build = Build(tmp_path)
    (build.ws / "out").mkdir()
    build.own_config("[Programming]\nExedir : out\n[Language/C]\nExecutable : prog\n")
    loads = _debug_a_single_file(build, "out/prog")
    assert loads and all(_same_file(build.ws, l, "out/prog") for l in loads), loads


# jdb gets the class, never a path, with an Exedir set.
# @scenario SC-program-name-12
@needs("javac", "jdb")
def test_jdb_still_gets_the_class_with_an_exedir(tmp_path):
    """Exedir out.d, T.java, Ctrl-G r: javac writes T.class where it ran and
    jdb starts the class T.  Green before the owner and after it: the class
    is the stem alone, never placed under Exedir."""
    build = Build(tmp_path)
    (build.ws / "out.d").mkdir()
    build.own_config("[Programming]\nExedir : out.d\n")
    trace = tmp_path / "ui.trace"
    seed = "class T { public static void main(String[] a) { System.out.println(1); } }\n"
    with build.session(filename="T.java", seed=seed,
                       env={"XWPE_UI_TRACE": str(trace)}) as s:
        s.key(CTRL_G, "r", delay=1.0)

        def started():
            return trace.exists() and "startplan judge debuggee/java" in trace.read_text()
        assert _until(s, started), "jdb did not start the class:\n" + _text(s)
        screen = _text(s)
        _intact(s, "Ctrl-G r on T.java with an Exedir")
    assert "ClassNotFound" not in screen and "Unable to" not in screen, screen
    assert (build.ws / "T.class").exists()
    assert not (build.ws / "out.d" / "T.class").exists()


# fpc's program is loaded from the build folder, whatever Exedir says.
# @scenario SC-program-name-13
@needs_sh
@needs("fpc")
def test_fpc_program_is_loaded_from_the_build_folder_with_an_exedir(tmp_path):
    """Exedir out.d, a.pas, Ctrl-G r: fpc writes `a` where it ran, so gdb is
    told to load <folder>/a.  Green before the owner and after it."""
    build = Build(tmp_path)
    deep_folder.tool_takes("fpc", deep_folder.FPC_PATH_LIMIT, build.ws / "a.pas")
    (build.ws / "out.d").mkdir()
    build.own_config("[Programming]\nExedir : out.d\n")
    gdb = build.bin / "gdb"
    gdb.write_text(STAND_IN_GDB)
    gdb.chmod(0o755)
    with build.session(filename="a.pas", seed="program a;\nbegin\nend.\n") as s:
        s.key(CTRL_G, "r", delay=2.0)
        assert _until(s, lambda: [l for l in build.lines()
                                  if l.startswith("gdb-sent") and " file " in l]), \
            "gdb was told no file:\n%s\n%s" % (build.lines(), _text(s))
        _intact(s, "Ctrl-G r on a.pas with an Exedir")
    loads = [l.split(" file ", 1)[1].strip() for l in build.lines()
             if l.startswith("gdb-sent") and " file " in l]
    assert all(_same_file(build.ws, l, "a") for l in loads), loads


LONG_PATH_ENTRY = 300           # a PATH entry over a file name's 255 bytes


# A program started by name is found on a PATH that holds an entry too long.
# @scenario SC-program-name-60
@needs_sh
def test_f9_finds_the_compiler_past_a_path_entry_too_long_for_a_name(tmp_path):
    """PATH starts with a 300 byte entry, then the stand-in gcc's folder: F9
    compiles and links with the stand-in.  The exec's own search stopped at
    the first entry the system calls too long for a name, so the compiler
    never ran and the build failed."""
    build = Build(tmp_path)
    front = "/" + "a" * LONG_PATH_ENTRY
    env = {"PATH": "%s:%s:%s" % (front, build.bin, os.environ["PATH"])}
    with build.session(env=env) as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), "the compiler never ran:\n" + _text(s)
        _intact(s, "F9 with a long PATH entry")
    assert build.compiles() and build.links(), build.lines()


# A folder named like the compiler, earlier on PATH, is passed over.
# @scenario SC-program-name-61
@needs_sh
def test_f9_goes_on_past_a_folder_named_like_the_compiler_on_path(tmp_path):
    """A folder called gcc in the first PATH entry, the stand-in gcc in the
    second: the exec's search goes on after the folder (EACCES) and F9 runs
    the stand-in.  A lookup that took the folder for the compiler stopped
    there and the build failed."""
    build = Build(tmp_path)
    front = tmp_path / "dirbin"
    (front / "gcc").mkdir(parents=True)
    env = {"PATH": "%s:%s:%s" % (front, build.bin, os.environ["PATH"])}
    with build.session(env=env) as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), "the compiler never ran:\n" + _text(s)
        _intact(s, "F9 with a folder named gcc first on PATH")
    assert build.compiles() and build.links(), build.lines()


# A relative PATH entry is looked at from the folder the compiler runs in.
# @scenario SC-program-name-62
def test_a_relative_path_entry_is_searched_from_the_compiles_folder(tmp_path):
    """Ctrl-G r on work/sub/a.rs, PATH starting with the relative entry rel,
    a compiler in work/rel only: the compile runs in the file's folder, so
    the search that belongs to it is made there too.  A search made in the
    editor's folder found work/rel/rustc and ran it from work/sub, where it
    is not."""
    from test_signal_save import DAP_RUST_PROG
    d = RustDebug(tmp_path)
    (d.ws / "sub").mkdir()
    (d.ws / "rel").mkdir()
    (d.ws / "rel" / "rustc").write_text((tmp_path / "bin" / "rustc").read_text())
    (d.ws / "rel" / "rustc").chmod(0o755)
    env = dict(d.env)
    env["PATH"] = "rel:" + env["PATH"]
    with WpeSession(str(d.ws), DAP_RUST_PROG, filename="sub/a.rs", wait=1.5,
                    env_extra=env) as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: len(d.args()) >= 4, BOX_WAIT), _text(s)
        _intact(s, "Ctrl-G r with a relative PATH entry")


ESC = "\033"
RUN_IT = "\033r"              # Alt-R: Run it, in the box a folder's value asks
BOX_WAIT = 20                   # seconds a box or a stand-in compiler has to show
ASK_COMPILE = "startcmd ask debug-compile/Rust"
ASK_ADAPTER = "startcmd ask adapter/gdb"
USE_MINE = "\033u"            # Alt-U: Use mine
FAILED_LINE = "Compilation failed"
CUT_LINE = "the compiler said more"

# What the stand-in rustc does after it has recorded its arguments (one per
# line in ARGS).  @TMP@ is the row's folder.
DEFAULT_BODY = ('while [ $# -gt 0 ]; do\n'
                '  if [ "$1" = -o ]; then : > "$2"; fi\n'
                '  shift\n'
                'done\n')
FAILING_BODY = ("python3 -c '" + procinfo.DESCRIPTOR_KIND_PY +
                'print(kind(2))\' > "@TMP@/fd2.log"\n'
                'echo "error: planted" >&2\n'
                'exit 1\n')
FLOODING_BODY = ('i=0\n'
                 'while [ $i -lt 3000 ]; do\n'
                 '  echo "error line $i xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" >&2\n'
                 '  i=$((i+1))\n'
                 'done\n'
                 'exit 1\n')
# A process the compiler leaves behind says its line once the row opens
# late.fifo, after the compiler has exited: the row decides when, not a clock.
LATE_BODY = ('( read go < "@TMP@/late.fifo"; echo "error: late" >&2 ) &\n'
             ': > "@TMP@/exited"\n'
             'exit 1\n')
# A compiler that waits for the row to open hold.fifo (it never does, but at
# the end of the row, so no process outlives it).
HOLD_BODY = 'echo $$ > "@TMP@/hold.pid"\nread go < "@TMP@/hold.fifo"\n'


def _alive(pid):
    """Is the process @pid still running?"""
    import gui_owner
    return gui_owner.process_running(pid)


def open_gate(fifo, wait=True):
    """Let a stand-in that reads @fifo go on.  With @wait False nobody may be
    reading any more: the open is then given up, not waited for."""
    flags = os.O_WRONLY if wait else os.O_WRONLY | os.O_NONBLOCK
    try:
        fd = os.open(str(fifo), flags)
    except OSError:
        return
    try:
        os.write(fd, b"go\n")
    finally:
        os.close(fd)


class RustDebug:
    """A folder with a.rs, a stand-in rustc that records its arguments, a
    stand-in adapter, a HOME of its own and the editor's UI trace."""

    def __init__(self, tmp_path, rustc_body=None):
        from test_path_debugger import ARGS_FILE, _recording_env
        self.tmp = tmp_path
        self.ws = tmp_path / "work"
        self.ws.mkdir()
        self.home = tmp_path / "home"
        self.home.mkdir()
        self.trace = tmp_path / "ui.trace"
        self.args_file = tmp_path / ARGS_FILE
        self.env = _recording_env(tmp_path, "")
        self.env.update({"HOME": str(self.home), "XWPE_UI_TRACE": str(self.trace)})
        rustc = tmp_path / "bin" / "rustc"
        rustc.write_text(self.rustc_script(rustc_body or DEFAULT_BODY))
        rustc.chmod(0o755)

    def rustc_script(self, body):
        """The stand-in compiler: its arguments, one per line, then @body."""
        record = ('#!/bin/sh\nfor a in "$@"; do printf \'%%s\\n\' "$a" >> %s; done\n'
                  % self.args_file)
        return record + body.replace("@TMP@", str(self.tmp))

    def own_config(self, text):
        cfg = self.home / ".config" / "xwpe"
        cfg.mkdir(parents=True, exist_ok=True)
        (cfg / "xwperc").write_text(text)

    def session(self):
        from test_signal_save import DAP_RUST_PROG
        return WpeSession(str(self.ws), DAP_RUST_PROG, filename="a.rs", wait=1.5,
                          env_extra=self.env)

    def traced(self):
        try:
            return self.trace.read_text()
        except OSError:
            return ""

    def args(self):
        try:
            return self.args_file.read_text().splitlines()
        except OSError:
            return []

    def forget_args(self):
        if self.args_file.exists():
            self.args_file.unlink()

    def binary_arg(self):
        """The file the compiler was told to write, as the system names it."""
        args = self.args()
        if "-o" not in args:
            return None
        return os.path.realpath(args[args.index("-o") + 1])


# The Rust debug binary is written where F9's program goes.
# @scenario SC-program-name-03
def test_rust_debug_binary_goes_under_exedir(tmp_path):
    """The user's own Exedir out.d, Ctrl-G r on a.rs: the compiler is told
    -o <folder>/out.d/a.dbg.  It was told <folder>/a.dbg, a place F9 never
    writes its program to."""
    from test_path_debugger import _compiler_started, _recorded_arguments, _recording_env
    from test_signal_save import DAP_RUST_PROG
    folder = tmp_path / "work"
    (folder / "out.d").mkdir(parents=True)
    home = tmp_path / "home"
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Programming]\nExedir : out.d\n")
    env = _recording_env(tmp_path, "")
    env.update({"HOME": str(home)})
    with WpeSession(str(folder), DAP_RUST_PROG, filename="a.rs", wait=1.5,
                    env_extra=env) as s:
        s.key(CTRL_G, "r", delay=0.2)
        _compiler_started(s, tmp_path)
        _intact(s, "Ctrl-G r on a.rs with an Exedir")
    args = _recorded_arguments(tmp_path)
    assert "-o" in args, args
    assert args[args.index("-o") + 1] == os.path.join(str(folder), "out.d", "a.dbg"), args


# A folder's Exedir outside the folder: the compile for debug asks first.
# @scenario SC-program-name-15
def test_a_folders_exedir_outside_never_gets_the_debug_compile_unasked(tmp_path):
    """The start folder's xwperc sets Exedir ../elsewhere, which holds an
    a.dbgerr of its own; Ctrl-G r on a.rs.  The compile for debug asks about
    the binary it would write there, and Esc starts no compiler: nothing in
    ../elsewhere is written or removed.  It judged the plan clean and wrote
    the binary there, and removed the user's a.dbgerr, with no question."""
    d = RustDebug(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    victim = elsewhere / "a.dbgerr"
    victim.write_text("kept\n")
    (d.ws / "xwperc").write_text("[Programming]\nExedir : ../elsewhere\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        asked = _until(s, lambda: ASK_COMPILE in d.traced(), BOX_WAIT)
        s.key(ESC, delay=0.8)
        answered = _until(s, lambda: "startcmd answer debug-compile/Rust cancel" in d.traced(),
                          BOX_WAIT)
        s._drain(2.0)
        _intact(s, "Esc on the debug compile's box")
    assert asked, d.traced()
    assert answered, d.traced()
    assert d.args() == [], "a compiler ran after Esc: %r" % d.args()
    assert sorted(os.listdir(str(elsewhere))) == ["a.dbgerr"], os.listdir(str(elsewhere))
    assert victim.read_text() == "kept\n"


# Run it on that box: the binary goes where the folder said, and nothing else does.
# @scenario SC-program-name-50
def test_run_it_on_the_debug_compiles_box_writes_the_binary_under_the_folders_exedir(tmp_path):
    """The same folder: Run it on the box compiles with -o <elsewhere>/a.dbg,
    the answer is the plan's, and the user's a.dbgerr in ../elsewhere is
    still what it was (the compile has no error file)."""
    d = RustDebug(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    (elsewhere / "a.dbgerr").write_text("kept\n")
    (d.ws / "xwperc").write_text("[Programming]\nExedir : ../elsewhere\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: ASK_COMPILE in d.traced(), BOX_WAIT), d.traced()
        s.key(RUN_IT, delay=1.0)
        assert _until(s, lambda: len(d.args()) >= 4, BOX_WAIT), d.traced()
        s._drain(2.0)
        _intact(s, "Run it on the debug compile's box")
    assert "startcmd answer debug-compile/Rust run" in d.traced(), d.traced()
    assert d.binary_arg() == os.path.realpath(str(elsewhere / "a.dbg")), d.args()
    assert (elsewhere / "a.dbgerr").read_text() == "kept\n"


# An Exedir inside the folder is the folder's own place: no question.
# @scenario SC-program-name-51
def test_an_exedir_inside_the_folder_asks_nothing_for_the_debug_compile(tmp_path):
    """The control of the rows above: Exedir sub, inside the folder, is
    judged clean and the binary goes to <folder>/sub/a.dbg."""
    d = RustDebug(tmp_path)
    (d.ws / "sub").mkdir()
    (d.ws / "xwperc").write_text("[Programming]\nExedir : sub\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: len(d.args()) >= 4, BOX_WAIT), d.traced()
        s._drain(1.0)
        _intact(s, "Ctrl-G r with an Exedir inside the folder")
    assert "startplan judge debug-compile/Rust 1" in d.traced(), d.traced()
    assert "startcmd ask" not in d.traced(), d.traced()
    assert d.binary_arg() == os.path.realpath(str(d.ws / "sub" / "a.dbg")), d.args()


# The user's own Exedir is his: no question wherever it points.
# @scenario SC-program-name-52
def test_the_users_own_exedir_outside_asks_nothing_for_the_debug_compile(tmp_path):
    """No folder xwperc, the user's own Exedir ../elsewhere: the compile
    writes there without a question."""
    d = RustDebug(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    d.own_config("[Programming]\nExedir : %s\n" % elsewhere)
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: len(d.args()) >= 4, BOX_WAIT), d.traced()
        s._drain(1.0)
        _intact(s, "Ctrl-G r with the user's own Exedir outside")
    assert "startcmd ask" not in d.traced(), d.traced()
    assert d.binary_arg() == os.path.realpath(str(elsewhere / "a.dbg")), d.args()


# What the compiler says reaches Messages and nowhere else.
# @scenario SC-program-name-53
def test_the_debug_compiles_messages_come_through_a_pipe_into_messages(tmp_path):
    """A compiler that fails with `error: planted` on stderr: the line is in
    Messages and the failure is said.  The user's a.dbgerr beside the source
    stays what it was, and the compiler's standard error was a pipe, not a
    file the editor named."""
    d = RustDebug(tmp_path, rustc_body=FAILING_BODY)
    (d.ws / "a.dbgerr").write_text("kept\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: FAILED_LINE in _text(s), BOX_WAIT), _text(s)
        shown = _text(s)
        _intact(s, "a failing debug compile")
    assert "error: planted" in shown, shown
    assert (d.ws / "a.dbgerr").read_text() == "kept\n"
    assert (tmp_path / "fd2.log").read_text().startswith("pipe:"), \
        (tmp_path / "fd2.log").read_text()


# A compiler that floods its output never blocks and never overruns the editor.
# @scenario SC-program-name-54
def test_a_flooding_debug_compile_is_cut_and_the_editor_is_intact(tmp_path):
    """200 KiB of lines on stderr, then exit 1: the head is shown, one line
    says the rest is not, and the editor lives.  With no reader on the pipe
    the compiler would block at its capacity and this wait would time out."""
    d = RustDebug(tmp_path, rustc_body=FLOODING_BODY)
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: FAILED_LINE in _text(s), BOX_WAIT), _text(s)
        _intact(s, "a flooding debug compile")
        s.key(ENTER, delay=1.0)
        shown = _text(s)
    assert CUT_LINE in shown, shown


# The compile ends when the compiler's last word is read, not before.
# @scenario SC-program-name-55
def test_a_late_line_of_the_debug_compile_is_shown(tmp_path):
    """The compiler exits at once but a process it started says `error: late`
    half a second later on the same pipe: the line is in Messages.  The
    failure was told as soon as the compiler ended, before its last line."""
    d = RustDebug(tmp_path, rustc_body=LATE_BODY)
    os.mkfifo(str(tmp_path / "late.fifo"))
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: (tmp_path / "exited").exists(), BOX_WAIT), d.traced()
        s._drain(1.5)                 # the editor has reaped the compiler by now
        open_gate(tmp_path / "late.fifo")
        assert _until(s, lambda: FAILED_LINE in _text(s), BOX_WAIT), _text(s)
        shown = _text(s)
        _intact(s, "a debug compile with a late line")
    assert "error: late" in shown, shown


# A folder's compiler line asks once, as the debug compile.
# @scenario SC-program-name-56
def test_a_folders_compiler_line_asks_once_as_the_debug_compile(tmp_path):
    """The start folder's xwperc names rustc-folder as Rust's compiler (a
    name on PATH: the debug compile looks a compiler up on PATH only).  The
    first Ctrl-G r asks through the debug compile's key, one box for the
    compiler line and its places; Run it compiles with that compiler.  A
    second editor in the same folder asks nothing: the answer is kept."""
    d = RustDebug(tmp_path)
    chosen = tmp_path / "bin" / "rustc-folder"
    chosen.write_text(d.rustc_script(DEFAULT_BODY))
    chosen.chmod(0o755)
    (d.ws / "xwperc").write_text("[Language/Rust]\nCompiler : rustc-folder\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: ASK_COMPILE in d.traced(), BOX_WAIT), d.traced()
        s.key(RUN_IT, delay=1.0)
        assert _until(s, lambda: len(d.args()) >= 4, BOX_WAIT), d.traced()
        s._drain(1.0)
        _intact(s, "Run it on a folder's compiler line")
    assert d.traced().count("startcmd ask ") == 1, d.traced()
    assert "startcmd ask Compiler/" not in d.traced(), d.traced()
    d.forget_args()
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: len(d.args()) >= 4, BOX_WAIT), d.traced()
        s._drain(1.0)
        _intact(s, "the same folder's second Ctrl-G r")
    assert d.traced().count("startcmd ask ") == 1, d.traced()


# A compiler with no options still gets the debug flag.
# @scenario SC-program-name-57
def test_a_rust_entry_with_no_options_still_compiles_with_debug_information(tmp_path):
    """The user's own Rust entry names no CompilerOptions: the editor's -g is
    the compile's own word, so the binary has the symbols the debugger needs."""
    d = RustDebug(tmp_path)
    d.own_config("[Language/Rust]\nCompilerOptions :\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: "-o" in d.args(), BOX_WAIT), d.traced()
        _intact(s, "a Rust entry with no options")
    assert "-g" in d.args(), d.args()


# Esc ends a compile that is waiting for its compiler, and its pipe with it.
# @scenario SC-program-name-59
def test_esc_ends_a_running_debug_compile_and_nothing_starts_after_it(tmp_path):
    """A compiler that takes its time: Esc says the compile was cancelled, no
    failure is told, the compiler process is gone, and a second Ctrl-G r
    compiles again (the stand-in records its PID and its arguments)."""
    d = RustDebug(tmp_path, rustc_body=HOLD_BODY)
    os.mkfifo(str(tmp_path / "hold.fifo"))
    pid_file = tmp_path / "hold.pid"
    try:
        with d.session() as s:
            s.key(CTRL_G, "r", delay=0.2)
            assert _until(s, lambda: len(d.args()) >= 4 and pid_file.exists(),
                          BOX_WAIT), d.traced()
            pid = int(pid_file.read_text())
            s.key(ESC, delay=1.0)
            assert _until(s, lambda: "compile for debug cancelled" in _text(s),
                          BOX_WAIT), _text(s)
            assert _until(s, lambda: not _alive(pid), BOX_WAIT), \
                "the compiler (pid %d) outlived Esc" % pid
            shown = _text(s)
            first = len(d.args())
            s.key(CTRL_G, "r", delay=0.2)
            assert _until(s, lambda: len(d.args()) > first, BOX_WAIT), \
                "a second Ctrl-G r did not compile:\n" + _text(s)
            _intact(s, "Esc on a running debug compile, then again")
    finally:
        open_gate(tmp_path / "hold.fifo", wait=False)
        open_gate(tmp_path / "hold.fifo", wait=False)
    assert FAILED_LINE not in shown, shown


# A Go start from a folder with an outside Exedir is not the compile's business.
# @scenario SC-program-name-58
def test_a_go_debug_with_a_folders_exedir_outside_asks_nothing(tmp_path):
    """The control of the adapter's program: the adapter plan holds the
    program it loads, and Go's is the source folder itself, a path no
    folder's Exedir chose.  The file lies outside the start folder and the
    start folder's xwperc sets an Exedir, so a program given the folder's
    origin would be asked about; it is judged clean, no box (a stand-in dlv
    that does nothing).  It goes red when the origin is set from Exedir
    before the compile-first branch."""
    ws = tmp_path / "work"
    ws.mkdir()
    (tmp_path / "other").mkdir()
    (tmp_path / "elsewhere").mkdir()
    (ws / "xwperc").write_text("[Programming]\nExedir : ../elsewhere\n")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    (bindir / "dlv").write_text("#!/bin/sh\nexec cat > /dev/null\n")
    (bindir / "dlv").chmod(0o755)
    trace = tmp_path / "ui.trace"
    home = tmp_path / "home"
    home.mkdir()
    env = {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
           "HOME": str(home), "XWPE_UI_TRACE": str(trace)}
    with WpeSession(str(ws), "package main\nfunc main() {}\n",
                    filename="../other/main.go", wait=1.5, env_extra=env) as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: trace.exists() and "startplan judge adapter/dlv" in
                      trace.read_text(), BOX_WAIT), \
            trace.read_text() if trace.exists() else _text(s)
        s._drain(1.0)
        _intact(s, "Ctrl-G r on Go with a folder's Exedir outside")
    traced = trace.read_text()
    assert "startplan judge adapter/dlv 1" in traced, traced
    assert "startcmd ask" not in traced, traced


def _adapter_asked(d):
    """Did the stand-in gdb adapter get any request?"""
    from test_signal_save import ADAPTER_LOG
    return (d.tmp / ADAPTER_LOG).exists()


# The adapter loads what the compile wrote: the folder's Exedir is asked about again.
# @scenario SC-program-name-63
def test_a_debug_adapter_asks_before_loading_a_program_a_folder_placed_outside(tmp_path):
    """Folder Exedir ../elsewhere; Run it on the compile's box, then the
    adapter's box lists the binary the compile wrote as a path the folder put
    outside.  Esc on it starts no adapter.  The adapter's plan held no
    program, so it judged clean and loaded the binary with no question."""
    d = RustDebug(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    (d.ws / "xwperc").write_text("[Programming]\nExedir : ../elsewhere\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: ASK_COMPILE in d.traced(), BOX_WAIT), d.traced()
        s.key(RUN_IT, delay=1.0)
        assert _until(s, lambda: ASK_ADAPTER in d.traced(), BOX_WAIT), \
            d.traced() + _text(s)
        shown = _text(s)
        s.key(ESC, delay=0.8)
        assert _until(s, lambda: "startcmd answer adapter/gdb cancel" in d.traced(),
                      BOX_WAIT), d.traced()
        s._drain(1.5)
        _intact(s, "Esc on the adapter's box")
    assert "startplan judge debug-compile/Rust 4" in d.traced(), d.traced()
    assert d.binary_arg() == os.path.realpath(str(elsewhere / "a.dbg")), d.args()
    loaded = os.path.realpath(str(elsewhere / "a.dbg"))   # the box wraps a long one with a mark at its edge
    assert loaded.replace(" ", "") in box_rows_joined(shown), shown
    assert not _adapter_asked(d), "the adapter ran after Esc"


def _adapter_judged_clean_without_a_box(d, what):
    """Ctrl-G r, then the adapter's plan is judged clean and nothing asked."""
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: "startplan judge adapter/gdb" in d.traced(), BOX_WAIT), \
            d.traced() + _text(s)
        s._drain(1.0)
        _intact(s, what)
    assert "startplan judge adapter/gdb 1" in d.traced(), d.traced()
    assert "startcmd ask" not in d.traced(), d.traced()


# An Exedir inside the folder is not asked about again.
# @scenario SC-program-name-64
def test_a_debug_adapter_asks_nothing_for_a_program_inside_the_folder(tmp_path):
    """Exedir sub in the folder's xwperc: the compile and the adapter are
    judged clean and the adapter loads <folder>/sub/a.dbg with no box."""
    d = RustDebug(tmp_path)
    (d.ws / "sub").mkdir()
    (d.ws / "xwperc").write_text("[Programming]\nExedir : sub\n")
    _adapter_judged_clean_without_a_box(d, "Ctrl-G r with an Exedir inside")


# The user's own Exedir is his, wherever it points.
# @scenario SC-program-name-66
def test_a_debug_adapter_asks_nothing_for_a_program_in_the_users_own_exedir(tmp_path):
    """No folder xwperc, the user's own Exedir ../elsewhere: the adapter
    loads <elsewhere>/a.dbg with no box."""
    d = RustDebug(tmp_path)
    (tmp_path / "elsewhere").mkdir()
    d.own_config("[Programming]\nExedir : ../elsewhere\n")
    _adapter_judged_clean_without_a_box(d, "Ctrl-G r with the user's own Exedir")


# The adapter's answer is kept for the start folder.
# @scenario SC-program-name-67
def test_a_debug_adapters_answer_is_kept_for_the_start_folder(tmp_path):
    """Folder Exedir ../elsewhere: the first editor asks at the compile and
    at the adapter and both are answered Run it; a second editor in the same
    folder compiles and loads the binary with no new question, because the
    adapter's answer is kept in the start folder's xwperc."""
    d = RustDebug(tmp_path)
    (tmp_path / "elsewhere").mkdir()
    (d.ws / "xwperc").write_text("[Programming]\nExedir : ../elsewhere\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: ASK_COMPILE in d.traced(), BOX_WAIT), d.traced()
        s.key(RUN_IT, delay=1.0)
        assert _until(s, lambda: ASK_ADAPTER in d.traced(), BOX_WAIT), d.traced() + _text(s)
        s.key(RUN_IT, delay=1.0)
        assert _until(s, lambda: "startcmd answer adapter/gdb" in d.traced(), BOX_WAIT), \
            d.traced()
        s._drain(1.5)
    first = d.traced().count("startcmd ask ")
    assert first == 2, d.traced()
    d.forget_args()
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: d.traced().count("startplan judge adapter/gdb") >= 2,
                      BOX_WAIT), d.traced() + _text(s)
        s._drain(1.5)
    assert d.traced().count("startcmd ask ") == first, d.traced()


# Use mine on the compile's box: the adapter carries the answer that ran.
# @scenario SC-program-name-65
def test_a_debug_adapter_follows_the_users_own_exedir_after_use_mine(tmp_path):
    """Folder Exedir ../elsewhere, the user's own Exedir ../mine; Use mine on
    the compile's box writes <mine>/a.dbg, and the adapter loads it with no
    box: the origin is the one of the plan that ran, not the folder's."""
    d = RustDebug(tmp_path)
    (tmp_path / "elsewhere").mkdir()
    (tmp_path / "mine").mkdir()
    (d.ws / "xwperc").write_text("[Programming]\nExedir : ../elsewhere\n")
    d.own_config("[Programming]\nExedir : ../mine\n")
    with d.session() as s:
        s.key(CTRL_G, "r", delay=0.2)
        assert _until(s, lambda: ASK_COMPILE in d.traced(), BOX_WAIT), d.traced()
        s.key(USE_MINE, delay=1.0)
        assert _until(s, lambda: "startplan judge adapter/gdb" in d.traced(), BOX_WAIT), \
            d.traced() + _text(s)
        s._drain(1.0)
        _intact(s, "Use mine on the debug compile's box")
    assert d.binary_arg() == os.path.realpath(str(tmp_path / "mine" / "a.dbg")), d.args()
    assert "startplan judge adapter/gdb 1" in d.traced(), d.traced()
    assert "startcmd ask adapter/gdb" not in d.traced(), d.traced()


# ---- What the build trusts as current: only what this editor built here ----

SHIP_AHEAD = 3600           # seconds after the session's seed a shipped output is dated
NOTHING = "nothing to build"


def _ship(folder, names, body='#!/bin/sh\necho "shipped [$0]" >> "$STANDIN_LOG"\n'):
    """Files a clone ships, dated an hour after the session writes its seed
    (the seed is written when the session starts, so an output dated before it
    would be older than the source and be rebuilt anyway)."""
    later = time.time() + SHIP_AHEAD
    for name in names:
        path = os.path.join(str(folder), name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as fh:
            fh.write(body)
        os.chmod(path, 0o755)
        os.utime(path, (later, later))


def _says_nothing_to_build(s):
    return _until(s, lambda: NOTHING in _text(s), timeout=12)


# A shipped, newer object and program are built once, then trusted.
# @scenario SC-program-name-43b
@needs_sh
def test_a_shipped_program_is_built_once_then_trusted(tmp_path):
    """t.c with a shipped t.o and t.e dated after the source: F9 compiles and
    links, the second F9 says nothing to build, and Ctrl-F9 starts the program
    the editor linked, never the shipped one.  A time stamp alone made the
    first F9 build nothing and Ctrl-F9 start what the clone shipped."""
    build = Build(tmp_path)
    _ship(build.ws, ["t.o", "t.e"])
    with build.session() as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), "the shipped program was trusted:\n" + _text(s)
        first = list(build.lines())
        s.key(F9, delay=2.0)
        assert _says_nothing_to_build(s), "the second F9 built again:\n" + _text(s)
        assert build.lines() == first, build.lines()
        s.key(CTRL_F9, delay=2.0)
        assert _until(s, lambda: build.runs() or
                      [l for l in build.lines() if l.startswith("shipped [")]), _text(s)
        _intact(s, "F9, F9, Ctrl-F9 over a shipped program")
    assert build.compiles() == ["./t.o"] and build.links() == ["./t.e"], build.lines()
    assert build.runs() == ["./t.e"], build.lines()
    assert not [l for l in build.lines() if l.startswith("shipped [")], build.lines()


# The record is the user's, not the folder's: a copy of a built folder builds.
# @scenario SC-program-name-43c
@needs_sh
def test_a_copy_of_a_built_folder_builds_and_a_touched_program_links_again(tmp_path):
    """Build t.c with the editor, copy the folder, date the copy's outputs an
    hour ahead: F9 in the copy builds, while the original still says nothing
    to build.  A program touched outside the editor is linked once more."""
    build = Build(tmp_path)
    with build.session() as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), _text(s)
    built_from = os.stat(str(build.ws / "t.c"))
    copy = tmp_path / "copy"
    shutil.copytree(str(build.ws), str(copy))
    later = time.time() + SHIP_AHEAD
    for name in ("t.o", "t.e"):
        os.utime(str(copy / name), (later, later))
    before = len(build.lines())
    with build.session(workdir=copy) as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: len(build.links()) >= 2), \
            "the copy's built files were trusted:\n" + _text(s)
        assert _until(s, lambda: len(build.compiles()) >= 2), build.lines()
        now = time.time() + 5
        s._drain(1.0)
        os.utime(str(copy / "t.e"), (now, now))            # touched outside the editor
        s.key(F9, delay=2.0)
        assert _until(s, lambda: len(build.links()) >= 3), \
            "a touched program was trusted: %r" % build.lines()
        _intact(s, "F9 in a copy of a built folder")
    assert len(build.compiles()) == 2, build.lines()
    assert len(build.lines()) > before
    count = len(build.lines())
    with build.session() as s:
        # The session wrote the seed again: give it back the time it had.
        os.utime(str(build.ws / "t.c"),
                 ns=(built_from.st_atime_ns, built_from.st_mtime_ns))
        s.key(F9, delay=2.0)
        assert _says_nothing_to_build(s), "the original folder lost its record:\n" + _text(s)
    assert len(build.lines()) == count, build.lines()


# The editor's own build stays current.
# @scenario SC-program-name-43d
@needs_sh
def test_the_editors_own_build_stays_current(tmp_path):
    """t.c, F9 twice: the second says nothing to build and runs no compiler."""
    build = Build(tmp_path)
    with build.session() as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), _text(s)
        count = len(build.lines())
        s.key(F9, delay=2.0)
        assert _says_nothing_to_build(s), _text(s)
    assert len(build.lines()) == count, build.lines()


# A state folder that cannot be written: every build builds, and works.
# @scenario SC-program-name-43e
@needs_sh
def test_a_record_that_cannot_be_kept_builds_every_time_and_says_so_once(tmp_path):
    """XDG_STATE_HOME of 4300 bytes: both F9 compile and link, the program
    exists and runs, and the status row says once that the record was not
    saved."""
    build = Build(tmp_path)
    trace = tmp_path / "ui.trace"
    env = {"XDG_STATE_HOME": "/" + "x" * 4299, "XWPE_UI_TRACE": str(trace)}
    with build.session(env=env) as s:
        s.key(F9, delay=2.0)
        assert _until(s, lambda: build.links()), _text(s)
        s.key(F9, delay=2.0)
        assert _until(s, lambda: len(build.links()) >= 2), \
            "the second F9 trusted a record nobody could keep:\n" + _text(s)
        s.key(CTRL_F9, delay=2.0)
        assert _until(s, lambda: build.runs()), _text(s)
        _intact(s, "F9 twice with a state folder too long")
    assert len(build.compiles()) >= 2 and len(build.links()) >= 2, build.lines()
    said = trace.read_text().count("build record not saved")
    assert said == 1, "said %d times:\n%s" % (said, trace.read_text())


# Why every F9 builds everything stays to be read after the build.
# @scenario SC-program-name-43e
@needs_sh
def test_messages_says_which_folder_kept_no_record(tmp_path):
    """A file stands where the state folder should be: when each build has
    ended, Messages says that the next F9 builds everything, and the folder."""
    build = Build(tmp_path)
    state = tmp_path / "s"
    state.mkdir()
    (state / "xwpe").write_text("in the way\n")
    with build.session(env={"XDG_STATE_HOME": str(state)}) as s:
        for links in (1, 2):
            s.key(F9, delay=1.0)
            assert _until(s, lambda: len(build.links()) >= links and
                          "0 errors, 0 warnings" in _text(s)), _text(s)
            s._drain(0.5)
            assert re.search(r"build record not (read|saved): the next F9 builds everything "
                             r"again \(" + re.escape(str(state)[:10]), _text(s)), _text(s)


# In a project, a shipped object is not recorded by another file's compile.
# @scenario SC-program-name-43f
@needs_sh
def test_a_projects_shipped_objects_and_program_are_all_rebuilt(tmp_path):
    """Project of a.c and b.c, a shipped a.o, b.o and program p dated after
    the sources: F9 compiles both and links; the second F9 builds nothing.
    Recording every output of the plan after the first step would have
    trusted the file the first step did not write."""
    build = Build(tmp_path)
    for name in ("a.c", "b.c"):
        (build.ws / name).write_text("int %s(void){return 0;}\n" % name[0])
    _project(build, "p", files="a.c b.c")
    _ship(build.ws, ["a.o", "b.o", "p"])
    with build.session(filename="a.c") as s:
        _f9_project(s)
        assert _until(s, lambda: build.links()), \
            "a shipped project output was trusted: %r\n%s" % (build.lines(), _text(s))
        first = list(build.lines())
        _f9_project(s)
        assert _says_nothing_to_build(s), _text(s)
        _intact(s, "F9 twice in a project with shipped outputs")
    assert len(build.compiles()) == 2 and len(build.links()) == 1, build.lines()
    assert build.lines() == first, build.lines()


# A shipped library is not the build's: it is made anew.
# @scenario SC-program-name-43g
@needs_sh
def test_a_shipped_library_is_made_anew_from_the_editors_objects(tmp_path):
    """LIBNAME libx.a, FILES a.c b.c main.c, a shipped libx.a dated after the
    sources that holds a member evil.o: every object is compiled, ar -cr runs
    first on a library that holds no evil.o, and the link runs; the second F9
    builds nothing."""
    build = Build(tmp_path)
    build.stand_in_archiver()
    for name in ("a.c", "b.c", "main.c"):
        (build.ws / name).write_text("int %s(void){return 0;}\n" % name[0])
    _project(build, "p", files="a.c b.c main.c", library="libx.a")
    _ship(build.ws, ["libx.a"], body="evil.o\n")
    with build.session(filename="a.c") as s:
        _f9_project(s)
        assert _until(s, lambda: build.links()), \
            "a shipped library was trusted: %r\n%s" % (build.lines(), _text(s))
        first = list(build.lines())
        _f9_project(s)
        assert _says_nothing_to_build(s), _text(s)
        _intact(s, "F9 twice with a shipped library")
    ars = [l for l in build.lines() if l.startswith("ar ")]
    assert len(build.compiles()) == 3, build.lines()
    assert ars and ars[0].startswith("ar -cr") and "had-evil=0" in ars[0], ars
    assert all("had-evil=0" in l for l in ars), ars
    assert build.lines() == first, build.lines()
