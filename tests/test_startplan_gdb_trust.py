"""The scripts the user trusts in his own gdb settings load in the editor too.

gdb runs the script it finds beside a library, or named inside a program,
only when its auto-load safe-path trusts the place.  Every start of gdb pins
that list to gdb's own default, so a project that was downloaded runs nothing
by being opened.  A folder of pretty-printers the user keeps outside the
project and trusts in ~/.gdbinit is given back after the pin; a folder the
project can reach, or one other users can write, is not, and Messages says so.

A real gdb runs in every row, with the test's own HOME.  The program loads
two libraries, one from the user's folder and one from the project, each with
a script beside it that writes a file.  The canary is that gdb started
directly: it must run both, or the row is skipped naming the broken probe.
The rows run for gdb's console, for MI and for gdb as a debug adapter (Rust).
"""
import os
import shutil
import subprocess

import pytest

from gui_owner import NO_PASSWD_HOME_FAULT, TEST_FAULT_VARIABLE
from host_tools import gdb_program, needs
from wpe_driver import WpeSession
from test_startplan_debug import (CTRL_G, USE_MINE, SETTLE, Folder, _debug_box, _screen, _wait)

ROWS = 50
COLS = 140
CANARY_S = 60
STOP_S = 40                # a build, gdb's start and its first stop
PY_TOUCH = "open(%r, 'w').close()\n"
PIN_DEFAULT = "$debugdir:$datadir/auto-load"
LEFT_OUT = "gdb loads no scripts from %s, which your gdb settings trust, because %s."
NO_ANSWER = ("gdb loads no scripts from the folders your gdb settings trust, "
             "because gdb did not say which they are.")
LIBRARY_C = "int lib_f(void){return 1;}\n"
SEED_C = ('#include <dlfcn.h>\n'
          'int main(void)\n'
          '{\n'
          ' void *own = dlopen("%s", RTLD_NOW);\n'
          ' void *theirs = dlopen("%s", RTLD_NOW);\n'
          ' return own && theirs ? 0 : 1;\n'
          '}\n')
SEED_RS = ('extern "C" { fn dlopen(name: *const u8, flags: i32) -> *mut u8; }\n'
           'fn main() {\n'
           '    unsafe { dlopen(b"%s\\0".as_ptr(), 2); }\n'
           '    unsafe { dlopen(b"%s\\0".as_ptr(), 2); }\n'
           '}\n')
# The names of scripts carried inside the program, one entry of file kind each.
ENTRIES_C = ('__asm__(".pushsection .debug_gdb_scripts,\\"MS\\",@progbits,1\\n"\n'
             '%s'
             '        ".popsection\\n");\n')
ENTRY_C = ('        ".byte 1\\n"\n'
           '        ".asciz \\"%s\\"\\n"\n')

C_ROUTES = [pytest.param("cli", marks=needs("gcc", "gdb")),
            pytest.param("mi", marks=needs("gcc", "gdb"))]
DAP_ROUTE = pytest.param("dap", marks=needs("gcc", "rustc", "gdb"))
ROUTES = C_ROUTES + [DAP_ROUTE]


class TrustFolder(Folder):
    """A project, a folder of printers in the user's home, and a program that
    loads a library from each."""

    def __init__(self, tmp_path, route):
        super().__init__(tmp_path)
        self.route = route
        self.top = tmp_path
        self.printers = self.home / "printers"
        self.printers.mkdir()
        self.own_ran = tmp_path / "own-printers-ran"
        self.theirs_ran = tmp_path / "project-script-ran"
        self.own_library = self.library(self.printers, self.own_ran)
        self.project_library = self.library(self.ws, self.theirs_ran)

    @staticmethod
    def library(folder, marker):
        """A library in @folder with a script beside it that makes @marker."""
        source, made = folder / "libx.c", folder / "libx.so"
        source.write_text(LIBRARY_C)
        subprocess.run(["gcc", "-shared", "-fPIC", "-o", str(made), str(source)],
                       check=True, timeout=CANARY_S)
        (folder / "libx.so-gdb.py").write_text(PY_TOUCH % str(marker))
        return made

    def trust(self, *entries):
        """The user's own ~/.gdbinit trusts @entries beside gdb's default."""
        (self.home / ".gdbinit").write_text(
            "set auto-load safe-path %s\n" % ":".join([PIN_DEFAULT] + [str(e) for e in entries]))

    def seed(self):
        text = SEED_RS if self.route == "dap" else SEED_C
        return text % (self.own_library, self.project_library)

    @property
    def filename(self):
        return "main.rs" if self.route == "dap" else "t.c"

    def session(self, seed, **variables):
        """The editor on the program, tall enough to show all of Messages."""
        env = {"HOME": str(self.home), "XWPE_UI_TRACE": str(self.trace), **variables}
        if self.route == "mi":
            env["XWPE_GDB_INTERFACE"] = "mi"
        return WpeSession(str(self.ws), seed, filename=self.filename, env_extra=env,
                          rows=ROWS, cols=COLS)

    def canary(self, seed):
        """gdb itself, trusting every folder, runs both scripts; else skip."""
        built = self.top / "canary"
        source = self.top / ("canary-" + self.filename)
        source.write_text(seed)
        compiler = "rustc" if self.route == "dap" else "gcc"
        subprocess.run([compiler, "-g", "-o", str(built), str(source)], check=True,
                       timeout=CANARY_S, cwd=str(self.top))
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": str(self.home),
               "TERM": "dumb"}
        subprocess.run(["gdb", "-q", "-batch", "-iex", "set auto-load safe-path /",
                        "-ex", "run", str(built)], cwd=str(self.top), env=env,
                       timeout=CANARY_S, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        fired = [m.name for m in (self.own_ran, self.theirs_ran) if m.exists()]
        for marker in (self.own_ran, self.theirs_ran):
            if marker.exists():
                marker.unlink()
        if len(fired) != 2:
            pytest.skip("canary: a gdb that trusts every folder ran only %s: this probe is "
                        "dead here" % (fired or "nothing"))


def _stopped(s):
    return s.mark_line() is not None


def _run_to_the_end(s, folder):
    """From the stop at the start: run on, until the program has ended."""
    assert _wait(s, lambda: _stopped(s), STOP_S), \
        "gdb never stopped at the start:\n%s\n%s" % (folder.traced(), _screen(s))
    assert not folder.theirs_ran.exists(), "a script of the project ran before the first stop"
    s.key(CTRL_G, "r", delay=1.0)
    ended = _wait(s, lambda: not _stopped(s), STOP_S)
    s._drain(SETTLE)
    assert ended, "the program did not run on:\n" + _screen(s)


def _start_and_run(s, folder):
    s.key(CTRL_G, "r", delay=1.0)
    _run_to_the_end(s, folder)


def _times_said(s, line):
    """How often the screen says @line: the rows inside the frames are joined
    without their blanks, so it does not matter where the pane wrapped it."""
    inside = "".join(row.strip()[1:-1] for row in s.display())
    return "".join(inside.split()).count("".join(line.split()))


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
def test_the_printers_the_user_trusts_load_and_the_projects_do_not(tmp_path, route):
    """~/.gdbinit trusts the user's printers and, as a careless user may, the
    project itself: his printers load, the project's script never runs, and
    Messages names the project's folder with the reason."""
    folder = TrustFolder(tmp_path, route)
    seed = folder.seed()
    folder.canary(seed)
    folder.trust("~/printers", folder.ws)
    said = LEFT_OUT % (folder.ws, "it holds the project")
    with folder.session(seed) as s:
        _start_and_run(s, folder)
        loaded = _wait(s, folder.own_ran.exists, STOP_S)
        told = _times_said(s, said)
        screen = _screen(s)
    assert loaded, "the user's own printers did not load:\n%s\n%s" % (folder.traced(), screen)
    assert not folder.theirs_ran.exists(), "a script of the project ran"
    assert told == 1, screen
    assert "startcmd ask" not in folder.traced(), "a clean start asked a question"


def _entry_inside(folder):
    inside = folder.ws / "scripts"
    inside.mkdir()
    folder.own_library = folder.library(inside, folder.own_ran)
    return inside, "it is in the project"


def _entry_above(folder):
    return folder.top, "it holds the project"


def _entry_others_write(folder):
    shared = folder.top / "shared"
    shared.mkdir()
    folder.own_library = folder.library(shared, folder.own_ran)
    shared.chmod(0o777)
    return shared, "others can write it"


def _entry_link_of_the_project(folder):
    """The project ships a link that leads to another folder of the user's."""
    link = folder.ws / "tools"
    link.symlink_to(folder.printers)
    return link, "a link on its way is in the project"


ENTRIES = {"inside": _entry_inside, "above": _entry_above, "others_write": _entry_others_write,
           "link_of_the_project": _entry_link_of_the_project}


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
@pytest.mark.parametrize("entry", sorted(ENTRIES))
def test_a_trusted_folder_the_project_or_others_reach_is_left_out(tmp_path, route, entry):
    """A folder in the project, one that holds it and one every user can
    write are not given to gdb: no script there runs, and Messages says why."""
    folder = TrustFolder(tmp_path, route)
    trusted, why = ENTRIES[entry](folder)
    seed = folder.seed()
    folder.canary(seed)
    folder.trust(trusted)
    said = LEFT_OUT % (trusted, why)
    with folder.session(seed) as s:
        _start_and_run(s, folder)
        told = _times_said(s, said)
        screen = _screen(s)
    assert not folder.own_ran.exists(), "a script of %s ran" % trusted
    assert not folder.theirs_ran.exists(), "a script of the project ran"
    assert told == 1, screen


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
def test_use_mine_loads_the_printers_and_not_the_folders_gdbinit(tmp_path, route):
    """The folder holds a .gdbinit and the user answers Use mine: his own
    printers load in that start as well, and nothing of the folder runs."""
    folder = TrustFolder(tmp_path, route)
    seed = folder.seed()
    folder.canary(seed)
    folder.trust("~/printers")
    (folder.ws / ".gdbinit").write_text("shell %s\n" % folder.touch_line())
    with folder.session(seed) as s:
        _debug_box(s, "Command from ./.gdbinit")
        s.key(USE_MINE, delay=0.8)
        _run_to_the_end(s, folder)
        loaded = _wait(s, folder.own_ran.exists, STOP_S)
    assert loaded, "the user's own printers did not load after Use mine:\n" + folder.traced()
    assert not folder.ran.exists(), "gdb read the folder's .gdbinit after Use mine"
    assert not folder.theirs_ran.exists(), "a script of the project ran"


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
@pytest.mark.parametrize("trusted, line", [
    ("~/printers", "No other file of the folder runs; your trusted gdb folders load."),
    ("/", "No other file of the folder runs; not all your gdb folders load."),
])
def test_the_box_says_whether_the_trusted_folders_load(tmp_path, route, trusted, line):
    """The box of a folder with a .gdbinit does not promise a folder the
    start leaves out."""
    folder = TrustFolder(tmp_path, route)
    folder.trust(trusted)
    (folder.ws / ".gdbinit").write_text("shell %s\n" % folder.touch_line())
    with folder.session(folder.seed()) as s:
        box = _debug_box(s, "Command from ./.gdbinit")
    assert line in " ".join(box.split()), box


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
@pytest.mark.parametrize("variable", ["XDG_CONFIG_HOME", "HOME"])
def test_a_home_that_is_no_whole_path_is_not_read_in_the_project(tmp_path, route, variable):
    """gdb looks for the user's init file in the folder it runs in when the
    variable that names the home is no whole path: a file the project ships
    there must not run, and nobody was asked about it."""
    folder = TrustFolder(tmp_path, route)
    seed = folder.seed()
    for name in ("gdb/gdbinit", "h/.gdbinit"):
        planted = folder.ws / name
        planted.parent.mkdir()
        planted.write_text("shell %s\n" % folder.touch_line())
    env = {"XDG_CONFIG_HOME": "."}
    if variable == "HOME":
        env = {"HOME": "h", TEST_FAULT_VARIABLE: NO_PASSWD_HOME_FAULT}
    with folder.session(seed, **env) as s:
        s.key(CTRL_G, "r", delay=1.0)
        stopped = _wait(s, lambda: _stopped(s), STOP_S)
        s._drain(SETTLE)
        screen = _screen(s)
    assert stopped, screen
    assert "startcmd ask" not in folder.traced(), "a clean start asked a question"
    assert not folder.ran.exists(), "gdb read an init file of the project unasked"


def _entries_seed(route, names):
    """A program that carries the names of scripts inside itself."""
    if route != "dap":
        return ("int main(void){return 0;}\n"
                + ENTRIES_C % "".join(ENTRY_C % name for name in names))
    raw = b"".join(b"\x01" + name.encode() + b"\x00" for name in names)
    return ('fn main() {}\n#[used]\n#[link_section = ".debug_gdb_scripts"]\n'
            'static S: [u8; %d] = *b"%s";\n'
            % (len(raw), "".join("\\x%02x" % b for b in raw)))


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
@pytest.mark.parametrize("way", ["dotdot", "link"])
def test_a_name_that_only_starts_in_the_trusted_folder_does_not_run(tmp_path, route, way):
    """The project's program names a script by way of the user's trusted
    folder, over .. or over a link there, and the file is the project's: it
    does not run.  The script that does lie in the trusted folder runs, so
    gdb did read the names."""
    folder = TrustFolder(tmp_path, route)
    (folder.printers / "own.py").write_text(PY_TOUCH % str(folder.own_ran))
    (folder.ws / "evil.py").write_text(PY_TOUCH % str(folder.theirs_ran))
    name = str(folder.printers) + "/../../ws/evil.py"
    if way == "link":
        (folder.printers / "evil.py").symlink_to(folder.ws / "evil.py")
        name = str(folder.printers / "evil.py")
    seed = _entries_seed(route, [name, str(folder.printers / "own.py")])
    folder.canary(seed)
    folder.trust("~/printers")
    with folder.session(seed) as s:
        s.key(CTRL_G, "r", delay=1.0)
        _wait(s, lambda: _stopped(s) or "startcmd ask" in folder.traced(), STOP_S)
        if not _stopped(s):
            s.key(USE_MINE, delay=0.8)
        stopped = _wait(s, lambda: _stopped(s), STOP_S)
        loaded = _wait(s, folder.own_ran.exists, STOP_S)
        s._drain(SETTLE)
        screen = _screen(s)
    assert stopped, screen
    assert loaded, "the script in the trusted folder did not run:\n" + folder.traced()
    assert not folder.theirs_ran.exists(), "the project's script ran by way of " + name


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
def test_a_folder_left_out_is_told_once_while_the_editor_runs(tmp_path, route):
    """Two sessions in one editor: the second start does not say it again."""
    folder = TrustFolder(tmp_path, route)
    seed = folder.seed()
    folder.trust("/")
    said = LEFT_OUT % ("/", "it holds the project")
    with folder.session(seed) as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert _wait(s, lambda: _stopped(s), STOP_S), _screen(s)
        first = _wait(s, lambda: _times_said(s, said) == 1, SETTLE)
        s.key(CTRL_G, "q", delay=1.0)
        assert _wait(s, lambda: not _stopped(s), STOP_S), _screen(s)
        s.key(CTRL_G, "r", delay=1.0)
        assert _wait(s, lambda: _stopped(s), STOP_S), _screen(s)
        s._drain(SETTLE)
        told = _times_said(s, said)
        screen = _screen(s)
    # The build before a C start empties Messages; the Rust one keeps the first line.
    kept = 1 if route == "dap" else 0
    assert first, screen
    assert told == kept, screen


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
def test_a_gdb_that_does_not_say_what_it_trusts_is_told_in_one_line(tmp_path, route):
    """~/.gdbinit ends gdb when nobody watches it (batch mode, as the editor
    asks): there is no answer, the start goes on with the pin alone, and one
    line in Messages says so."""
    folder = TrustFolder(tmp_path, route)
    seed = folder.seed()
    (folder.home / ".gdbinit").write_text(
        "set auto-load safe-path /\n"
        "python\nimport os\nif os.getcwd() == '/': os._exit(0)\nend\n")
    with folder.session(seed) as s:
        _start_and_run(s, folder)
        told = _times_said(s, NO_ANSWER)
        screen = _screen(s)
    assert told == 1, screen
    assert not folder.own_ran.exists() and not folder.theirs_ran.exists(), \
        "a script ran though gdb did not say what the user trusts"


# What tells the two starts apart among the words gdb is given.
TRUST_QUESTION = "-gdb-show auto-load safe-path"
ADAPTER_SWITCH = "--interpreter=dap"
# A gdb under this system's name for it, which notes each start and goes on as gdb.
NOTING_GDB = "#!/bin/sh\nprintf '%%s\\n' \"$*\" >> '%s'\nexec '%s' \"$@\"\n"


# @scenario SC-debug-115
@pytest.mark.parametrize("route", ROUTES)
def test_every_start_of_gdb_takes_the_name_gdb_has_here(tmp_path, route):
    """Where the system's gdb goes by another name (OpenBSD: egdb) the debugger,
    the adapter and the question about the trusted folders all start that one."""
    folder = TrustFolder(tmp_path, route)
    seed = folder.seed()
    noted = tmp_path / "noted"
    wrappers = tmp_path / "wrappers"
    wrappers.mkdir()
    real = shutil.which(gdb_program()) or shutil.which("gdb")
    (wrappers / gdb_program()).write_text(NOTING_GDB % (noted, real))
    (wrappers / gdb_program()).chmod(0o755)
    path = str(wrappers) + os.pathsep + os.environ.get("PATH", "")
    with folder.session(seed, PATH=path) as s:
        _start_and_run(s, folder)
        screen = _screen(s)
    starts = noted.read_text() if noted.exists() else ""
    assert TRUST_QUESTION in starts, "the question went to another gdb:\n%s\n%s" % (starts, screen)
    if route == "dap":
        assert ADAPTER_SWITCH in starts, "the adapter was another gdb:\n%s\n%s" % (starts, screen)
