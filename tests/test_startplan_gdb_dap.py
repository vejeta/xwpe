"""gdb speaking DAP reads the program's folder's ./.gdbinit, so the box lists
it and asks; "Use mine" starts gdb with none of the folder's files.

A Rust program is debugged through `gdb --interpreter=dap`, started in the
program's folder.  A folder that holds a ./.gdbinit gets the question every
debug start gets: Run it lets gdb read the file, Use mine starts gdb with
`-iex "set auto-load local-gdbinit off"` and `-iex` with gdb's own
auto-load safe-path.  Those run after the user's ~/.gdbinit and before the
folder's file, so the folder's file never runs, nor do the scripts beside the
program or the one rustc names, and the user's own ~/.gdbinit still does.

HOME is the test's own and its ~/.gdbinit widens gdb's auto-load trust to
every folder and runs a command of its own, so a gdb that is not told to
leave the folder alone fires the folder's marker.  The canary is the real
gdb started directly in the folder with that HOME: it must fire both
markers, or the row is skipped naming the broken probe.
"""
import os
import subprocess

import pytest

import engine_guard
from host_tools import needs
from mode_premise import file_mode_is_obeyed
from wpe_driver import WpeSession, wait_screen
from test_startplan_debug import (CTRL_G, ENTER, ESC, RUN_IT, USE_MINE, RAN_WAIT,
                                  SETTLE, BOX_WAIT, GDB_SESSION_MARK, Folder, _debug_box,
                                  _own_line_joined, _error_box_text, _plan_lines,
                                  _said_in_error_box, _screen, _wait)

pytestmark = needs("rustc", "gdb")

CANARY_S = 40
STOP_S = 40                # rustc, gdb's start and the program's end
SEED_RS = "fn main() {\n    println!(\"hi\");\n}\n"
HOME_INIT = "set auto-load safe-path /\n" + GDB_SESSION_MARK
OWN_WORDS = "gdb with none of the folder's files"
PY_TOUCH = "open(%r, 'w').close()\n"
CHANGED_WORDS = "changed while the question"
# What else of the folder gdb would load: the scripts beside the program, and
# the one rustc names in the program's .debug_gdb_scripts section.
PLANTED = {"beside_py": ("main.dbg-gdb.py", PY_TOUCH),
           "beside_gdb": ("main.dbg-gdb.gdb", "shell touch %s\n"),
           "rust_printers": ("gdb_load_rust_pretty_printers.py", PY_TOUCH)}
BOX_TITLE = "Command from ./.gdbinit"


class DapFolder(Folder):
    """A start folder holding main.rs and a ./.gdbinit that touches a marker,
    and a HOME whose ~/.gdbinit trusts every folder and touches its own."""

    def __init__(self, tmp_path):
        super().__init__(tmp_path)
        self.home_ran = tmp_path / "home-ran"
        (self.home / ".gdbinit").write_text(HOME_INIT % self.home_ran)
        (self.ws / ".gdbinit").write_text("shell %s\n" % self.touch_line())

    def session(self, seed=SEED_RS, filename="main.rs", size=None):
        if size is None:
            return super().session(filename, seed)
        env = {"HOME": str(self.home), "XWPE_UI_TRACE": str(self.trace)}
        return WpeSession(str(self.ws), seed, filename=filename, env_extra=env,
                          cols=size[0], rows=size[1])

    def trust_nothing(self):
        """The user's own ~/.gdbinit trusts no folder."""
        (self.home / ".gdbinit").write_text(GDB_SESSION_MARK % self.home_ran)

    def canary(self):
        """The real gdb started in the folder fires both markers, or skip."""
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": str(self.home),
               "TERM": "dumb"}
        subprocess.run(["gdb", "-q", "-batch"], cwd=str(self.ws), env=env, timeout=CANARY_S,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        fired = self.ran.exists() and self.home_ran.exists()
        for marker in (self.ran, self.home_ran):
            if marker.exists():
                marker.unlink()
        if not fired:
            pytest.skip("canary: a gdb started directly in the folder did not fire the "
                        "folder's marker and the user's own: this probe is dead here")


# @scenario SC-debug-115
def test_gdb_dap_use_mine_leaves_the_folders_gdbinit_alone(tmp_path):
    """The box lists ./.gdbinit and offers Use mine, named for what it does;
    Use mine starts gdb, the user's own ~/.gdbinit runs, the folder's never."""
    folder = DapFolder(tmp_path)
    folder.canary()
    with folder.session() as s:
        box = _debug_box(s, BOX_TITLE)
        rows = s.display()
        buttons = [r for r in box.splitlines() if "Use mine" in r and "Cancel" in r]
        assert buttons and "Run it" in buttons[0], box
        s.key(USE_MINE, delay=0.8)
        started = _wait(s, folder.home_ran.exists, STOP_S)
        s._drain(SETTLE * 2)
    assert OWN_WORDS in _own_line_joined(rows), box
    assert started, "gdb never started after Use mine:\n" + folder.traced()
    assert not folder.ran.exists(), "gdb read the folder's ./.gdbinit after Use mine"


# @scenario SC-debug-115
@pytest.mark.parametrize("route", sorted(PLANTED))
def test_gdb_dap_use_mine_keeps_out_the_scripts_gdb_would_load(tmp_path, route):
    """With a user's ~/.gdbinit that trusts every folder, a script beside the
    program or the one rustc names would load: Use mine starts gdb without
    them, and the user's own ~/.gdbinit still runs."""
    folder = DapFolder(tmp_path)
    name, text = PLANTED[route]
    planted = tmp_path / ("planted-" + route)
    (folder.ws / name).write_text(text % str(planted))
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        s.key(USE_MINE, delay=0.8)
        started = _wait(s, folder.home_ran.exists, STOP_S)
        s._drain(SETTLE * 2)
    assert started, "gdb never started after Use mine:\n" + folder.traced()
    assert not planted.exists(), "gdb loaded %s after Use mine" % name
    assert not folder.ran.exists(), "gdb read the folder's ./.gdbinit after Use mine"


def _plant(folder, route):
    """Put the script of @route in the folder; return the marker it touches."""
    name, text = PLANTED[route]
    marker = folder.home.parent / ("planted-" + route)
    (folder.ws / name).write_text(text % str(marker))
    return marker


# @scenario SC-debug-115
@pytest.mark.parametrize("route", sorted(PLANTED))
@pytest.mark.parametrize("with_gdbinit", [True, False])
def test_gdb_dap_the_box_names_the_scripts_run_it_would_run(tmp_path, route, with_gdbinit):
    """A script beside the program, or the one rustc names, is listed and
    asked about, with or without a ./.gdbinit in the folder; the question
    names it, and Run it is what runs it."""
    folder = DapFolder(tmp_path)
    if not with_gdbinit:
        (folder.ws / ".gdbinit").unlink()
    marker = _plant(folder, route)
    name = PLANTED[route][0]
    with folder.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        asked = _wait(s, lambda: any(name in l for l in _plan_lines(folder)), BOX_WAIT)
        screen = _screen(s)
        s.key(RUN_IT, delay=0.8)
        ran = _wait(s, marker.exists, STOP_S)
    assert asked, "the box did not name %s:\n%s" % (name, screen)
    assert ran, "Run it did not run the script it showed:\n" + folder.traced()


# @scenario SC-debug-115
def test_gdb_dap_an_ordinary_rust_program_asks_nothing(tmp_path):
    """rustc names a script in every program it makes, and the file is not
    in the folder: nothing would load, so nothing is listed or asked."""
    folder = DapFolder(tmp_path)
    (folder.ws / ".gdbinit").unlink()
    with folder.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        started = _wait(s, folder.home_ran.exists, STOP_S)
        s._drain(SETTLE)
    assert started, "gdb never started:\n" + folder.traced()
    assert "startcmd ask" not in folder.traced(), folder.traced()


# @scenario SC-debug-115
def test_gdb_dap_a_gdbinit_changed_while_the_box_is_open_does_not_run(tmp_path):
    """gdb reads ./.gdbinit itself when it starts: a file edited after the
    box showed it is not what the user chose, so the start is refused."""
    folder = DapFolder(tmp_path)
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        (folder.ws / ".gdbinit").write_text("shell %s\n# changed\n" % folder.touch_line())
        s.key(RUN_IT, delay=0.8)
        said = _said_in_error_box(s, folder, CHANGED_WORDS, BOX_WAIT)
        screen = _screen(s)
        s._drain(SETTLE)
    assert not folder.ran.exists(), "the changed file ran"
    assert said, "the refusal was not said to the user:\n" + screen
    assert ".gdbinit" in " ".join(screen.split()), screen


def _embedded_seed(entry):
    """A Rust program carrying one .debug_gdb_scripts entry of file kind."""
    raw = b"\x01" + entry.encode() + b"\x00"
    literal = "".join("\\x%02x" % b for b in raw)
    return ('fn main() {}\n#[used]\n#[link_section = ".debug_gdb_scripts"]\n'
            'static S: [u8; %d] = *b"%s";\n' % (len(raw), literal))


# @scenario SC-debug-115
@pytest.mark.parametrize("entry", ["/nowhere/emb.py", "~/../ws/emb.py"])
def test_gdb_dap_an_embedded_name_gdb_retries_below_the_folder_does_not_run(tmp_path, entry):
    """The section names a script that is not where it says; gdb would look
    below its own folder, or through ~, and find the folder's file.  Nothing
    was shown, so nothing runs, and no question is asked."""
    folder = DapFolder(tmp_path)
    (folder.ws / ".gdbinit").unlink()
    (folder.ws / "nowhere").mkdir()
    for name in ("nowhere/emb.py", "emb.py"):
        (folder.ws / name).write_text(PY_TOUCH % str(tmp_path / "emb-ran"))
    with folder.session(seed=_embedded_seed(entry)) as s:
        s.key(CTRL_G, "r", delay=1.0)
        started = _wait(s, folder.home_ran.exists, STOP_S)
        s._drain(SETTLE * 2)
    assert started, "gdb never started:\n" + folder.traced()
    assert not (tmp_path / "emb-ran").exists(), "the script ran though nothing showed it"
    assert "startcmd ask" not in folder.traced(), folder.traced()


# @scenario SC-debug-115
def test_gdb_dap_a_script_that_appears_while_the_box_is_open_does_not_run(tmp_path):
    """A script beside the program made after the box showed its lines was
    never shown: Run it admits what was shown, so it does not run."""
    folder = DapFolder(tmp_path)
    name, text = PLANTED["beside_py"]
    late = tmp_path / "late-ran"
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        (folder.ws / name).write_text(text % str(late))
        s.key(RUN_IT, delay=0.8)
        ran_gdbinit = _wait(s, folder.ran.exists, STOP_S)
        s._drain(SETTLE * 2)
    assert ran_gdbinit, "Run it did not run what it showed:\n" + folder.traced()
    assert not late.exists(), "a script nobody was shown ran"


# @scenario SC-debug-115
@pytest.mark.parametrize("how", ["longer", "same_length"])
def test_gdb_dap_an_embedded_script_changed_while_the_box_is_open_does_not_run(tmp_path, how):
    """A script the program carries, shown with its lines, edited while the
    box is open, to a longer text or to another text of the very same length:
    the start is refused and says which file."""
    folder = DapFolder(tmp_path)
    (folder.ws / ".gdbinit").unlink()
    emb = tmp_path / "emb-ran"
    first = tmp_path / ("emb-first" if how == "longer" else "emb-rbn")
    (folder.ws / "emb.py").write_text(PY_TOUCH % str(first))
    with folder.session(seed=_embedded_seed("emb.py")) as s:
        s.key(CTRL_G, "r", delay=1.0)
        asked = wait_screen(s, "emb.py", tmo=BOX_WAIT)
        extra = "# changed\n" if how == "longer" else ""
        (folder.ws / "emb.py").write_text(PY_TOUCH % str(emb) + extra)
        s.key(RUN_IT, delay=0.8)
        said = _said_in_error_box(s, folder, CHANGED_WORDS, BOX_WAIT)
        screen = _screen(s)
    assert asked, "the question did not show the script:\n" + screen
    assert said, "the refusal was not said:\n" + screen
    assert not emb.exists(), "the changed script ran"


OVER_THE_LIMIT = 70000      # more than a start-up file is read or kept


# @scenario SC-debug-115
@pytest.mark.parametrize("how", ["over_the_limit", "unreadable"])
def test_gdb_dap_a_listed_file_replaced_by_one_the_box_could_not_show_is_refused(tmp_path, how):
    """The box showed ./.gdbinit whole.  While it was open the file became
    one longer than the limit, or one the editor may not read: nothing the
    user saw is what gdb would read, so the start is refused."""
    folder = DapFolder(tmp_path)
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        path = folder.ws / ".gdbinit"
        if how == "over_the_limit":
            path.write_text("shell %s\n%s\n" % (folder.touch_line(), "#" * OVER_THE_LIMIT))
        else:
            file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
            path.chmod(0)
        s.key(RUN_IT, delay=0.8)
        said = _said_in_error_box(s, folder, CHANGED_WORDS, BOX_WAIT)
        screen = _screen(s)
        s._drain(SETTLE)
    assert said, "the refusal was not said:\n" + screen
    assert not folder.ran.exists(), "the replaced file ran"


# @scenario SC-debug-115
def test_gdb_dap_run_it_runs_the_file_when_the_users_gdb_trusts_no_folder(tmp_path):
    """The listed file is admitted whatever the user's own safe-path says, so
    the box no longer says gdb runs it only if his settings allow it."""
    folder = DapFolder(tmp_path)
    folder.trust_nothing()
    with folder.session() as s:
        box = _debug_box(s, BOX_TITLE)
        s.key(RUN_IT, delay=0.8)
        ran = _wait(s, folder.ran.exists, STOP_S)
    assert "allow auto-load from this" not in " ".join(box.split()), box
    assert ran, "Run it did not run the file it showed:\n" + folder.traced()


# @scenario SC-debug-115
def test_gdb_dap_run_it_is_offered_at_80x24_with_two_files_listed(tmp_path):
    """The editor's own words keep the rest of the folder out and are not in
    the command shown: Run it is offered however many files are listed, and
    it runs both."""
    folder = DapFolder(tmp_path)
    late = tmp_path / "beside-ran"
    name, text = PLANTED["beside_py"]
    (folder.ws / name).write_text(text % str(late))
    with folder.session(size=(80, 24)) as s:
        box = _debug_box(s, BOX_TITLE)
        buttons = [r for r in box.splitlines() if "Use mine" in r and "Cancel" in r]
        assert buttons and "Run it" in buttons[0], box
        assert "No other file of the folder runs; not all your gdb folders load." in \
            " ".join(box.split()), box
        s.key(RUN_IT, delay=0.8)
        both = _wait(s, lambda: folder.ran.exists() and late.exists(), STOP_S)
    assert both, "Run it did not run both files:\n" + folder.traced()


def _touch_all(folder):
    """Give every file of the folder a new time and the same text."""
    for entry in folder.ws.iterdir():
        if entry.is_file():
            os.utime(str(entry), (1000000, 1000000))


# @scenario SC-debug-115
@pytest.mark.parametrize("kind", ["file", "text"])
def test_gdb_dap_a_new_time_with_the_same_text_is_no_change(tmp_path, kind):
    """The time of a script file, or of the program that carries a script,
    changes while the box is open and the text does not: Run it runs it."""
    folder = DapFolder(tmp_path)
    (folder.ws / ".gdbinit").unlink()
    marker = tmp_path / "emb-ran"
    if kind == "file":
        (folder.ws / "emb.py").write_text(PY_TOUCH % str(marker))
        seed = _embedded_seed("emb.py")
    else:
        raw = b"\x04inline\n" + (PY_TOUCH % str(marker)).encode().rstrip(b"\n") + b"\x00"
        literal = "".join("\\x%02x" % b for b in raw)
        seed = ('fn main() {}\n#[used]\n#[link_section = ".debug_gdb_scripts"]\n'
                'static S: [u8; %d] = *b"%s";\n' % (len(raw), literal))
    with folder.session(seed=seed) as s:
        s.key(CTRL_G, "r", delay=1.0)
        asked = wait_screen(s, "debug_gdb_scripts", tmo=BOX_WAIT)
        _touch_all(folder)
        s.key(RUN_IT, delay=0.8)
        ran = _wait(s, marker.exists, STOP_S)
        screen = _screen(s)
    assert asked, "the question did not show the script:\n" + screen
    assert ran, "a new time with the same text was refused:\n" + screen


# @scenario SC-debug-115
def test_gdb_dap_the_refusal_fits_its_box_with_a_long_folder_name(tmp_path):
    """A long path in the sentence gives way and the words around it stay."""
    folder = DapFolder(tmp_path)
    folder.ws = tmp_path / ("w" * 60) / ("x" * 60)
    folder.ws.mkdir(parents=True)
    (folder.ws / ".gdbinit").write_text("shell %s\n" % folder.touch_line())
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        (folder.ws / ".gdbinit").write_text("shell %s\n# changed\n" % folder.touch_line())
        s.key(RUN_IT, delay=0.8)
        said = _said_in_error_box(s, folder, "so the start was not made", BOX_WAIT)
        text = _error_box_text(s, folder)
    assert said and ".gdbinit" in text and "changed while the question was open" in text, text


# A Rust program that loads the shared library of its folder, and the library.
LIB_SEED_RS = ('extern "C" { fn dlopen(name: *const u8, flags: i32) -> *mut u8; }\n'
               'fn main() { unsafe { dlopen(b"./libx.so\\0".as_ptr(), 2); } }\n')
LIB_SOURCE = "int lib_f(void){return 1;}\n"


def _library_folder(folder):
    """Build libx.so beside main.rs and plant the script gdb finds beside it;
    return the marker the script touches."""
    marker = folder.home.parent / "library-script-ran"
    (folder.ws / "libx.c").write_text(LIB_SOURCE)
    subprocess.run(["gcc", "-shared", "-fPIC", "-o", str(folder.ws / "libx.so"),
                    str(folder.ws / "libx.c")], check=True, timeout=CANARY_S)
    (folder.ws / "libx.so-gdb.py").write_text(PY_TOUCH % str(marker))
    return marker


def _library_canary(folder, marker):
    """The real gdb, running the same program in the same folder with the
    user's HOME, must fire the library's script; else skip naming the probe."""
    (folder.ws / "main.rs").write_text(LIB_SEED_RS)
    subprocess.run(["rustc", "-g", "-o", str(folder.ws / "canary"), str(folder.ws / "main.rs")],
                   check=True, timeout=CANARY_S, cwd=str(folder.ws),
                   env=dict(os.environ, **engine_guard.rust_folders()))
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": str(folder.home),
           "TERM": "dumb"}
    subprocess.run(["gdb", "-q", "-batch", "-ex", "run", str(folder.ws / "canary")],
                   cwd=str(folder.ws), env=env, timeout=CANARY_S,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    fired = marker.exists()
    for name in (marker, folder.home_ran, folder.ws / "canary"):
        if name.exists():
            name.unlink()
    if not fired:
        pytest.skip("canary: a gdb running the program directly did not load the library's "
                    "script: this probe is dead here")


# @scenario SC-debug-115
def test_gdb_dap_a_script_beside_a_library_the_program_loads_does_not_run(tmp_path):
    """The program loads libx.so with dlopen and a script sits beside the
    library.  No box lists it, so after Run it for the folder's ./.gdbinit
    the program runs on and loads the library, and the script never runs."""
    folder = DapFolder(tmp_path)
    marker = _library_folder(folder)
    _library_canary(folder, marker)
    with folder.session(seed=LIB_SEED_RS) as s:
        _debug_box(s, BOX_TITLE)
        s.key(RUN_IT, delay=0.8)
        started = _wait(s, folder.home_ran.exists, STOP_S)
        stopped = _wait(s, lambda: s.mark_line() is not None, STOP_S)     # at main: until then Run is refused
        s.key(CTRL_G, "r", delay=1.0)
        ended = wait_screen(s, "Program exited", tmo=STOP_S)
        s._drain(SETTLE)
        screen = _screen(s)
    assert started and stopped, "gdb never started, or never stopped at main:\n" + folder.traced()
    assert ended, "the program did not run to its end:\n" + screen
    assert not marker.exists(), "the library's script ran though no box listed it"


# @scenario SC-debug-115
def test_gdb_dap_the_own_start_lists_none_of_the_folders_files(tmp_path):
    """The plan Use mine starts lists nothing of the folder: the trace holds
    the folder's ./.gdbinit once, for the plan the box shows."""
    folder = DapFolder(tmp_path)
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        s.key(ESC, delay=0.8)
        s._drain(SETTLE)
    reads = [l for l in folder.traced().splitlines() if "startplan reads " in l]
    assert len(reads) == 1, reads


# @scenario SC-debug-115
def test_gdb_dap_run_it_lets_gdb_read_the_folders_gdbinit(tmp_path):
    """The same box, answered Run it: gdb reads the folder's file."""
    folder = DapFolder(tmp_path)
    folder.canary()
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        s.key(RUN_IT, delay=0.8)
        ran = _wait(s, folder.ran.exists, STOP_S)
        s._drain(SETTLE)
    assert ran, "gdb did not read the folder's ./.gdbinit after Run it:\n" + folder.traced()


# @scenario SC-debug-115
def test_gdb_dap_an_answer_holds_although_the_programs_terminal_has_another_name(tmp_path):
    """gdb is told the program's terminal in its command line.  The box does not name it, and the answer given once
    holds for the next start, whose terminal is another."""
    folder = DapFolder(tmp_path)
    with folder.session() as s:
        box = _debug_box(s, BOX_TITLE)
        s.key(RUN_IT, delay=0.8)
        assert _wait(s, folder.ran.exists, STOP_S), folder.traced()
    assert "inferior-tty" not in box, box
    folder.ran.unlink()
    held = [os.openpty() for _ in range(4)]         # the names the first start had are taken now
    try:
        with folder.session() as s:
            s.key(CTRL_G, "r", delay=1.0)
            assert _wait(s, folder.ran.exists, STOP_S), "the answered .gdbinit did not run again:\n" + _screen(s)
    finally:
        for fds in held:
            os.close(fds[0])
            os.close(fds[1])
    assert folder.traced().count("startcmd ask") == 1, folder.traced()
