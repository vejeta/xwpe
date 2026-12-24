"""A window that reloads a file changed outside it keeps what it read, and never claims more.

After an assistant change or a rename hook the window shows the file again.  The file it then stands for is the
one that read gave, not whatever the name holds a moment later: another program that replaces the file in
between is noticed by the next save, which asks.  A file too large to reload whole is not shown cut: the
window keeps its text and says so.
"""
import ctypes
import os
import struct
import threading

import gui_owner
import pytest
from build_config import requires
from test_ai_edit_hook_contracts import _agent_env, _home_with_hook, _hook_script, _run_agent_write, MARK, SEED
from test_ai_host_dial_and_interrupt import _perm_env
from wpe_driver import ALT, F2_KEY, WpeSession, close_window_and_its_work, wait_screen, wait_trace, wait_until

pytestmark = requires("enable-ai")

LIBC = ctypes.CDLL(None, use_errno=True)
CLOSE_NOWRITE, MOVED_TO = 0x10, 0x80
RENAME = 'cp "$1" "$1.new" && printf %%s %s >> "$1.new" && mv "$1.new" "$1"' % MARK
THEIRS = "THEIRS\n"
PAD_LINE = "int v%07d = 1; /* padding padding padding */\n"
FIRST_PAD = PAD_LINE % 0
HUNDRED_KB = 100000
OVER_RELOAD_LINES = 95000          # 4.56 MB, over the 4 MB a reload takes
GONE = "t.c was removed from disk"
MADE_AGAIN = "t.c was gone from the disk: Save made it again."
ASKED = ("on disk since", "since this window read")


class Other(threading.Thread):
    """Another program: once the hook's rename has landed, it replaces the file the moment somebody has read it."""

    def __init__(self, folder, name):
        super().__init__(daemon=True)
        self.folder, self.name, self.did = folder, name, False
        self.fd = LIBC.inotify_init()
        LIBC.inotify_add_watch(self.fd, folder.encode(), CLOSE_NOWRITE | MOVED_TO)
        self.start()

    def run(self):
        landed = False
        path = os.path.join(self.folder, self.name)
        while not self.did:
            data = os.read(self.fd, 65536)
            i = 0
            while i < len(data):
                _, mask, _, n = struct.unpack_from("iIII", data, i)
                name = data[i + 16:i + 16 + n].rstrip(b"\0").decode()
                i += 16 + n
                if name != self.name:
                    continue
                if mask & MOVED_TO:
                    landed = True
                elif landed and mask & CLOSE_NOWRITE and not self.did:
                    with open(path + ".o", "w") as fh:
                        fh.write(THEIRS)
                    os.rename(path + ".o", path)
                    self.did = True


def _box_says(screen, words):
    """A notice box is up and holds @words (the pane has them too, so the words alone prove nothing)."""
    rows = screen.split("\n")
    top = next((i for i, row in enumerate(rows) if " Message " in row and "Messages" not in row), None)
    return top is not None and any(words in row for row in rows[top + 1:top + 5])


def _asked(screen):
    return any(words in screen for words in ASKED)


# @scenario SC-ai-edit-66
@pytest.mark.skipif(not hasattr(LIBC, "inotify_init"),
                    reason="the other program of the row watches the folder with inotify, which "
                           "this system does not have")
def test_a_file_another_program_replaced_after_the_reload_read_it_is_not_overwritten_unasked(tmp_path):
    """The window holds the hook's text; a program replaces the file right after that read.  The save asks."""
    hook = _hook_script(tmp_path, RENAME)
    home = _home_with_hook(tmp_path, hook)
    body = "".join(PAD_LINE % i for i in range(HUNDRED_KB // len(FIRST_PAD)))
    turns = "TOOL write_file t.c\n%s@@END@@TURN@@DONE wrote it" % body
    env = _agent_env(home, "t.c", "x", tmp_path / "a.trace")
    env["XWPE_AI_MOCK_REPLY"] = turns
    other = Other(str(tmp_path), "t.c")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
        assert other.did, "the other program never saw the reload's read"
        assert (tmp_path / "t.c").read_text() == THEIRS
        s.key("Z", delay=0.3)
        s.key(F2_KEY, delay=0.8)
        s._drain(0.6)
        screen = "\n".join(s.display())
    disk = (tmp_path / "t.c").read_text()
    assert _asked(screen) or THEIRS.strip() in disk, "the save wrote over the other program's file unasked:\n" + screen


ENGINE_EDITS_BY_RENAME = '''\
import sys, json, os
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
sys.stdin.readline()
emit({"type": "system", "subtype": "init", "session_id": "m"})
given = {"file_path": os.path.abspath("t.c"), "old_string": "a", "new_string": "b"}
emit({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "t1", "name": "Edit", "input": given}]}})
emit({"type": "control_request", "request_id": "r1", "request": {
    "subtype": "can_use_tool", "tool_name": "Edit", "input": given, "tool_use_id": "t1"}})
sys.stdin.readline()
@@CHANGE@@
emit({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "t1", "content": "ok"}]}})
emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "ENGINE DONE"}]}})
emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
sys.stdin.readline()
'''


BY_RENAME = ('text = open("t.c").read().replace("v0000001", "vEDITED1")\n'
             'open("t.c.n", "w").write(text); os.rename("t.c.n", "t.c")')
IN_PLACE = ('text = open("t.c").read().replace("v0000001", "vEDITED1")\n'
            'open("t.c", "w").write(text)')
REMOVED = 'os.remove("t.c")'


def _engine_changes_a_large_file(tmp_path, change):
    """A file over what a reload takes is open; the hosted engine changes it as @change says; the user types a
    letter and presses F2.  Return (the file as it was, the screen after F2, the file after)."""
    big = "".join(PAD_LINE % i for i in range(OVER_RELOAD_LINES))
    mock = tmp_path / "engine.py"
    mock.write_text(ENGINE_EDITS_BY_RENAME.replace("@@CHANGE@@", change))
    with WpeSession(str(tmp_path), big, filename="t.c", wait=4,
                    env_extra=_perm_env(tmp_path, mock, tmp_path / "h.trace", policy="auto")) as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.6)
        s.key("edit it")
        s.key("\r", delay=0.8)
        assert wait_screen(s, "ENGINE DONE", tmo=25)
        s._drain(2)
        engine_done_screen = "\n".join(s.display())
        s.key("\033", delay=0.6)
        s.key("\0331", delay=0.8)
        s.key("Z", delay=0.6)
        s.key(F2_KEY, delay=3.0)
        s._drain(1.0)
        screen = "\n".join(s.display())
    path = tmp_path / "t.c"
    _engine_changes_a_large_file.after_engine = engine_done_screen
    return big, screen, path.read_text() if path.exists() else None


# @scenario SC-ai-edit-66
def test_a_file_too_large_to_reload_is_not_shown_cut_and_not_saved_over_the_whole(tmp_path):
    """An engine rewrites, by rename, a file over what a reload takes: the window keeps its text, says so, and
    the next save asks; the file on disk is never cut."""
    big, screen, disk = _engine_changes_a_large_file(tmp_path, BY_RENAME)
    assert len(disk) >= len(big), "the file lost its end: %d bytes of %d" % (len(disk), len(big))
    assert _asked(screen) or "vEDITED1" in disk, "the save wrote the window's text over the engine's file unasked:\n" + screen


# @scenario SC-ai-edit-66
def test_a_file_the_engine_wrote_in_place_after_a_refused_reload_is_asked_about(tmp_path):
    """The reload was refused (the file is too large): the window's idea of the file is out of date, so the
    save asks as for any change made outside, whether the engine renamed a new file over it or wrote into it."""
    big, screen, disk = _engine_changes_a_large_file(tmp_path, IN_PLACE)
    assert _asked(screen), "the save went over the engine's change unasked:\n" + screen
    assert "vEDITED1" in disk and len(disk) >= len(big), "the engine's file was lost"


# @scenario SC-ai-edit-66
def test_a_file_the_engine_removed_is_made_again_and_the_save_says_so(tmp_path):
    big, screen, disk = _engine_changes_a_large_file(tmp_path, REMOVED)
    assert disk is not None and disk.startswith("Z"), "the save did not write the window's text again"
    said = _engine_changes_a_large_file.after_engine
    assert _box_says(said, GONE), "the file was gone and no box says so when the run ends:\n" + said
    assert "The assistant has finished" in said.split("\n")[-1], "the notice took the line of the run's end:\n" + said
    assert MADE_AGAIN in screen.split("\n")[-1], "the save does not say that it made the file again:\n" + screen


# @scenario SC-ai-edit-66
def test_a_save_over_a_file_another_program_removed_says_that_it_made_it_again(tmp_path):
    """No assistant is at work: the window read t.c, a program removes it, he types and saves."""
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        (tmp_path / "t.c").unlink()
        s.key("Z", delay=0.3)
        s.key(F2_KEY, delay=0.8)
        assert wait_until(s, lambda: MADE_AGAIN in s.display()[-1], 10, what="the sentence of the save"), \
            "\n".join(s.display())
        s.key("Y", delay=0.3)
        s.saved_text(F2_KEY)
        assert "Save made" not in "\n".join(s.display()), "a plain save of a file that is there says it too"
    assert (tmp_path / "t.c").read_text() == "ZY" + SEED


# @scenario SC-ai-edit-66
@pytest.mark.parametrize("end", ["esc", "its-window-closed"])
def test_a_run_that_is_stopped_after_it_removed_the_file_leaves_the_notice(tmp_path, end):
    """The run was started from u.c, wrote t.c, whose hook removes it, and waits for the model when it ends."""
    (tmp_path / "u.c").write_text(SEED)
    home = _home_with_hook(tmp_path, _hook_script(tmp_path, 'case "$1" in *t.c) rm -f "$1";; esac'))
    trace = tmp_path / "a.trace"
    env = _agent_env(home, "t.c", "int x;\n", trace)
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 5000))
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        s.key("\033OR", delay=0.8)
        s.key("u.c", "\r", delay=0.8)
        for _ in range(3):
            if "File-Manager" in "\n".join(s.display()):
                s.key("\033", delay=0.5)
        s.key(ALT.AI, delay=0.3)
        s.key("g", delay=0.6)
        s.key("rewrite it", "\r", delay=0.3)
        assert wait_trace(s, trace, "edit hook ran on", 30), trace.read_text()
        assert not _box_says("\n".join(s.display()), GONE), "a box holds the run up while it works"
        if end == "esc":
            s.key("\033", delay=0.5)
        else:
            close_window_and_its_work(s)
        assert wait_until(s, lambda: _box_says("\n".join(s.display()), GONE), 10, what="the notice"), "\n".join(s.display())


# @scenario SC-ai-edit-66
def test_two_files_removed_in_one_run_are_both_said(tmp_path):
    """One box after the other: he closes the first and reads the second."""
    (tmp_path / "u.c").write_text(SEED)
    head, one_edit = ENGINE_EDITS_BY_RENAME.replace("@@CHANGE@@", REMOVED).split("given = ", 1)
    one_edit, tail = one_edit.split('emit({"type": "assistant", "message": {"content": [{"type": "text"', 1)
    one_edit = "given = " + one_edit
    mock = tmp_path / "engine.py"
    mock.write_text(head + one_edit + one_edit.replace("t.c", "u.c").replace('"t1"', '"t2"').replace('"r1"', '"r2"')
                    + 'emit({"type": "assistant", "message": {"content": [{"type": "text"' + tail)
    env = _perm_env(tmp_path, mock, tmp_path / "h.trace", policy="auto")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        s.key("\033OR", delay=0.8)
        s.key("u.c", "\r", delay=0.8)
        for _ in range(3):
            if "File-Manager" in "\n".join(s.display()):
                s.key("\033", delay=0.5)
        s.key(ALT.AI, delay=0.3)
        s.key("g", delay=0.6)
        s.key("edit them", "\r", delay=0.3)
        for name in ("t.c", "u.c"):
            assert wait_until(s, lambda: _box_says("\n".join(s.display()), name + " was removed from disk"), 20,
                              what="the box of " + name), "\n".join(s.display())
            s.key("\033", delay=0.5)


# @scenario SC-ai-edit-66
def test_a_file_removed_under_an_open_dialog_is_said_when_it_closes(tmp_path):
    """Find is open when the engine removes t.c: the letter typed in Find does not take the news away unread."""
    mock = tmp_path / "engine.py"
    mock.write_text(ENGINE_EDITS_BY_RENAME.replace("@@CHANGE@@", "open('go.fifo').read()\n" + REMOVED))
    os.mkfifo(str(tmp_path / "go.fifo"))
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=_perm_env(tmp_path, mock, trace, policy="auto"), filename="t.c") as s:
        s.key(ALT.AI, delay=0.3)
        s.key("g", delay=0.6)
        s.key("edit it", "\r", delay=0.8)
        assert wait_trace(s, trace, "host permission", 20), trace.read_text()
        s.key("\033OS", delay=0.8)              # F4: Find
        with open(tmp_path / "go.fifo", "w"):
            pass
        assert wait_trace(s, trace, "host result", 20), trace.read_text()
        s.key("z", delay=0.5)
        s.key("\033", delay=0.8)
        assert wait_until(s, lambda: _box_says("\n".join(s.display()), GONE), 10,
                          what="the notice once Find is closed"), "\n".join(s.display())


# @scenario SC-ai-edit-66
def test_a_user_who_types_on_when_the_file_is_removed_reads_it_when_he_pauses(tmp_path):
    """No letter of his answers the notice or is lost to it, and what a letter closed is in Messages."""
    mock = tmp_path / "engine.py"
    mock.write_text(ENGINE_EDITS_BY_RENAME.replace("@@CHANGE@@", "open('go.fifo').read()\n" + REMOVED))
    os.mkfifo(str(tmp_path / "go.fifo"))
    trace = tmp_path / "h.trace"
    typed = "call_one();call_two();"
    with WpeSession(str(tmp_path), SEED, env_extra=_perm_env(tmp_path, mock, trace, policy="auto"), filename="t.c") as s:
        s.key(ALT.AI, delay=0.3)
        s.key("g", delay=0.6)
        s.key("edit it", "\r", delay=0.8)
        assert wait_trace(s, trace, "host permission", 20), trace.read_text()
        s.key(*typed[:8], delay=0.1)
        with open(tmp_path / "go.fifo", "w"):
            pass
        s.key(*typed[8:], delay=0.1)
        assert wait_until(s, lambda: "host result" in trace.read_text() and GONE in "\n".join(s.display()), 20,
                          what="the notice"), "\n".join(s.display())
        said = wait_until(s, lambda: _box_says("\n".join(s.display()), GONE) or
                          "Messages" in "\n".join(s.display()), 10, what="the box, or its text in Messages")
        assert said, "\n".join(s.display())
        s.key("\033", delay=0.6)
        assert typed in "\n".join(s.display()), "a letter was lost to the notice:\n" + "\n".join(s.display())


# @scenario SC-ai-edit-66
def test_a_save_that_makes_a_new_file_does_not_say_it_was_gone(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key("\033OR", delay=0.8)              # F3: a name no file has
        s.key("n.c", "\r", delay=0.8)
        if "File-Manager" in "\n".join(s.display()):
            s.key("\033", delay=0.5)
        s.key("Z", delay=0.3)
        s.key(F2_KEY, delay=0.8)
        assert wait_until(s, (tmp_path / "n.c").exists, 10, what="the new file"), "\n".join(s.display())
        assert "was gone" not in "\n".join(s.display()), "\n".join(s.display())
