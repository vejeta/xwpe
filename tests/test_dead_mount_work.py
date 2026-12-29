"""Work the user asks for on a folder that stopped answering (a dead network mount): opening a file, and starting with
one or with a project of it.  The editor goes on taking keys and says once what it left.

The folder is the FUSE folder of tests/deadfs.py, as in tests/test_dead_mount.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount_work.py
"""
import pytest

pytest.importorskip("pyte")

from test_dead_mount import (ALT_X, END_DEADLINE_S, ESC, F3, _editor_over_dead_mount, _ended_with, _screen,  # noqa: E402
                             _session, _type_into, dead_mount)
from wpe_driver import wait_screen  # noqa: E402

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
