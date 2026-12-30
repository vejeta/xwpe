"""Work the user asks for on a folder that stopped answering (a dead network mount): opening a file, and starting with
one or with a project of it.  The editor goes on taking keys and says once what it left.

The folder is the FUSE folder of tests/deadfs.py, as in tests/test_dead_mount.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount_work.py
"""
import pytest

pytest.importorskip("pyte")

from host_tools import needs  # noqa: E402
from test_dead_mount import (ALT_WINDOW, ALT_X, CHILDREN_A_FOLDER, END_DEADLINE_S, ESC, F3, F9,  # noqa: E402
                             PAST_ASKED_AGAIN_S, _editor_over_dead_mount, _editor_over_python_files, _ended_with,
                             _mount_anew, _screen, _session, _type_into, dead_mount)
from wpe_driver import WpeSession, wait_screen  # noqa: E402

SILENT = "not answering"


def _refusal_read_and_closed(w):
    """The box that names the folder is there, and Esc closes it."""
    assert wait_screen(w, SILENT, END_DEADLINE_S), _screen(w)
    w.key(ESC, delay=0.5)
    assert SILENT not in _screen(w), _screen(w)


def _leave(w):
    w.key(ALT_X)
    w.key("n")
    assert _ended_with(w) == 0, _screen(w)


@dead_mount
def test_open_a_file_of_a_dead_mount(tmp_path, monkeypatch):
    """The name typed in the File Manager: the text that is open stays and takes letters."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt") as w:
        _type_into(w, "ONE")
        flag.touch()
        w.key(F3, delay=3)
        w.key(str(tmp_path / "mnt" / "a.txt"), delay=0.5)
        w.key("\r")
        _refusal_read_and_closed(w)
        w.key(ESC, delay=0.5)
        w.key("TWO", delay=0.5)
        assert "ONETWO" in _screen(w), _screen(w)
        _leave(w)


@dead_mount
@pytest.mark.parametrize("args", [(), ("local.txt",)], ids=["alone", "beside_a_local_file"])
def test_start_with_a_file_of_a_dead_mount(tmp_path, monkeypatch, args):
    """The screen stayed empty and no key was taken."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    flag.touch()
    with _session(tmp_path, "mnt/a.txt", args) as w:
        _refusal_read_and_closed(w)
        if args:
            _type_into(w, "ONE")
            _leave(w)
        else:
            w.key(ALT_X)
            assert _ended_with(w) == 0, _screen(w)


WORKS = {"make": F9, "run": "\x1b[20;5~", "debugger": "\x07r"}
WORKED = {"make": "Success", "run": "Return-Code: 0", "debugger": "Starting program"}
C_TEXT = "int main(void) { return 0; }"


def _type_beside(w):
    """The local window, number 2 beside the one of the mount, takes letters."""
    w.key(ALT_WINDOW % 2, delay=0.5)
    w.key("ONE", delay=0.5)
    assert "ONE" in _screen(w), _screen(w)


@dead_mount
@needs("gcc", "gdb")
@pytest.mark.parametrize("work", sorted(WORKS))
def test_build_and_run_a_file_of_a_dead_mount(tmp_path, monkeypatch, work):
    """The editor slept in a look at the source.  F9 builds the file when the folder answers again."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/t.c",), C_TEXT)
    with _session(tmp_path, "local.txt", ("mnt/t.c",), {"XWPE_TEST_TOOLS": "unshare gcc gdb"}) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        assert "int main" in _screen(w), _screen(w)
        flag.touch()
        w.key(WORKS[work])
        _refusal_read_and_closed(w)
        _type_beside(w)
        flag.unlink()
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F9)
        assert wait_screen(w, "Success", END_DEADLINE_S), _screen(w)
        _leave(w)


@dead_mount
@needs("gcc", "gdb")
@pytest.mark.parametrize("work", sorted(WORKS))
def test_build_and_run_a_local_file_beside_one_of_a_dead_mount(tmp_path, monkeypatch, work):
    """Only the window behind it is of the dead mount: the local program is built, run and debugged."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/t.c",), C_TEXT)
    with WpeSession(str(tmp_path), C_TEXT + "\n", filename="near.c", args=("mnt/t.c",), cols=100,
                    env_extra={"XWPE_TEST_TOOLS": "unshare gcc gdb"}) as w:
        assert "near.c" in _screen(w), _screen(w)
        flag.touch()
        w.key(WORKS[work])
        assert wait_screen(w, WORKED[work], END_DEADLINE_S), _screen(w)
        _type_beside(w)


@dead_mount
@needs("gcc")
def test_build_again_after_the_mount_was_made_anew(tmp_path, monkeypatch):
    """F9 pressed many times at a folder that hangs, then the folder is mounted anew: F9 builds."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/t.c",), C_TEXT)
    with _session(tmp_path, "local.txt", ("mnt/t.c",), {"XWPE_TEST_TOOLS": "unshare gcc"}) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER + 1):
            w.key(F9)
            _refusal_read_and_closed(w)
        _mount_anew(w, flag)
        w._read_for(PAST_ASKED_AGAIN_S, 0)           # the product's own ten seconds, not to be stretched
        w.key(F9)
        assert wait_screen(w, "Success", END_DEADLINE_S), _screen(w)
        _leave(w)


@dead_mount
def test_start_where_the_project_is_on_a_dead_mount(tmp_path, monkeypatch):
    """The folder's own xwperc names a project of the mount: it is not opened, and the file named is."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "xwperc").write_text("[Programming]\nProject : %s\n" % (tmp_path / "mnt" / "demo.prj"))
    flag.touch()
    with _session(tmp_path, "local.txt") as w:
        _refusal_read_and_closed(w)
        _type_into(w, "ONE")
        _leave(w)
