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

import pytest
from build_config import requires
from test_ai_edit_hook_contracts import _agent_env, _home_with_hook, _hook_script, _run_agent_write, MARK, SEED
from wpe_driver import F2_KEY, WpeSession

pytestmark = requires("enable-ai")

LIBC = ctypes.CDLL(None, use_errno=True)
CLOSE_NOWRITE, MOVED_TO = 0x10, 0x80
RENAME = 'cp "$1" "$1.new" && printf %%s %s >> "$1.new" && mv "$1.new" "$1"' % MARK
THEIRS = "THEIRS\n"
PAD_LINE = "int v%07d = 1; /* padding padding padding */\n"
FIRST_PAD = PAD_LINE % 0
HUNDRED_KB = 100000
OVER_RELOAD_LINES = 95000          # 4.56 MB, over the 4 MB a reload takes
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


def _asked(screen):
    return any(words in screen for words in ASKED)


# @scenario SC-ai-edit-66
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
    from test_ai_host_dial_and_interrupt import _perm_env
    from wpe_driver import ALT, wait_screen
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
    assert "was removed" in said or "was removed" in screen, "the file was gone and nobody said so:\n" + said
