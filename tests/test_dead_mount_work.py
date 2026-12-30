"""Work the user asks for on a folder that stopped answering (a dead network mount): opening a file, and starting with
one or with a project of it.  The editor goes on taking keys and says once what it left.

The folder is the FUSE folder of tests/deadfs.py, as in tests/test_dead_mount.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount_work.py
"""
import os

import pytest

pytest.importorskip("pyte")

import host_git  # noqa: E402
from host_tools import needs  # noqa: E402
from procinfo import command_line, descendants  # noqa: E402
from test_dead_mount import (ALT_WINDOW, ALT_X, ASSISTANT_DEADLINE_S, CHILDREN_A_FOLDER, END_DEADLINE_S,  # noqa: E402
                             ESC, F3, F9, LONG_LIFE_S, PAST_ASKED_AGAIN_S, _ask_the_assistant,
                             _assistant_in_the_project, _editor_over_dead_mount, _editor_over_python_files,
                             _ended_with, _hang_up, _mount_anew, _running, _screen, _session, _trace, _type_into,
                             dead_mount)
from wpe_driver import ALT, WpeSession,wait_screen, wait_until  # noqa: E402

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


def _git_project_over(tmp_path, tracked):
    """A repository in the working folder; with @tracked its index names a file of the folder that is mounted."""
    def git(*words):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tmp_path), *words], check=True)

    names = ["keep.txt"] + (["mnt/a.txt"] if tracked else [])
    for name in names:
        (tmp_path / name).write_text("kept\n")
    (tmp_path / "job.py").write_text("open('go').read()\nopen('made', 'w').close()\n")
    os.mkfifo(str(tmp_path / "go"))
    git("init", "-q")
    git("add", *names)
    git("commit", "-qm", "one")


@dead_mount
@needs("git")
@pytest.mark.parametrize("contain", ["none", ""], ids=["bare", "sandbox"])
@pytest.mark.parametrize("tracked", [False, True], ids=["untracked", "tracked"])
@pytest.mark.parametrize("dies", ["before", "during"])
def test_the_assistant_in_a_git_project_with_a_dead_mount(tmp_path, monkeypatch, dies, tracked, contain):
    """git slept in the mount until the tool limit of ten minutes.  Now the command runs, the folder is named, the
    question of the review comes and he types on.  With the folder dead before the run the review lists the new file;
    with one that died under the command git's checkpoint cannot be compared, and the review is kept."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, tracked)
    env = _assistant_in_the_project(tmp_path, "python3 job.py", contain)
    with _session(tmp_path, "local.txt", env=env) as w:
        _type_into(w, "ONE")
        if dies == "before":
            flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        if dies == "during":
            flag.touch()
        (tmp_path / "go").write_text("")
        assert wait_until(w, lambda: "agent question waits for the user" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the review's question"), _screen(w) + _trace(tmp_path)[-3000:]
        said = "checkpoint through git not run" if dies == "before" else "changeset git not read"
        assert any(line.startswith(said) and "mnt is not answering" in line
                   for line in _trace(tmp_path).splitlines()), _trace(tmp_path)[-3000:]
        assert not [pid for pid in descendants(w.proc.pid) if (command_line(pid) or "").startswith("git ")]
        w.goes_to_questions = False                   # he works on in his file
        w.key(ESC, delay=1.0)                         # "later"
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


def _question_waits(w, tmp_path):
    return wait_until(w, lambda: "agent question waits for the user" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                      what="the review's question")


@dead_mount
@needs("git")
def test_the_review_is_read_again_when_the_folder_is_back(tmp_path, monkeypatch):
    """The folder died under the command, so git was not asked.  It answers again, though what was asked of it
    before never gets an answer: Alt-A O then lists what the run did, and r puts his text back from git."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, False)
    (tmp_path / "job.py").write_text("open('go').read()\nopen('keep.txt', 'w').write('by the run')\n")
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        flag.touch()
        (tmp_path / "go").write_text("")
        assert _question_waits(w, tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        assert wait_until(w, lambda: "changeset review stays" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the review that could not be read"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        w._read_for(PAST_ASKED_AGAIN_S, 0)
        w.key(ALT.AI)
        w.key("o")
        assert wait_screen(w, "keep.txt:1: [AI] +1 -1", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key("r")
        assert wait_until(w, lambda: (tmp_path / "keep.txt").read_text() == "kept\n", ASSISTANT_DEADLINE_S,
                          what="his text back"), _screen(w)
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@needs("git")
def test_a_mount_inside_a_dead_one_does_not_hold_the_review(tmp_path, monkeypatch):
    """A second folder is mounted inside the one that dies: even a look at its name sleeps in the first."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S, also=("mnt/d1",))
    _git_project_over(tmp_path, False)
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        flag.touch()
        (tmp_path / "go").write_text("")
        assert _question_waits(w, tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        w.key(ESC, delay=1.0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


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
