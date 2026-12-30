"""A folder that stopped answering (a dead network mount) costs no text and no editor.

The folder is a FUSE folder of tests/deadfs.py, mounted in namespaces of the editor's own: while a flag file is there,
a stat, open or write on it sleeps in the kernel.  A folder that takes no new file (mode 555) stands for one that
refuses the rescue copy.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount.py
"""
import glob
import os
import shlex
import signal
import sys
import termios

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import wpe_driver  # noqa: E402
from crash_rows import CRASH_KEY, CRASH_NOT_FINISHED, CRASHES, TRACE_LINES  # noqa: E402
from test_crash_handler import skip_where_the_crash_cannot_be_made  # noqa: E402
from host_tools import needs  # noqa: E402
from procinfo import command_line, descendants, descriptor_targets, seen_by  # noqa: E402
from test_startplan import Folder  # noqa: E402
from wpe_driver import ALT, CURRENT_LINE_BG, WpeSession, wait_screen, wait_until  # noqa: E402

dead_mount = needs("fact:fuse-mount", "unshare")
refusing_folder = pytest.mark.skipif(os.geteuid() == 0, reason="root writes into a folder of mode 555")

CTRL_W = "\x17"                    # Close the active window
ALT_X = "\x1bx"                    # Quit
F2 = "\x1bOQ"                      # Save
ESC = "\x1b"
ALT_WINDOW = "\x1b%d"              # go to window number %d
DEADFS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "deadfs.py")
TEXT_OF_THE_FILE = "alpha one"
NO_ANSWER = "is not answering"
REFUSED_FOLDER = "Cannot open folder"
RESCUE_LIST = "where-from.txt"
SECOND_SIGNAL_AT_S = 1.3           # later than the second in which it counts as the same request
LONG_NAME = "n" * 253
F3 = "\x1bOR"                      # File Manager
F9 = "\x1b[20~"                    # Make
FIRST_SIGNAL_AT_S = 0.3            # inside the wait for a folder
CHILDREN_A_FOLDER = 3              # asking children a silent folder may have at once
CHILDREN_WHEN_ASKED = 16           # and at most, when the user goes on asking
ASKED_AGAIN_S = 10                 # one more for the user when the newest is this old
PAST_ASKED_AGAIN_S = 10.5          # a wait that is past it
SAVE_EVERY_S = 2.5                 # one refused Save every this long
LONG_LIFE_S = 150                  # a mount of a row that asks for longer than MOUNT_LIFE_S
NO_MORE_TRIES = "asked no more"
REPLACED_ON_DISK = "was replaced on disk"
KILL_AT_S = 0.5                    # inside the wait for a folder, time enough for a local copy
SECOND_SIGNAL_WHILE_COPYING_S = 3.5  # after the question's wait and one copy's, with copies left
NAMED_AT_START = "could not write beside your files"
END_DEADLINE_S = 10                # the editor has closed or ended this long after the key
ASSISTANT_DEADLINE_S = 30          # a run's checkpoint and review, each asking the folder that is silent
HANGUP_DEADLINE_S = 5              # and this long after the terminal is gone
ONE_WAIT_S = 3.5                   # one folder's wait (2 s) and not two
AUTOSAVE_SAID = "Autosave:"
STALL_MS = 800                     # a key held by a folder's wait (2 s) is past the live folder's longest and this
KEY_LOOK_S = 0.05                  # how often a timed key's mark is looked for
PAST_FIRST_PAUSE_S = 5.5           # the autosave leaves a silent folder alone for 5 s the first time
MOUNT_LIFE_S = 40                  # then the folder answers again, so a red row leaves no sleeper
CRASH_FILE_DEADLINE_S = 30         # a slow folder's crash file is whole by then
NUMBERED_FOLDERS = 10000           # the numbered names of rescue folders one process number has (we_write.c)


def _editor_over_dead_mount(tmp_path, monkeypatch, standing_in=None, life=MOUNT_LIFE_S, also=()):
    """A starter named wpe that mounts the folder at tmp_path/mnt and becomes the editor; the flag that kills it.
    With @standing_in, the editor's working folder is that folder of the mount.  Each name of @also is one more
    mount of its own, killed by the same flag."""
    flag = tmp_path / "dead"
    (tmp_path / "mnt").mkdir()
    (tmp_path / "starter").mkdir()
    starter = tmp_path / "starter" / "wpe"
    serve = [sys.executable, "-I", DEADFS]
    lasts = str(int(gui_owner.scaled(life)))
    words = ["unshare", "-Urm"] + serve + [str(tmp_path / "mnt"), str(flag), lasts, "--"]
    for name in also:
        (tmp_path / name).mkdir()
        words += serve + [str(tmp_path / name), str(flag), lasts, "--"]
    if standing_in is not None:
        words += ["/bin/sh", "-c", "cd \"$1\" && shift && exec \"$@\"", "sh", str(tmp_path / "mnt" / standing_in)]
    words.append(os.path.abspath(wpe_driver.WPE_BIN))
    starter.write_text("#!/bin/sh\nexec %s \"$@\"\n" % " ".join(shlex.quote(word) for word in words))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))
    return flag


def _session(workdir, filename, args=(), env=None, expect_crash=None):
    """The editor on @args and then @filename.  A file under mnt is seeded below the mount, never seen."""
    extra = {"XWPE_TEST_TOOLS": "unshare"}
    extra.update(env or {})
    seed = "under the mount\n" if filename.startswith("mnt/") else "local text\n"
    return WpeSession(str(workdir), seed, filename=filename, args=args, env_extra=extra, cols=100,
                      expect_crash=expect_crash)


def _screen(w):
    return "\n".join(w.display(drain=0))


def _waits_for_a_wrapped_name(w, name):
    """Is @name in a box?  A long path wraps wherever the box ends, also inside the name."""
    return wait_until(w, lambda: name in "".join(row.strip(" x\u2502") for row in w.display(drain=0)),
                      END_DEADLINE_S, what="the folder's name in the box")


def _type_into(w, *marks):
    """Window 1 gets the first mark typed, window 2 the second, and so on."""
    for number, mark in enumerate(marks, 1):
        w.key(ALT_WINDOW % number, delay=0.5)
        w.key(mark, delay=0.4)
        assert mark in _screen(w), _screen(w)


def _ended_with(w, seconds=END_DEADLINE_S):
    """The editor's exit status, or None when it did not end in time."""
    if wait_until(w, lambda: w.proc.poll() is not None, seconds, what="the editor to end"):
        return w.proc.poll()
    return None


def _hang_up(w, seconds=HANGUP_DEADLINE_S):
    """SIGHUP, as when the terminal closes; the editor ends within @seconds."""
    os.kill(w.proc.pid, signal.SIGHUP)
    assert _ended_with(w, seconds) is not None, "the editor did not end in %.1f s:\n%s" % (seconds, _screen(w))


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


def _rescued(home):
    """The rescue copies in the state folder below @home, by their file names."""
    found = glob.glob(os.path.join(str(home), ".local", "state", "xwpe", "rescue", "*", "*"))
    return {os.path.basename(path): _read(path) for path in found if os.path.basename(path) != RESCUE_LIST}


def _far_window_and_local(tmp_path, monkeypatch, filename, args):
    """A change in each of the two windows, the far folder dead, then SIGHUP: both texts are kept."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, filename, args) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        _hang_up(w)
    marks = dict(zip(args + (filename,), ("ONE", "TWO")))
    assert _read(tmp_path / "local.txt.ESV").startswith(marks["local.txt"])
    kept = _rescued(tmp_path)
    assert kept.get("a.txt.ESV", "").startswith(marks["mnt/a.txt"] + TEXT_OF_THE_FILE), kept


# @scenario SC-editor-end-141
@dead_mount
def test_quit_ends_with_an_unchanged_file_of_a_dead_mount(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


# @scenario SC-editor-end-142
@dead_mount
def test_closing_the_window_of_a_dead_mount_leaves_an_editor_that_answers(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(CTRL_W)
        assert wait_until(w, lambda: TEXT_OF_THE_FILE not in _screen(w), END_DEADLINE_S,
                          what="the window to close"), _screen(w)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


# @scenario SC-editor-end-143
@dead_mount
def test_hangup_dead_window_in_front(tmp_path, monkeypatch):
    _far_window_and_local(tmp_path, monkeypatch, "local.txt", ("mnt/a.txt",))


# @scenario SC-editor-end-144
@dead_mount
def test_hangup_dead_window_further_back(tmp_path, monkeypatch):
    _far_window_and_local(tmp_path, monkeypatch, "mnt/a.txt", ("local.txt",))


# @scenario SC-editor-end-145
@dead_mount
def test_hangup_two_windows_of_one_dead_folder(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "mnt/b.txt", ("local.txt", "mnt/a.txt")) as w:
        _type_into(w, "ONE", "TWO", "SIX")
        flag.touch()
        _hang_up(w, ONE_WAIT_S)                   # two waits for that folder would be 4 s
    assert _read(tmp_path / "local.txt.ESV").startswith("ONE")
    kept = _rescued(tmp_path)
    assert kept.get("a.txt.ESV", "").startswith("TWO"), kept
    assert kept.get("b.txt.ESV", "").startswith("SIX"), kept


def _end_beside_a_folder_that_refuses(tmp_path):
    """A change to ro/r.txt, ro then closed to new files, SIGHUP; what the terminal was told."""
    folder = tmp_path / "ro"
    folder.mkdir()
    (folder / "r.txt").write_text("ro text\n")
    (tmp_path / "local.txt").write_text("local text\n")
    try:
        with _session(tmp_path, "local.txt", ("ro/r.txt",)) as w:
            _type_into(w, "ONE")
            folder.chmod(0o555)
            _hang_up(w)
            return bytes(w.raw).decode("utf-8", "replace")
    finally:
        folder.chmod(0o755)


# @scenario SC-editor-end-146
@refusing_folder
def test_hangup_folder_refuses_the_copy(tmp_path):
    said = _end_beside_a_folder_that_refuses(tmp_path)
    kept = _rescued(tmp_path)
    assert kept.get("r.txt.ESV", "").startswith("ONE"), (kept, said[-600:])
    assert "r.txt.ESV saved!" in said, said[-600:]


# @scenario SC-editor-end-147
@dead_mount
def test_hangup_after_a_save_that_got_no_answer(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "mnt/a.txt", ("local.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        w.key(F2, delay=1.0)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("ONE")
    kept = _rescued(tmp_path)
    assert kept.get("a.txt.ESV", "").startswith("TWO"), kept


# @scenario SC-editor-end-148
@dead_mount
def test_save_to_a_dead_mount_says_so(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        w.key(F2, delay=1.5)                      # the mount alive: the save says nothing
        assert NO_ANSWER not in _screen(w) and "Cannot" not in _screen(w), _screen(w)
        w.key("TWO")
        flag.touch()
        w.key(F2)
        assert wait_screen(w, NO_ANSWER, END_DEADLINE_S), _screen(w)
        w.key(ESC)
        w.key("SIX")
        assert wait_screen(w, "ONETWOSIX", END_DEADLINE_S), _screen(w)
        _hang_up(w, END_DEADLINE_S)
    kept = _rescued(tmp_path)                      # the window stayed changed, so it was rescued
    assert kept.get("a.txt.ESV", "").startswith("ONETWOSIX"), kept


# @scenario SC-editor-end-149
@dead_mount
def test_hangup_dead_state_folder(tmp_path, monkeypatch):
    """Every name of the second window's copy is taken by a link, so the end would turn to the state folder, which
    is dead.  (A folder of mode 555 would not refuse here: in its user name space the editor may write into it.)"""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "r.txt").write_text("r text\n")
    for name in ["r.txt.ESV"] + ["r.txt.ESV.%d" % number for number in range(2, 37)]:
        os.symlink("nowhere", str(tmp_path / name))
    with _session(tmp_path, "local.txt", ("r.txt",), env={"XDG_STATE_HOME": str(tmp_path / "mnt")}) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        _hang_up(w)
        said = bytes(w.raw).decode("utf-8", "replace")
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert "r.txt" in said and "could not be saved" in said, said[-600:]


# @scenario SC-editor-end-152
@refusing_folder
def test_next_start_names_the_rescued_text(tmp_path):
    _end_beside_a_folder_that_refuses(tmp_path)
    folders = glob.glob(str(tmp_path / ".local" / "state" / "xwpe" / "rescue" / "*"))
    assert len(folders) == 1, folders
    with _session(tmp_path, "other.txt") as w:
        assert wait_screen(w, NAMED_AT_START, END_DEADLINE_S), _screen(w)
        said = "".join(line.strip(" x\u2502") for line in w.display(drain=0))     # the box wraps the path
        # an "x" is also the border's character: a line may break before one of the path's
        assert folders[0].replace("x", "") in said.replace("x", ""), said
    with WpeSession(folders[0], "other\n", filename="other.txt", args=("-r",), env_extra={"HOME": str(tmp_path)},
                    cols=100) as w:
        w.key(ALT_WINDOW % 1, delay=0.6)
        assert wait_screen(w, "ONE", END_DEADLINE_S), _screen(w)


# @scenario SC-editor-end-154
@dead_mount
def test_hangup_dead_state_folder_and_two_folders_of_one_mount(tmp_path, monkeypatch):
    """Three silent folders cost one wait, so the local folder is not taken for a fourth."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    for sub in ("d1", "d2"):
        (tmp_path / "mnt" / sub).mkdir()
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/d1/x", "mnt/d2/x"),
                  env={"XDG_STATE_HOME": str(tmp_path / "mnt")}) as w:
        _type_into(w, "ONE", "TWO", "SIX")
        flag.touch()
        _hang_up(w, ONE_WAIT_S)
    assert _read(tmp_path / "local.txt.ESV").startswith("SIX")


# @scenario SC-editor-end-155
@dead_mount
def test_second_signal_inside_the_wait_keeps_the_local_text(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        os.kill(w.proc.pid, signal.SIGTERM)
        w._read_for(SECOND_SIGNAL_AT_S, 0)       # not a wait to be stretched: the signal comes at this moment
        assert w.proc.poll() is None, "the editor ended before the second signal"
        os.kill(w.proc.pid, signal.SIGTERM)
        assert _ended_with(w, HANGUP_DEADLINE_S) is not None, _screen(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert _rescued(tmp_path).get("a.txt.ESV", "").startswith("ONE")


def _save_as(w, name=None):
    """File > Save As; with @name, the name typed and Alt-S."""
    w.menu(ALT.FILE, "a", delay=4)
    if name is not None:
        w.key(name, "\033s", delay=4)


# @scenario SC-editor-end-156
@dead_mount
def test_save_as_to_a_typed_path_of_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt") as w:
        w.key("ONE")
        flag.touch()
        _save_as(w, str(tmp_path / "mnt" / "new.txt"))
        assert wait_screen(w, REFUSED_FOLDER, END_DEADLINE_S), _screen(w)
        w.key(ESC)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("ONE")


# @scenario SC-editor-end-157
@dead_mount
def test_save_as_after_a_refused_save_lists_the_folder_above_the_mount(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, "mnt/a.txt", ("local.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        w.key(F2, delay=4)
        w.key(ESC)
        _save_as(w)
        assert wait_screen(w, "local.txt", END_DEADLINE_S) and "Directory:" in _screen(w), _screen(w)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("ONE")
    assert _rescued(tmp_path).get("a.txt.ESV", "").startswith("TWO")


# @scenario SC-editor-end-158
def test_hangup_keeps_a_file_whose_name_leaves_no_room_for_a_suffix(tmp_path):
    with _session(tmp_path, LONG_NAME) as w:
        w.key("ONE")
        _hang_up(w)
    kept = _rescued(tmp_path)
    assert [name for name, text in kept.items() if name.startswith("nnn") and text.startswith("ONE")], list(kept)


# @scenario SC-editor-end-159
@refusing_folder
def test_rescued_copies_are_private_and_listed_with_their_folders(tmp_path):
    _end_beside_a_folder_that_refuses(tmp_path)
    folder = glob.glob(str(tmp_path / ".local" / "state" / "xwpe" / "rescue" / "*"))[0]
    assert os.stat(os.path.join(folder, "r.txt.ESV")).st_mode & 0o777 == 0o600
    assert "r.txt.ESV: from %s/\n" % (tmp_path / "ro") in _read(os.path.join(folder, RESCUE_LIST))


# @scenario SC-editor-end-160
@dead_mount
def test_closing_an_autosaved_window_of_a_dead_mount_leaves_an_editor_that_answers(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    conf = tmp_path / ".config" / "xwpe"
    conf.mkdir(parents=True)
    (conf / "xwperc").write_text("[General]\nAutosave : 2\nMaxChanges : 2\n")
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        for mark in "123":
            w.key(mark, delay=0.6)
        flag.touch()
        w.key(CTRL_W, delay=1.0)
        w.key("n")
        assert wait_until(w, lambda: TEXT_OF_THE_FILE not in _screen(w), END_DEADLINE_S,
                          what="the window to close"), _screen(w)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


def _autosave_at_two_changes(home):
    conf = home / ".config" / "xwpe"
    conf.mkdir(parents=True)
    (conf / "xwperc").write_text("[General]\nAutosave : 2\nMaxChanges : 2\n")


@dead_mount
def test_save_of_a_link_into_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch):
    """The window's folder is local; its file is a link to one on the mount."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    os.symlink("mnt/a.txt", str(tmp_path / "link.txt"))
    with _session(tmp_path, "local.txt", ("link.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F2)
        assert wait_screen(w, NO_ANSWER, END_DEADLINE_S), _screen(w)
        w.key(ESC)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert _read(tmp_path / "link.txt.ESV").startswith("ONE")


def _editor_with_a_file_bound_from_the_mount(tmp_path, monkeypatch):
    """bound.txt in a local folder is a bind mount of a file of the mount, as a container's bound file is."""
    (tmp_path / "bound.txt").write_text("")
    inner = tmp_path / "wpe"
    inner.write_text("#!/bin/sh\nmount --bind %s %s\nexec %s \"$@\"\n"
                     % (shlex.quote(str(tmp_path / "mnt" / "a.txt")), shlex.quote(str(tmp_path / "bound.txt")),
                        shlex.quote(os.path.abspath(wpe_driver.WPE_BIN))))
    inner.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(inner))
    return _editor_over_dead_mount(tmp_path, monkeypatch)


# @scenario SC-editor-end-179
@dead_mount
def test_save_of_a_file_bound_from_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch):
    """The window's folder is local; its file is itself a mount point of the dead folder."""
    flag = _editor_with_a_file_bound_from_the_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt", ("bound.txt",), env={"XWPE_TEST_TOOLS": "unshare mount"}) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F2)
        assert wait_screen(w, NO_ANSWER, END_DEADLINE_S), _screen(w)
        w.key(ESC)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert _read(tmp_path / "bound.txt.ESV").startswith("ONE")


@dead_mount
@pytest.mark.parametrize("name", ["mnt/a.txt", "link.txt"])
def test_typing_past_the_autosave_count_on_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch, name):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    _autosave_at_two_changes(tmp_path)
    os.symlink("mnt/a.txt", str(tmp_path / "link.txt"))
    with _session(tmp_path, "local.txt", (name,)) as w:
        _type_into(w, "ONE", "TWO")
        w.key(ALT_WINDOW % 1, delay=0.5)
        flag.touch()
        for mark in "456":
            w.key(mark, delay=0.6)
        assert wait_screen(w, "Autosave:", END_DEADLINE_S), _screen(w)
        w.key(ALT_WINDOW % 2, delay=0.5)
        w.key("SIX")
        assert wait_screen(w, "SIX", END_DEADLINE_S), _screen(w)
        _hang_up(w, END_DEADLINE_S)
    assert "SIX" in _read(tmp_path / "local.txt.ESV")


def _longest_key_ms(w, marks):
    """Each of @marks typed on its own; the longest time from a key to its mark on the screen, and whether the
    autosave's sentence stood on the screen after any of them."""
    typed, longest, said = "", 0.0, False
    for mark in marks:
        typed += mark
        sent = gui_owner.Stopwatch()
        w.key(mark, delay=0)
        assert wait_until(w, lambda: typed in _screen(w), END_DEADLINE_S, what=typed, turn_s=KEY_LOOK_S), _screen(w)
        longest = max(longest, sent.took())
        said = said or AUTOSAVE_SAID in "\n".join(w.display(drain=KEY_LOOK_S))
    return longest * 1000, said


def _type_until_autosave_says(w):
    """Changes, one at a time, until the autosave has said on the bottom row that it wrote no copy."""
    typed = ""
    for mark in "456789":
        typed += mark
        w.key(mark, delay=0.3)
        assert wait_until(w, lambda: typed in _screen(w), END_DEADLINE_S, what=typed), _screen(w)
        if AUTOSAVE_SAID in "\n".join(w.display(drain=0.3)):
            return
    assert wait_screen(w, AUTOSAVE_SAID, END_DEADLINE_S), _screen(w)


def _clear_bottom_row(w):
    """The sentence stays through typing; a menu opened and closed draws the row anew.  After it, a sentence on the
    screen is one said since."""
    w.key(ALT.FILE, delay=0.3)
    w.key(ESC, delay=0.5)
    assert AUTOSAVE_SAID not in _screen(w), _screen(w)


def _window_with_a_stuck_folder(w, flag, how):
    """One change, the folder falls silent, and Saves leave it the most asking children it may have."""
    assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S) or "local text" in _screen(w), _screen(w)
    w.key("ONE")
    flag.write_text(how)
    for _ in range(CHILDREN_A_FOLDER):
        _refused_save(w)


# @scenario SC-editor-end-192
@dead_mount
def test_keys_do_not_wait_for_an_autosave_on_a_dead_folder(tmp_path, monkeypatch):
    """Three children are stuck there.  The autosave says it once; typing on is as quick as on a live folder."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    _autosave_at_two_changes(tmp_path)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        live, _ = _longest_key_ms(w, "abcdefgh")
        flag.write_text("")
        for _ in range(CHILDREN_A_FOLDER):
            _refused_save(w)
        _type_until_autosave_says(w)
        _clear_bottom_row(w)
        dead, said = _longest_key_ms(w, "ijklmnop")
        limit = live + gui_owner.scaled(STALL_MS)
        print("longest key: live folder %.0f ms, dead folder %.0f ms" % (live, dead))
        assert dead < limit, "a key took %.0f ms (live folder %.0f ms)" % (dead, live)
        assert not said, "the sentence came again inside the pause:\n%s" % _screen(w)
        w._read_for(PAST_FIRST_PAUSE_S, 0)         # the product's pause; the next autosave asks again
        _, said = _longest_key_ms(w, "qrst")
        assert not said, "the sentence came again after the pause:\n%s" % _screen(w)
        _hang_up(w, END_DEADLINE_S)


# @scenario SC-editor-end-193
@dead_mount
@pytest.mark.parametrize("ended_by", ["the pause", "the user's Save"])
def test_the_autosave_copy_is_written_again_when_the_folder_answers(tmp_path, monkeypatch, ended_by):
    """link.txt is local, the file behind it is on the mount; its copy stands beside the link."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    _autosave_at_two_changes(tmp_path)
    os.symlink("mnt/a.txt", str(tmp_path / "link.txt"))
    copy = tmp_path / "link.txt.ASV"
    with _session(tmp_path, "link.txt") as w:
        _window_with_a_stuck_folder(w, flag, "hold")
        _type_until_autosave_says(w)
        os.kill(_server(w), signal.SIGUSR2)        # the folder answers what was kept, and all that follows
        assert wait_until(w, lambda: not flag.exists(), END_DEADLINE_S, what="the folder to answer")
        if ended_by == "the user's Save":
            _saves(w)                              # inside the pause: it asks
        else:
            w._read_for(PAST_FIRST_PAUSE_S, 0)     # the product's pause, not to be stretched
        _clear_bottom_row(w)
        w.key("UV", delay=0.3)
        w.key("WX", delay=0.3)
        assert wait_until(w, lambda: copy.exists() and "UVW" in _read(copy), ONE_WAIT_S,
                          what="the autosave copy"), _screen(w)
        assert AUTOSAVE_SAID not in _screen(w), _screen(w)
        _hang_up(w, END_DEADLINE_S)


# @scenario SC-editor-end-161
@dead_mount
def test_saves_to_a_dead_folder_leave_a_few_asking_children_that_hold_one_descriptor(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER + 1):     # the last comes too soon after the third for one more
            _refused_save(w)
        below = descendants(w.proc.pid)            # the mount's server and the asking children
        assert len(below) == 1 + CHILDREN_A_FOLDER and len(_askers(w)) == CHILDREN_A_FOLDER, (below, _askers(w))


def _refused_save(w):
    """F2 on a folder that does not answer; the box that says so is read and closed."""
    w.key(F2, delay=0)
    assert wait_screen(w, NO_ANSWER, END_DEADLINE_S), _screen(w)
    w.key(ESC, delay=0.2)
    assert wait_until(w, lambda: NO_ANSWER not in _screen(w), END_DEADLINE_S, what="the box to close"), _screen(w)


def _askers(w):
    """The children that ask about a folder: each holds its pipe and nothing else."""
    held = [descriptor_targets(pid) or [] for pid in descendants(w.proc.pid)]
    return [one for one in held if len(one) == 1 and one[0].startswith("pipe:")]


def _mount_anew(w, flag):
    """The mount is taken away and mounted anew; what was asked of the old one stays unanswered."""
    os.kill(_server(w), signal.SIGUSR1)
    assert wait_until(w, lambda: not flag.exists(), END_DEADLINE_S, what="the folder mounted anew")


def _server(w):
    """The process that serves the mount."""
    server, = [pid for pid in descendants(w.proc.pid) if "/dev/fuse" in (descriptor_targets(pid) or [])]
    return server


def _saves(w):
    """F2 once, past the wait for the folder.  A folder mounted anew can be another device to the
    editor, which then asks before it writes over the file."""
    w.key(F2, delay=3)
    assert NO_ANSWER not in _screen(w), _screen(w)
    if REPLACED_ON_DISK in _screen(w):
        w.key("y", delay=3)
        assert NO_ANSWER not in _screen(w), _screen(w)


def _save_as_dead_path(w, tmp_path):
    w.menu(ALT.FILE, "a", delay=4)
    w.key(str(tmp_path / "mnt" / "new.txt"), "\033s", delay=0)


def _close_without_saving(w, tmp_path):
    w.key(ALT_WINDOW % 1, delay=0.5)
    w.key(CTRL_W, delay=1.0)
    w.key("n", delay=0)


# What the user does, and the texts that have to survive: the closed window was given up by the answer.
WAITING_ACTIONS = {
    "save": (lambda w, tmp_path: (w.key(ALT_WINDOW % 1, delay=0.5), w.key(F2, delay=0)), ("local", "far")),
    "save_as": (_save_as_dead_path, ("local", "far")),
    "close": (_close_without_saving, ("local",)),
}


# @scenario SC-editor-end-162
@dead_mount
@pytest.mark.parametrize("action", sorted(WAITING_ACTIONS))
def test_two_signals_while_a_folder_is_asked_keep_the_text(tmp_path, monkeypatch, action):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    conf = tmp_path / ".config" / "xwpe"
    conf.mkdir(parents=True)
    (conf / "xwperc").write_text("[General]\nAutosave : 2\nMaxChanges : 2\n")
    (tmp_path / "local.txt").write_text("local text\n")
    do, kept = WAITING_ACTIONS[action]
    with _session(tmp_path, "local.txt", ("mnt/a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        do(w, tmp_path)
        w._read_for(FIRST_SIGNAL_AT_S, 0)          # not waits to be stretched: the signals come at these moments
        os.kill(w.proc.pid, signal.SIGTERM)
        w._read_for(SECOND_SIGNAL_AT_S, 0)
        if w.proc.poll() is None:
            os.kill(w.proc.pid, signal.SIGTERM)
        assert _ended_with(w, HANGUP_DEADLINE_S) is not None, _screen(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    if "far" in kept:
        assert _rescued(tmp_path).get("a.txt.ESV", "").startswith("ONE"), _rescued(tmp_path)


# @scenario SC-editor-end-163
@dead_mount
@pytest.mark.parametrize("opened_with", ["file_manager", "save_as"])
def test_a_dead_working_folder_opens_the_file_manager_elsewhere(tmp_path, monkeypatch, opened_with):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="")
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, str(tmp_path / "local.txt"), ("a.txt",)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        if opened_with == "file_manager":
            w.key(F3, delay=4)
        else:
            w.menu(ALT.FILE, "a", delay=4)
        assert wait_screen(w, REFUSED_FOLDER, END_DEADLINE_S), _screen(w)
        w.key(ESC)
        assert wait_screen(w, "Directory:", END_DEADLINE_S), _screen(w)
        _hang_up(w)
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")
    assert _rescued(tmp_path).get("a.txt.ESV", "").startswith("ONE"), _rescued(tmp_path)


# @scenario SC-editor-end-164
@dead_mount
@pytest.mark.parametrize("refusals", [2, 4, 24])
def test_save_works_again_when_the_folder_answers_again(tmp_path, monkeypatch, refusals):
    """The folder's mount is taken away and mounted anew: what was asked of the old one stays
    unanswered.  Saves pressed for a minute add one child in ten seconds at most."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        flag.touch()
        asking = gui_owner.Stopwatch()
        for number in range(refusals):
            w._read_for(max(0, number * SAVE_EVERY_S - asking.took()), 0)
            _refused_save(w)
        asked_for = asking.took()
        children = len(_askers(w))
        at_most = CHILDREN_A_FOLDER + int(asked_for // ASKED_AGAIN_S)
        assert min(refusals, CHILDREN_A_FOLDER) <= children <= at_most, (children, asked_for)
        if asked_for > 3 * ASKED_AGAIN_S:             # long enough that the user was given more
            assert children > CHILDREN_A_FOLDER, (children, asked_for)
        _mount_anew(w, flag)
        if refusals >= CHILDREN_A_FOLDER:
            w._read_for(PAST_ASKED_AGAIN_S, 0)       # the product's own ten seconds, not to be stretched
        _saves(w)
        _hang_up(w)
    assert _rescued(tmp_path) == {}, "the window was still unsaved"


# @scenario SC-editor-end-169
@dead_mount
def test_save_through_a_link_works_again_when_the_folder_is_mounted_anew(tmp_path, monkeypatch):
    """The window's folder is a link into the mount."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "mnt" / "d1").mkdir()                # below the mount, for the seeding before it
    (tmp_path / "link").symlink_to("mnt/d1")
    with _session(tmp_path, "link/x") as w:
        assert wait_screen(w, "delta one", END_DEADLINE_S), _screen(w)
        w.key("ONE")
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER + 1):
            _refused_save(w)
        _mount_anew(w, flag)
        w._read_for(PAST_ASKED_AGAIN_S, 0)
        _saves(w)
        _hang_up(w)
    assert _rescued(tmp_path) == {}, "the window was still unsaved"


# @scenario SC-editor-end-170
@dead_mount
def test_save_works_again_when_the_same_mount_answers_again(tmp_path, monkeypatch):
    """The server lost the requests it had and answers the new ones: no mount changes."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "mnt/a.txt") as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER + 1):
            _refused_save(w)
        flag.unlink()
        w._read_for(PAST_ASKED_AGAIN_S, 0)
        _saves(w)
        _hang_up(w)
    assert _rescued(tmp_path) == {}, "the window was still unsaved"


# The test's seam: a millisecond stands for the ten seconds.
ASKED_AT_ONCE = {"XWPE_TEST_FAULT": "far-again:1"}


# @scenario SC-editor-end-177
@dead_mount
def test_autosave_writes_again_once_the_folder_has_answered(tmp_path, monkeypatch):
    """One Save reaches the folder mounted anew: the autosave that follows does not wait for the children the
    old mount never answers."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _autosave_at_two_changes(tmp_path)
    with _session(tmp_path, "mnt/a.txt", env=ASKED_AT_ONCE) as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER):
            _refused_save(w)
        _mount_anew(w, flag)
        _saves(w)
        copies = []
        for mark in "defghi":
            w.key(mark, delay=0.6)
            copies.append("Autosave:" in _screen(w))
        _hang_up(w)
    assert not any(copies), copies


# @scenario SC-editor-end-171
@dead_mount
def test_a_folder_asked_to_the_end_is_refused_with_what_to_do_instead(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    with _session(tmp_path, "mnt/a.txt", env=ASKED_AT_ONCE) as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE")
        flag.touch()
        for _ in range(CHILDREN_WHEN_ASKED - 1):
            _refused_save(w)
        assert len(_askers(w)) == CHILDREN_WHEN_ASKED - 1, _askers(w)
        for _ in range(3):
            w.key(F2, delay=0)
            assert wait_screen(w, NO_ANSWER, END_DEADLINE_S), _screen(w)
            said = _screen(w)
            w.key(ESC, delay=0.2)
            assert wait_until(w, lambda: NO_ANSWER not in _screen(w), END_DEADLINE_S, what="the box to close")
        assert NO_MORE_TRIES in said, said
        assert len(_askers(w)) == CHILDREN_WHEN_ASKED, _askers(w)
        _save_as(w, str(tmp_path / "kept.txt"))
        w.key("\033s", delay=2)                      # the path typed moved the box there: Save
        assert wait_until(w, lambda: (tmp_path / "kept.txt").exists(), END_DEADLINE_S, what="Save As"), _screen(w)
    assert _read(tmp_path / "kept.txt").startswith("ONE")


# @scenario SC-editor-end-172
@dead_mount
def test_the_editors_own_look_sends_no_child_past_the_first_three(tmp_path, monkeypatch):
    """Closing an autosaved window asks its folder, and that is no request of the user's to go on."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    conf = tmp_path / ".config" / "xwpe"
    conf.mkdir(parents=True)
    (conf / "xwperc").write_text("[General]\nAutosave : 2\nMaxChanges : 2\n")
    with _session(tmp_path, "mnt/a.txt", env=ASKED_AT_ONCE) as w:
        assert wait_screen(w, TEXT_OF_THE_FILE, END_DEADLINE_S), _screen(w)
        w.key("ONE", delay=2)
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER):
            _refused_save(w)
        _close_without_saving(w, tmp_path)
        assert wait_until(w, lambda: TEXT_OF_THE_FILE not in _screen(w), END_DEADLINE_S,
                          what="the window to close"), _screen(w)
        w._read_for(ONE_WAIT_S, 0)
        assert len(_askers(w)) == CHILDREN_A_FOLDER, _askers(w)


def _term_then_kill(w, after):
    """SIGTERM and, @after seconds later, SIGKILL: a logout that does not wait."""
    os.kill(w.proc.pid, signal.SIGTERM)
    w._read_for(after, 0)                      # not a wait to be stretched: the kill comes at this moment
    if w.proc.poll() is None:                  # it may have ended already, which is as good
        w.kill_editor()
    assert _ended_with(w, HANGUP_DEADLINE_S) is not None, _screen(w)


# @scenario SC-editor-end-166
@dead_mount
@pytest.mark.parametrize("first, second", [("local.txt", "mnt/a.txt"), ("mnt/a.txt", "local.txt")],
                         ids=["local_window_first", "far_window_first"])
def test_a_kill_while_a_folder_is_asked_finds_the_local_copy(tmp_path, monkeypatch, first, second):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    with _session(tmp_path, second, (first,)) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        _term_then_kill(w, KILL_AT_S)
    mark = "ONE" if first == "local.txt" else "TWO"
    assert _read(tmp_path / "local.txt.ESV").startswith(mark)


# @scenario SC-editor-end-167
@dead_mount
def test_local_copies_do_not_wait_for_a_dead_state_folder(tmp_path, monkeypatch):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    (tmp_path / "other.txt").write_text("local text\n")
    with _session(tmp_path, "local.txt", ("other.txt",),
                  env={"XDG_STATE_HOME": str(tmp_path / "mnt")}) as w:
        _type_into(w, "ONE", "TWO")
        flag.touch()
        _term_then_kill(w, KILL_AT_S)
    assert _read(tmp_path / "other.txt.ESV").startswith("ONE")
    assert _read(tmp_path / "local.txt.ESV").startswith("TWO")


# @scenario SC-editor-end-168
def test_a_second_signal_waits_while_copy_follows_copy(tmp_path):
    """Six copies of 0.7 s each: longer than the question and one copy's wait together."""
    names = ["f%d.txt" % n for n in range(6)]
    for name in names:
        (tmp_path / name).write_text("local text\n")
    with WpeSession(str(tmp_path), "local text\n", filename=names[-1], args=tuple(names[:-1]),
                    env_extra={"XWPE_TEST_FAULT": "emergency-save-slow:700"}, cols=100) as w:
        _type_into(w, "ONE", "TWO", "SIX", "TEN", "ELF", "NIL")
        os.kill(w.proc.pid, signal.SIGTERM)
        w._read_for(SECOND_SIGNAL_WHILE_COPYING_S, 0)
        assert w.proc.poll() is None, "the copies were too quick to test anything"
        os.kill(w.proc.pid, signal.SIGTERM)
        assert _ended_with(w) is not None, _screen(w)
    assert sorted(p.name for p in tmp_path.glob("*.ESV")) == [name + ".ESV" for name in names]


# @scenario SC-editor-end-165
def test_a_second_signal_ends_a_hung_copy_and_names_the_copies_written(tmp_path):
    """The second window's copy hangs; no copy was finished for more than a second when the signal comes again."""
    (tmp_path / "local.txt").write_text("local text\n")
    (tmp_path / "other.txt").write_text("other text\n")
    with WpeSession(str(tmp_path), "local text\n", filename="local.txt", args=("other.txt",),
                    env_extra={"XWPE_TEST_FAULT": "emergency-save-hangs:2"}, cols=100) as w:
        _type_into(w, "ONE", "TWO")
        os.kill(w.proc.pid, signal.SIGTERM)
        w._read_for(SECOND_SIGNAL_AT_S + 0.5, 0)
        assert w.proc.poll() is None, "the copy did not hang"
        os.kill(w.proc.pid, signal.SIGTERM)
        assert _ended_with(w) == -signal.SIGTERM, _screen(w)
        said = bytes(w.raw).decode("utf-8", "replace")
    assert "other.txt.ESV saved!" in said, said[-600:]
    assert _read(tmp_path / "other.txt.ESV").startswith("ONE")


def _assistant_in_the_project(tmp_path, command, contain):
    """The assistant's settings for a mock run of one command in the folder the editor started in; @contain "none"
    runs it bare, "" in the sandbox the system gives."""
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
            "XWPE_AI_CONTAIN_FORCE": contain, "XWPE_AI_TRACE": str(tmp_path / "trace"),
            "XWPE_AI_MOCK_REPLY": "TOOL run_command %s\n@@END@@TURN@@DONE ok" % command}


def _ask_the_assistant(w):
    w.key(ALT.AI)
    w.key("g", delay=0.5)
    w.key("work")
    w.key("\r", delay=0.3)


def _trace(tmp_path):
    return _read(tmp_path / "trace") if (tmp_path / "trace").exists() else ""


def _running(w, script):
    return any(script in (command_line(pid) or "") for pid in descendants(w.proc.pid))


@dead_mount
@pytest.mark.parametrize("dies", ["before the run", "while a command runs"])
@pytest.mark.parametrize("contain", ["none", ""], ids=["bare", "sandbox"])
def test_the_assistant_leaves_a_dead_mount_of_the_project_out_and_says_so(tmp_path, monkeypatch, dies, contain):
    """The dead folder is inside the project the assistant walks, before and after the command."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    # The command ends when the row says so, and leaves a file, so the run ends in a review's question.
    (tmp_path / "job.py").write_text("open('go').read()\nopen('made', 'w').close()\n")
    os.mkfifo(str(tmp_path / "go"))
    env = _assistant_in_the_project(tmp_path, "python3 job.py", contain)
    with _session(tmp_path, "local.txt", env=env) as w:
        _type_into(w, "ONE")
        if dies == "before the run":
            flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        if dies != "before the run":
            flag.touch()
        (tmp_path / "go").write_text("")
        note = str(tmp_path / "mnt")
        # A folder dead from the start is named by the checkpoint; one that dies under a command by the review.
        # The review then asks about what the run left, and takes the keys typed until its question is open.
        stage = "checkpoint" if dies == "before the run" else "changeset"
        assert wait_until(w, lambda: any(line.startswith(stage + " note ") and line.endswith(note) for line in
                                         _trace(tmp_path).splitlines())
                          and "question quiet for a second" in _trace(tmp_path).partition("agent done")[2],
                          ASSISTANT_DEADLINE_S, what="the folder to be named"), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False                   # from here he works on in his file
        w.key(ESC, delay=1.0)                         # "later"
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)
    assert "TWO" in _read(tmp_path / "local.txt.ESV")


# @scenario SC-editor-end-180
@dead_mount
def test_a_write_into_a_mount_that_came_back_is_reviewed_and_reverted(tmp_path, monkeypatch):
    """The mount is silent at the checkpoint only (a disk that wakes up, a slow server); then the assistant writes
    a file in it.  The review shows that file and r puts it back."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    (tmp_path / "job.py").write_text("open('go').read()\n")
    os.mkfifo(str(tmp_path / "go"))
    env = _assistant_in_the_project(tmp_path, "", "none")
    env["XWPE_AI_MOCK_REPLY"] = ("TOOL run_command python3 job.py\n@@END@@TURN@@"
                                 "TOOL write_file mnt/b.txt\nby the run\n@@END@@TURN@@DONE ok")
    with _session(tmp_path, "local.txt", env=env) as w:
        _type_into(w, "ONE")
        flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        file = seen_by(w.proc.pid, str(tmp_path / "mnt" / "b.txt"))
        flag.unlink()
        (tmp_path / "go").write_text("")
        assert wait_until(w, lambda: "question quiet for a second" in _trace(tmp_path).partition("agent done")[2],
                          ASSISTANT_DEADLINE_S, what="the review's question"), _screen(w) + _trace(tmp_path)[-3000:]
        assert _read(file) == "by the run\n"
        assert "mnt/b.txt:1: [AI]" in _screen(w), _screen(w)
        w.key("r")
        assert wait_until(w, lambda: _read(file).startswith("bravo two\n"), ASSISTANT_DEADLINE_S,
                          what="his text back"), _screen(w)
        _hang_up(w, END_DEADLINE_S)


# @scenario SC-editor-end-181
@dead_mount
def test_the_review_of_a_run_that_was_cut_off_does_not_sleep_in_a_dead_mount(tmp_path, monkeypatch):
    """The editor is killed while the assistant works beside a dead mount.  The next editor opens the review of
    that run, the mount still dead: it names the mount and takes his keys."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    (tmp_path / "job.py").write_text("open('made', 'w').close()\nopen('began', 'w').close()\nopen('go').read()\n")
    os.mkfifo(str(tmp_path / "go"))
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        _type_into(w, "ONE")
        flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: (tmp_path / "began").exists(), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        w.kill_editor()
        _ended_with(w)
    with _session(tmp_path, "local.txt", env=env) as w:
        assert wait_screen(w, "The editor ended while the assistant worked", ASSISTANT_DEADLINE_S), _screen(w)
        w.key(ALT.AI)
        w.key("o")
        assert wait_screen(w, "made:1: [AI]", ASSISTANT_DEADLINE_S), _screen(w)
        assert "changeset note refused %s" % (tmp_path / "mnt") in _trace(tmp_path), _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


def _left_by_an_earlier_editor(state, number):
    """The folder of rescue copies an editor with the process number @number left, with its list."""
    old = state / "rescue" / str(number)
    for folder in (state.parent, state, state / "rescue", old):
        folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    (old / "r.txt.ESV").write_text("theirs\n")
    (old / RESCUE_LIST).write_text("r.txt.ESV: from /elsewhere/\n")
    return old


# @scenario SC-editor-end-173
@refusing_folder
def test_an_editor_of_a_number_used_before_keeps_both_lists(tmp_path):
    """Two editors of one process number and one home (two containers): each list names its own copies,
    and the next start names the folder of the second."""
    folder = tmp_path / "ro"
    folder.mkdir()
    (folder / "r.txt").write_text("ro text\n")
    (tmp_path / "local.txt").write_text("local text\n")
    try:
        with _session(tmp_path, "local.txt", ("ro/r.txt",)) as w:
            _type_into(w, "ONE")
            old = _left_by_an_earlier_editor(tmp_path / ".local" / "state" / "xwpe", w.proc.pid)
            folder.chmod(0o555)
            _hang_up(w)
    finally:
        folder.chmod(0o755)
    assert _read(old / RESCUE_LIST) == "r.txt.ESV: from /elsewhere/\n"
    assert _read(old / "r.txt.ESV") == "theirs\n"
    new = [p for p in old.parent.iterdir() if p != old]
    assert len(new) == 1, new
    assert _read(new[0] / "r.txt.ESV").startswith("ONE")
    assert "r.txt.ESV: from %s/\n" % folder in _read(new[0] / RESCUE_LIST)
    with _session(tmp_path, "local.txt") as w:
        assert wait_screen(w, NAMED_AT_START, END_DEADLINE_S), _screen(w)
        assert _waits_for_a_wrapped_name(w, new[0].name), _screen(w)


# @scenario SC-compile-51
@dead_mount
@needs("gcc")
@pytest.mark.parametrize("line", ['#include "mnt/d1/x"', '#include "link.h"'], ids=["its folder", "a link"])
def test_a_build_whose_header_is_on_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch, line):
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "link.h").symlink_to("mnt/a.txt")
    with WpeSession(str(tmp_path), line + "\nint x;\n", filename="t.c", env_extra={"XWPE_TEST_TOOLS": "unshare"},
                    cols=100) as w:
        flag.touch()
        w.key(F9, delay=ONE_WAIT_S)
        _type_into(w, "ONE")


# @scenario SC-compile-51
@dead_mount
@needs("gcc")
def test_a_project_whose_header_folder_is_on_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch):
    """The folder is one of -I, and the header is not beside the source."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    folder = Folder(tmp_path)
    (folder.ws / "a.c").write_text("#include \"x.h\"\nint main(void) { return 0; }\n")
    (folder.ws / "demo.prj").write_text("CMP=\tgcc\nCMPFLAGS=\t-I%s\nEXENAME=\tdemo\nFILES=\ta.c\n"
                                        % (tmp_path / "mnt" / "d1"))
    folder.own_config("[Programming]\nProject : %s\n" % (folder.ws / "demo.prj"))
    with folder.session(filename="t.c", seed="int t;\n", env={"XWPE_TEST_TOOLS": "unshare"}) as w:
        w.key(F9, delay=1.0)
        assert wait_screen(w, "Run it", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key("r", delay=ONE_WAIT_S)
        _type_into(w, "ONE")


# @scenario SC-editor-end-178
@refusing_folder
@pytest.mark.parametrize("taken",[100, NUMBERED_FOLDERS], ids=["a hundred", "every number"])
def test_a_text_is_kept_however_many_rescue_folders_there_are(tmp_path, taken):
    """One process number and one home for ever (a container), and its folders are all still there: the text
    gets one more, the end says so and the next start names it."""
    folder = tmp_path / "ro"
    folder.mkdir()
    (folder / "r.txt").write_text("ro text\n")
    (tmp_path / "local.txt").write_text("local text\n")
    rescue = tmp_path / ".local" / "state" / "xwpe" / "rescue"
    try:
        with _session(tmp_path, "local.txt", ("ro/r.txt",)) as w:
            _type_into(w, "ONE")
            _left_by_an_earlier_editor(rescue.parent, w.proc.pid)
            for k in range(2, taken + 1):
                (rescue / ("%d.%d" % (w.proc.pid, k))).mkdir(mode=0o700)
            folder.chmod(0o555)
            _hang_up(w, END_DEADLINE_S)
            said = bytes(w.raw).decode("utf-8", "replace")
    finally:
        folder.chmod(0o755)
    new, = [p.parent for p in rescue.glob("*/r.txt.ESV") if _read(p).startswith("ONE")]
    assert "%s/r.txt.ESV saved!" % new in said.replace("\r\n", ""), said[-600:]
    with _session(tmp_path, "local.txt") as w:
        assert wait_screen(w, NAMED_AT_START, END_DEADLINE_S), _screen(w)
        assert _waits_for_a_wrapped_name(w, new.name), _screen(w)


# @scenario SC-editor-end-174
def test_a_note_left_under_this_editors_own_number_is_said(tmp_path, monkeypatch):
    """An ended editor had the number this one got: its note is still said at this start."""
    state = tmp_path / "state" / "xwpe"
    kept = tmp_path / "kept"
    kept.mkdir()
    (kept / "r.txt.ESV").write_text("theirs\n")
    (tmp_path / "starter").mkdir()
    starter = tmp_path / "starter" / "wpe"
    starter.write_text("#!/bin/sh\numask 077\nmkdir -p %s\nprintf '%%s\\0' %s > %s/$$\nexec %s \"$@\"\n"
                       % (shlex.quote(str(state / "rescue-notes")), shlex.quote(str(kept)),
                          shlex.quote(str(state / "rescue-notes")),
                          shlex.quote(os.path.abspath(wpe_driver.WPE_BIN))))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))
    with _session(tmp_path, "local.txt", env={"XDG_STATE_HOME": str(tmp_path / "state")}) as w:
        assert wait_screen(w, NAMED_AT_START, END_DEADLINE_S), _screen(w)


# @scenario SC-platform-crash-end-06
@dead_mount
@pytest.mark.parametrize("kind,stopped", [(kind, stopped) for kind in sorted(CRASHES) for stopped in (False, True)
                                          if not (kind == "heap" and stopped)])
def test_a_crash_with_a_dead_state_folder_gives_the_terminal_back_and_ends(tmp_path, monkeypatch, kind, stopped):
    """The crash file's folder never answers: the line settings come back first and the editor still dies of
    the crash's own signal.  A damaged heap on a stopped terminal is left out: the C library says its words
    to that terminal before it raises the signal, so no handler runs until the terminal goes on."""
    skip_where_the_crash_cannot_be_made(kind, wpe_driver.WPE_BIN)
    died_of = CRASHES[kind][0]
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt", env={"XDG_STATE_HOME": str(tmp_path / "mnt"),
                                              "XWPE_TEST_CRASH": kind},
                  expect_crash=died_of) as w:
        _type_into(w, "ONE")
        line = os.dup(w.slave_fd)       # the editor's terminal, kept past its end
        try:
            flag.touch()
            if stopped:
                termios.tcflow(line, termios.TCOOFF)
            w.key(CRASH_KEY, delay=0)
            code = w.ended_within(END_DEADLINE_S, "the editor to crash")
            after = termios.tcgetattr(line)[3]
            said = bytes(w.raw).decode("utf-8", "replace")
        finally:
            termios.tcflow(line, termios.TCOON)
            os.close(line)
    assert code == -died_of, code
    assert stopped or CRASH_NOT_FINISHED.partition("%s")[0] in said, said[-300:]
    assert after & (termios.ICANON | termios.ECHO) == termios.ICANON | termios.ECHO, "the line settings stayed raw"


# @scenario SC-platform-crash-end-07
@dead_mount
def test_a_crash_file_is_whole_after_a_slow_state_folder(tmp_path, monkeypatch):
    """The state folder answers only after the editor has ended: the file is written whole all the same."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt", env={"XDG_STATE_HOME": str(tmp_path / "mnt"), "DEADFS_OUTLIVES": "1",
                                              "XWPE_TEST_CRASH": "thread"},
                  expect_crash=signal.SIGSEGV) as w:
        _type_into(w, "ONE")
        server = _server(w)
        inside = os.open(seen_by(w.proc.pid, str(tmp_path / "mnt")), os.O_RDONLY)
        crash = "xwpe/crash-%d.txt" % w.proc.pid
        flag.write_text("hold")
        w.key(CRASH_KEY, delay=0)
        try:
            code = w.ended_within(END_DEADLINE_S, "the editor to crash")
            os.kill(server, signal.SIGUSR2)         # the folder answers now, with the editor gone
            lines = gui_owner.wait_for(lambda: _whole_crash_file(crash, inside), "the whole crash file",
                                       CRASH_FILE_DEADLINE_S)
        finally:
            os.close(inside)        # inside the session: its end ends what the editor left running
    assert code == -signal.SIGSEGV, code
    assert lines[0] == "CRASH: signal %d" % signal.SIGSEGV and len(lines) >= TRACE_LINES + 2, lines


def _whole_crash_file(name, folder):
    """The lines of the crash file @name of the open folder @folder once its last line is there, else None."""
    try:
        with os.fdopen(os.open(name, os.O_RDONLY, dir_fd=folder)) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return None
    return lines if lines and lines[-1].startswith("MAXSLNS=") else None


CTRL_G = "\x07"                     # debugger command prefix
BREAK_FILES = ("mnt/a.py", "mnt/d1/b.py", "mnt/d2/c.py", "mnt/many/d.py")    # four folders of the mount
NOT_ANSWERING_THE_FOLDER = "the folder does not answer"
START_AFTER_ONE_WAIT_S = 6          # the start and one wait; a wait for each folder is 8 s


def _editor_over_python_files(tmp_path, monkeypatch, names, text="print(1)"):
    """_editor_over_dead_mount with @text in the files @names of the mount before the editor starts."""
    inner = tmp_path / "wpe"
    written = "".join("echo %s > %s\n" % (shlex.quote(text), shlex.quote(str(tmp_path / name))) for name in names)
    inner.write_text("#!/bin/sh\n%sexec %s \"$@\"\n" % (written, shlex.quote(os.path.abspath(wpe_driver.WPE_BIN))))
    inner.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(inner))
    return _editor_over_dead_mount(tmp_path, monkeypatch)


PROGRAM = "first = 1\nsecond = 2\nthird = 3\n"
CTRL_HOME = "\x1b[1;5H"
TYPED = "# typed "
DIES = ("before-a-session", "at-a-stop", "through-a-link")


# @scenario SC-debug-07
@dead_mount
@needs("python3")
@pytest.mark.parametrize("dies", DIES)
def test_a_breakpoints_folder_that_falls_silent_keeps_the_editor(tmp_path, monkeypatch, dies):
    """The folder of a breakpoint's file dies: the other windows are edited, stepped, ended and left as before."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/a.py",))
    far = "mnt/a.py"
    if dies == "through-a-link":
        far = "near.py"
        (tmp_path / far).symlink_to(tmp_path / "mnt" / "a.py")
    with WpeSession(str(tmp_path), PROGRAM, filename="main.py", args=(far,),
                    env_extra={"XWPE_TEST_TOOLS": "unshare python3"}, cols=100) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        assert w.breakpoint_lines(), _screen(w)
        w.key(CTRL_W, delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        stopped = lambda words: any(words in w.display(drain=0)[row] for row in w.rows_with_bg(CURRENT_LINE_BG))
        if dies != "before-a-session":
            w.key(CTRL_G, "r", delay=0.5)
            assert wait_until(w, lambda: stopped("first = 1"), END_DEADLINE_S, what="the first stop"), _screen(w)
        flag.touch()
        if dies != "before-a-session":
            w.key(CTRL_G, "s", delay=0.5)
            assert wait_until(w, lambda: stopped("second = 2"), END_DEADLINE_S, what="the step"), _screen(w)
            w.key(CTRL_G, "q", delay=1.0)
            w.key(ALT_WINDOW % 2, delay=0.5)        # Messages took the number 1
        w.key(CTRL_HOME, delay=0.2)
        w.key(TYPED, "\r", delay=0.5)
        assert wait_screen(w, TYPED.strip(), END_DEADLINE_S), _screen(w)
        w.key(F2, delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)
    assert _read(tmp_path / "main.py").startswith(TYPED.strip()), _read(tmp_path / "main.py")


@dead_mount
@needs("python3")
def test_breakpoints_in_silent_folders_cost_the_debugger_one_wait(tmp_path, monkeypatch):
    """Four folders stop answering: each breakpoint is named with that, after one wait, and nothing hangs."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, BREAK_FILES)
    with WpeSession(str(tmp_path), "print(1)\n", filename="main.py", args=BREAK_FILES,
                    env_extra={"XWPE_TEST_TOOLS": "unshare python3"}, cols=100) as w:
        for number in range(len(BREAK_FILES), 0, -1):
            w.key(ALT_WINDOW % number, delay=0.5)
            w.key(CTRL_G, "b", delay=0.5)
            assert w.breakpoint_lines(), _screen(w)
            w.key(CTRL_W, delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)          # and one in the program, which answers
        flag.touch()
        w.key(CTRL_G, "r", delay=0.1)
        # the list holds the last window's first: its line has left the four rows of Messages
        wanted = ["%s:1, %s" % (name, NOT_ANSWERING_THE_FOLDER) for name in BREAK_FILES[:-1]]
        assert wait_until(w, lambda: all(line in _screen(w) for line in wanted),
                          START_AFTER_ONE_WAIT_S, what="the breakpoints named"), _screen(w)
        assert "the file is not there" not in _screen(w), _screen(w)
        stopped = lambda: any("print(1)" in w.display(drain=0)[row] for row in w.rows_with_bg(CURRENT_LINE_BG))
        assert wait_until(w, stopped, END_DEADLINE_S, what="the stop in the program"), _screen(w)
        w.key(CTRL_G, "q", delay=1.0)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


CTRL_P = "\x10"                    # Quick Open
SEVEN_MORE = ["mnt%d" % number for number in range(2, 9)]   # beside mnt: eight in all
ALT_S = "\x1bs"
PAST_A_FRESH_SILENCE_S = 4.5       # a silence found less than 4 s ago is not waited for again
WALK_WAIT_S = 20                 # a red walk is timed, not cut short


def _seconds_to_show(w, needle, seconds):
    """How long until @needle is on the screen, at most @seconds."""
    since = gui_owner.Stopwatch()
    assert wait_until(w, lambda: needle in _screen(w), seconds, what=needle, turn_s=KEY_LOOK_S), _screen(w)
    return since.took()


@dead_mount
def test_quick_open_waits_once_for_many_dead_mounts_and_says_so(tmp_path, monkeypatch):
    """Eight mounts of the project are dead: the list comes after one wait, not eight, and says what it lacks."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, also=SEVEN_MORE)
    (tmp_path / "wanted.txt").write_text("x\n")
    with _session(tmp_path, "local.txt", env={"XWPE_KEYS": "modern"}) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(CTRL_P, delay=0.1)
        took = _seconds_to_show(w, "wanted.txt", WALK_WAIT_S)
        took += _seconds_to_show(w, "folder not answering", WALK_WAIT_S)
        assert took < gui_owner.scaled(ONE_WAIT_S), "%.1f s\n%s" % (took, _screen(w))
        w.key(ESC, delay=0.5)
        w.key(CTRL_P, delay=0.1)               # and once more: already known silent
        took = _seconds_to_show(w, "wanted.txt", WALK_WAIT_S)
        assert took < gui_owner.scaled(1.0), "again: %.1f s\n%s" % (took, _screen(w))
        w.key(ESC, delay=PAST_A_FRESH_SILENCE_S)
        w.key(CTRL_P, delay=0.1)               # the silence is old: asked anew, all in one wait
        took = _seconds_to_show(w, "wanted.txt", WALK_WAIT_S)
        assert took < gui_owner.scaled(ONE_WAIT_S), "later: %.1f s\n%s" % (took, _screen(w))
        w.key(ESC, delay=0.5)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


@dead_mount
def test_quick_open_in_a_folder_deep_in_a_dead_mount_keeps_the_editor(tmp_path, monkeypatch):
    """The working folder itself lies in the mount that died: Quick Open says so and Esc goes on."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="d1")
    with _session(tmp_path, str(tmp_path / "local.txt"), env={"XWPE_KEYS": "modern"}) as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(CTRL_P, delay=0.1)
        assert _seconds_to_show(w, "folder not answering", WALK_WAIT_S) < gui_owner.scaled(ONE_WAIT_S), _screen(w)
        w.key(ESC, delay=0.5)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


@dead_mount
def test_a_recursive_grep_leaves_dead_mounts_and_a_link_into_one_out_and_says_so(tmp_path, monkeypatch):
    """Grep through all folders ends after one wait, and its title says the list is not whole."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, also=SEVEN_MORE)
    os.symlink("mnt/a.txt", tmp_path / "link.txt")
    (tmp_path / "wanted.txt").write_text("needle\n")
    with _session(tmp_path, "local.txt") as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(ALT.FILE, "g", delay=1.0)
        w.key("needle", delay=0.3)
        w.key(ALT_S, delay=0.3)                # Search Recursive
        w.key("\r", delay=0.1)
        took = _seconds_to_show(w, "Grep (incomplete)", WALK_WAIT_S)
        assert took < gui_owner.scaled(ONE_WAIT_S), "%.1f s\n%s" % (took, _screen(w))
        assert str(tmp_path)[:8] in _screen(w), _screen(w)      # wanted.txt, its long name cut by the list
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


@dead_mount
def test_the_file_manager_lists_a_local_folder_that_holds_dead_mounts(tmp_path, monkeypatch):
    """A local folder with two dead mounts and a link into one is listed after one wait, and takes keys."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, also=SEVEN_MORE[:1])
    os.symlink("mnt/a.txt", tmp_path / "link.txt")
    (tmp_path / "wanted.txt").write_text("x\n")
    with _session(tmp_path, "local.txt") as w:
        assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(F3, delay=0.1)
        took = _seconds_to_show(w, "wanted.txt", WALK_WAIT_S)
        assert took < gui_owner.scaled(ONE_WAIT_S), "%.1f s\n%s" % (took, _screen(w))
        w.key(ESC, delay=0.5)
        _type_into(w, "STILL")
        w.key(ALT_X)
        w.key("n")
        assert _ended_with(w) == 0, _screen(w)


ROWS_OF_A_SLOW_SAVE = 640          # ten ticks of the slow disk of save-slow, at every 64 rows


@dead_mount
def test_the_end_inside_a_save_leaves_no_note_in_a_dead_state_folder(tmp_path, monkeypatch):
    """The state folder stops answering and the terminal closes inside a Save: the file is whole and the editor
    gone, where the note about that Save put it to sleep."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    text = "".join("line %d\n" % number for number in range(ROWS_OF_A_SLOW_SAVE))
    env = {"XWPE_TEST_TOOLS": "unshare", "XDG_STATE_HOME": str(tmp_path / "mnt"),
           "XWPE_TEST_FAULT": "save-slow:300"}
    with WpeSession(str(tmp_path), text, filename="local.txt", env_extra=env, cols=100) as w:
        _type_into(w, "ONE")
        flag.touch()
        w.key(F2, delay=0)
        w._read_for(1, 0)                      # not a wait to be stretched: the end comes inside the Save
        _hang_up(w, END_DEADLINE_S)
    assert _read(tmp_path / "local.txt") == "ONE" + text
