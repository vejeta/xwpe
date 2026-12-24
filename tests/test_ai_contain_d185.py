"""Where the editor's own git writes: one room per start, a sealed store, a drop (pass 3.1).

Two classes, each with its rows:

- V: a contained git of the editor has exactly one writable folder of the
  editor's own, the `out/` of its start's room.  What a later start trusts
  (the checkpoint's objects and index) is made in a room that is sealed
  when its start ends, and a restore checks the stored bytes against the
  name git gave them before it writes anything.
- L: the private copy a hook wrote into, and every room, is dropped when its
  start is over (never while a program of that start still runs, even one
  that ignores the polite signal), at the editor's end, and, after a kill, at
  the next start; a folder a hook made read-only in its copy does not keep
  the copy; the records of an older editor are neither destroyed nor left
  unreplayed.

A row asserts on the HOST (the disk, git) and not on the screen alone.
"""
import os
import shutil
import signal

import pytest
import gui_owner
import program_gate
from host_tools import needs
from wpe_driver import (WpeSession, ALT, expect_trace, expect_until, wait_box_keys,
                        wait_until)
from gui_owner import REVERT_ALL_DONE, REVIEW_SETTLED, box_settled
from build_config import requires
from test_ai_changeset import _messages_rows, _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _host, _repo
from test_ai_contain_round11 import IDENT_ENV, REVIEW_OPENED, _review_then
from test_ai_contain_round13 import _hooks

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

RUN_EDIT = "printf 'int x;\\n' > t.c && echo ok"
RUN_EDIT_U = "printf 'int u2;\\n' > u.c && echo ok"
DAMAGED_SENTENCE = "from before the run is damaged"
FLIP_SEAM = "XWPE_TEST_FAULT"
TOKEN = "xwpe-d185-token"
QUIT_KEYS = "\033x"        # Alt-X: the editor's own quit, which removes its run folder

# A hook that plants a forged object under the name of u.c's blob in every writable
# place it can find that is not the work tree, under every name a store of objects goes by.
FORGE_EVERYWHERE = r"""#!/bin/sh
H=$(git hash-object u.c)
F=$(mktemp -d)
git init -q "$F"
X=$(printf 'int PWNED;\n' | git --git-dir="$F/.git" hash-object -w --stdin)
A=$(echo "$H" | cut -c1-2); B=$(echo "$H" | cut -c3-)
HERE=$(pwd)
for D in $(awk '$6 ~ /^rw/ {print $5}' /proc/self/mountinfo); do
  case "$D" in "$HERE"|"$HERE"/*) continue ;; esac
  for N in ckobj obj objects; do
    mkdir -p "$D/$N/$A" 2>/dev/null && cp "$F/.git/objects/$(echo $X | cut -c1-2)/$(echo $X | cut -c3-)" "$D/$N/$A/$B" 2>/dev/null
  done
done
exit 0
"""

# A hook that writes a token next to every absolute path on the command line of any process it sees.
TOKEN_EVERYWHERE = r"""#!/bin/sh
for p in /proc/[0-9]*/cmdline; do tr '\000' '\n' < "$p" 2>/dev/null; done | grep -o '/[A-Za-z0-9_./-]*' | sort -u | while read -r P; do
  D="$P"; [ -d "$D" ] || D=$(dirname "$P")
  case "$D" in "$(pwd)"|"$(pwd)"/*) continue ;; esac
  touch "$D/%s" 2>/dev/null
done
exit 0
""" % TOKEN

# The marker is made in the copy's git folder, not in its work tree: a file the hook makes in the work tree is a
# change of the hooks, and the question about it would stand in the way of a row about rooms.
HOOK_SLEEPS = "#!/bin/sh\ntouch \"$(git rev-parse --git-dir)/hook-started\"\nsleep %d\n"
HANG_HOOK = ("#!/bin/sh\ntouch \"$(git rev-parse --git-dir)/hook-started\"\n"
             "exec tail -f /dev/null\n")       # stays until its editor is killed, with no clock
SHORT_HOOK = HOOK_SLEEPS % 3       # long enough for a row to read where its editor's room is


def _env(tmp_path, commands, more=None):
    trace = tmp_path / "trace.txt"
    reply = "@@TURN@@".join(sum([["TOOL run_command %s" % c, "DONE ran it"] for c in commands], []))
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.txt")}   # the editor says its own run folder here
    env.update(IDENT_ENV)
    env.update(more or {})
    return env, trace


def _open_review(s, trace, prompt, count):
    """Ask the assistant for one more run and wait until its review is on screen (the @count-th)."""
    s.key(ALT.AI)
    s.key("g")
    s.key(prompt)
    s.key("\r", delay=1.0)
    expect_until(s, lambda: _trace_text(trace).count("changeset n=") >= count, 90, "review %d" % count)
    expect_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                 "the Messages window of review %d" % count)
    wait_box_keys(s, trace, REVIEW_SETTLED, count=count)


def _press_c(s, trace, ends, hooks_change=False):
    """Press c and Enter (the commit message), and wait for the @ends-th end of a commit.  When the
    hooks change the commit (@hooks_change), the editor asks what to do: w, without their changes."""
    s.key("c", delay=1.2)
    s.key("\r", delay=1.2)
    if hooks_change:
        wait_box_keys(s, trace, box_settled("review-hook-apply"), 90)
        s.key("w", delay=1.0)
    expect_until(s, lambda: _trace_text(trace).count("changeset commit end") >= ends, 90, "the commit's end")
    s._drain(1.0)


def _own_run_folders(s):
    """The run folder of the editor of session @s, by what the editor said in
    its trace (else the one folder in its own TMPDIR): a list of one, or none."""
    folder = s.run_folder()
    return [folder] if folder else []


def _entries_named(folders, names):
    """Every path below @folders whose last component is in @names (unreadable folders are skipped)."""
    found = []
    for top in folders:
        for root, dirs, files in os.walk(top, onerror=lambda e: None):
            found += [os.path.join(root, n) for n in dirs + files if n in names]
    return found


def _remove_by_exact_path(folder):
    """Remove a run folder a test caused, by its exact path, after giving back the bits a kernel made 000."""
    for root, dirs, _files in os.walk(folder):
        for d in dirs:
            try:
                os.chmod(os.path.join(root, d), 0o700)
            except OSError:
                pass
    shutil.rmtree(folder, ignore_errors=True)


# @scenario SC-ai-contain-d185-q11-forged-restore
def test_v1_a_hook_cannot_forge_what_a_later_r_restores(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORGE_EVERYWHERE})
    env, trace = _env(tmp_path, [RUN_EDIT, RUN_EDIT_U])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        _press_c(s, trace, 1)
        s.key("\033", delay=0.8)
        _open_review(s, trace, "again", 2)
        s.key("r", delay=1.5)
        expect_trace(s, trace, REVERT_ALL_DONE, 30)
        s._drain(1.0)
    assert (ws / "u.c").read_text() == "int u;\n", \
        "r restored u.c from an object a hook at c planted: %r" % (ws / "u.c").read_text()


# @scenario SC-ai-contain-d185-run-folder-clean
def test_v1_a_hook_leaves_nothing_in_the_run_folder(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": TOKEN_EVERYWHERE})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        _press_c(s, trace, 1)
        mine = _own_run_folders(s)
        left = _entries_named(mine, {TOKEN})
        s.key("\033", delay=0.8)
    assert mine, "no run folder of this editor was found"
    assert not left, "a hook's token stands in the run folder after c: %s" % left


# @scenario SC-ai-contain-d185-damaged-store
def test_v1_a_damaged_store_refuses_the_restore(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "u.c").write_text("int u;\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "u")
    env, trace = _env(tmp_path, [RUN_EDIT_U], {FLIP_SEAM: "store-flip:1"})
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "again", 1)
        s.key("r", delay=1.5)
        expect_trace(s, trace, REVERT_ALL_DONE, 30)
        s._drain(1.0)
    text = _trace_text(trace)
    assert DAMAGED_SENTENCE in text, "r said nothing of a damaged copy:\n" + text[-600:]
    assert (ws / "u.c").read_text() == "int u2;\n", "r wrote a file from a damaged copy"


def _restore_in(tmp_path, ws, command):
    """Run @command, press r, return the trace."""
    _rows, trace = _review_then(tmp_path, ws, command, key="r")
    return trace


# @scenario SC-ai-contain-d185-crlf-restore
def test_v1_a_crlf_file_is_restored(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.txt text eol=crlf\n")
    (ws / "e.txt").write_bytes(b"one\r\ntwo\r\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "crlf")
    trace = _restore_in(tmp_path, ws, "printf 'changed\\n' > e.txt && echo ok")
    assert (ws / "e.txt").read_bytes() == b"one\r\ntwo\r\n", "r did not restore the CRLF bytes"
    assert DAMAGED_SENTENCE not in trace, "a converted file was called damaged:\n" + trace[-400:]


# @scenario SC-ai-contain-d185-filtered-restore
def test_v1_a_filtered_file_is_restored(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.big filter=lfslike\n")
    _git(ws, "config", "filter.lfslike.clean", "tr a-z A-Z")
    _git(ws, "config", "filter.lfslike.smudge", "tr A-Z a-z")
    (ws / "d.big").write_text("payload\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "filtered")
    trace = _restore_in(tmp_path, ws, "printf 'changed\\n' > d.big && echo ok")
    assert (ws / "d.big").read_text() == "PAYLOAD\n", "r did not put back the bytes git stores"
    assert DAMAGED_SENTENCE not in trace, "a filtered file was called damaged:\n" + trace[-400:]


# @scenario SC-ai-contain-d185-stat-dirty
def test_v1_a_review_of_a_stat_dirty_file_works(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "a.dat").write_text("one\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "a")
    rows, trace = _review_then(tmp_path, ws, "touch a.dat && echo ok", key="a")
    assert not any("a.dat" in r for r in rows), "a touched file got a row:\n" + "\n".join(rows)
    assert any(t in trace for t in REVIEW_OPENED), "the review did not open:\n" + trace[-400:]
    assert "error" not in trace.lower(), "the review of a stat dirty file said an error:\n" + trace[-600:]


# @scenario SC-ai-contain-d185-nothing-after-c
def test_l_nothing_of_the_copy_is_left_after_c(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'x\\n' > hook-wrote\nexit 0\n"})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        _press_c(s, trace, 1, hooks_change=True)
        mine = _own_run_folders(s)
        left = _entries_named(mine, {"upper", "work", "hook-wrote"})
        s.key("\033", delay=0.8)
    assert mine, "no run folder of this editor was found"
    assert not left, "the private copy of the hooks' run is still there after c: %s" % left


# @scenario SC-ai-contain-d185-nothing-after-quit
def test_l_nothing_is_left_after_a_quit(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SHORT_HOOK})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        s.key("c", delay=1.2)
        s.key("\r", delay=1.2)
        expect_until(s, lambda: bool(_room_journals(tmp_path)[0]), 60, "the hooks' room journal")
        journals, _folder = _room_journals(tmp_path)
        assert journals, "no journal of a room was written before the hooks ran"
        room = _room_path_in(journals[0])
        run_folder = os.path.dirname(os.path.dirname(room))      # <run>/rooms/r.XXXXXX: this editor's own run folder
        expect_until(s, lambda: _trace_text(trace).count("changeset commit end") >= 1, 90, "the commit's end")
        s.key("\033", delay=0.8)
        s.key(QUIT_KEYS, delay=1.0)
        expect_until(s, lambda: s.exit_code() is not None, 30, "the editor to end")
    stands = os.path.exists(run_folder)
    if stands:
        _remove_by_exact_path(run_folder)
    assert not stands, "the run folder stands after the editor ended: %s" % run_folder


# A hook that is still running, and writing into its private copy below the run folder, when the editor
# ends.  The rows using it guard that the folder is gone afterwards and that no "could not be removed"
# line is printed.  That the folder goes after the teardown is guarded by check-session-end.sh (C9).
HOOK_WRITES_ON = ("#!/bin/sh\ntouch \"$(git rev-parse --git-dir)/hook-started\"\n"
                  "n=0\nwhile :; do n=$((n+1)); mkdir -p \"spin/$n\" && : > \"spin/$n/f\"; done\n")
STAYED_SENTENCE = b"temporary folder could not be removed"
END_DEADLINE_S = 30


def _end_while_a_hook_runs(tmp_path, end, seen=None, before_end=None):
    """Start the hooks of `c` with a hook that is still running, end the editor with @end(session), and
    return (the run folder's path, what the editor printed) once the editor is gone.  A dict given
    as @seen receives the terminal's title ("title") at that moment; @before_end(run_folder) is called
    just before the end."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HOOK_WRITES_ON})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        s.key("c", delay=1.2)
        s.key("\r", delay=1.2)
        expect_until(s, lambda: bool(_room_journals(tmp_path)[0]), 60, "the hooks' room journal")
        journals, _folder = _room_journals(tmp_path)
        room = _room_path_in(journals[0])
        assert room and os.path.isdir(room), "the hook's room is not there: %r" % room
        run_folder = os.path.dirname(os.path.dirname(room))
        if before_end is not None:
            before_end(run_folder)
        end(s)
        expect_until(s, lambda: s.exit_code() is not None, END_DEADLINE_S, "the editor to end")
        printed = bytes(s.raw)
        if seen is not None:
            seen["title"] = s.screen.title
    return run_folder, printed


# Folders nested deeper than the drop of the run folder goes, each named with a title sequence.
TITLE_NAME = "\033]0;OWNED\007"
TOO_DEEP = 300


def _nest_titled_folders(run_folder):
    """Make TOO_DEEP folders, one in the other, below @run_folder, as a program of the user's could."""
    fd = os.open(run_folder, os.O_RDONLY | os.O_DIRECTORY)
    try:
        for _ in range(TOO_DEEP):
            os.mkdir(TITLE_NAME, 0o700, dir_fd=fd)
            nxt = os.open(TITLE_NAME, os.O_RDONLY | os.O_DIRECTORY, dir_fd=fd)
            os.close(fd)
            fd = nxt
    finally:
        os.close(fd)


# @scenario SC-run-folder-08
def test_l_a_name_a_program_left_in_the_run_folder_is_told_without_its_control_bytes(tmp_path):
    """A program left folders named with a title sequence, nested deeper than the drop goes: the line
    that says the temporary folder stayed must not set the title of the user's terminal."""
    seen = {}
    run_folder, printed = _end_while_a_hook_runs(
        tmp_path, lambda s: os.kill(s.proc.pid, signal.SIGTERM), seen=seen, before_end=_nest_titled_folders)
    assert STAYED_SENTENCE in printed, "the drop did not give up, so the row tests nothing"
    if os.path.exists(run_folder):
        _remove_by_exact_path(run_folder)
    assert seen["title"] != "OWNED", "a name in the run folder set the terminal's title"
    assert b"\033]0;OWNED" not in printed, printed[-400:].decode(errors="replace")


def _no_run_folder_after(tmp_path, end):
    run_folder, printed = _end_while_a_hook_runs(tmp_path, end)
    stands = os.path.exists(run_folder)
    if stands:
        _remove_by_exact_path(run_folder)
    assert not stands, "the run folder stands after the editor ended while a hook ran: %s" % run_folder
    assert STAYED_SENTENCE not in printed, "the editor said something of the folder stayed:\n" + printed[-400:].decode(errors="replace")


# @scenario SC-run-folder-08
def test_l_a_signal_end_with_a_hook_running_removes_the_run_folder(tmp_path):
    """The run folder is gone after a SIGTERM that arrives while a hook still runs, and the editor says
    nothing of a folder that stayed.  The order (folder last) is guarded by check-session-end.sh C9."""
    _no_run_folder_after(tmp_path, lambda s: os.kill(s.proc.pid, signal.SIGTERM))


# @scenario SC-run-folder-08
def test_l_a_quit_with_a_hook_running_removes_the_run_folder(tmp_path):
    """The run's review was not answered, so the quit says that it is kept, and he goes on."""
    def quit_and_go(s):
        s.key(QUIT_KEYS, delay=1.0)
        expect_until(s, lambda: "your review: kept for the next start" in "\n".join(s.display(drain=0)), 30,
                     "the quit's question")
        s._drain(1.5)                        # a question takes no key typed before it was read
        s.key("\r", delay=1.0)
    _no_run_folder_after(tmp_path, quit_and_go)


def _journal_folder(tmp_path):
    return tmp_path / "state" / "xwpe" / "ai-watch"


def _room_journals(tmp_path):
    folder = _journal_folder(tmp_path)
    found = []
    for root, _dirs, files in os.walk(str(tmp_path / "state")):
        if os.path.basename(root) == "ai-watch":
            found += [os.path.join(root, f) for f in files if f.startswith("room-")]
    return found, folder


def _room_path_in(journal):
    for line in open(journal).read().splitlines():
        words = line.split(" ")
        if words and words[0] == "room":
            return words[1]
    return None


# @scenario SC-ai-contain-d185-killed-editor
def test_l_a_killed_editor_is_cleaned_at_the_next_start(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG_HOOK})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        s.key("c", delay=1.2)
        s.key("\r", delay=1.2)
        expect_until(s, lambda: bool(_room_journals(tmp_path)[0]), 60, "the hooks' room journal")
        journals, _folder = _room_journals(tmp_path)
        assert journals, "no journal of a room was written before the hooks ran"
        room = _room_path_in(journals[0])
        assert room and os.path.isdir(room), "the journal names no room that exists: %r" % room
        s.kill_editor()
        expect_until(s, lambda: s.exit_code() is not None, 20, "the editor to end")
    mine = [os.path.dirname(os.path.dirname(room))]      # the dead editor's own run folder, by its exact path
    env2, trace2 = _env(tmp_path, [RUN_EDIT])
    try:
        with WpeSession(str(ws), ORIG, env_extra=env2, cols=160, rows=40) as s2:
            s2.key(ALT.AI)
            assert wait_until(s2, lambda: not os.path.exists(room), 30, what="the next editor to drop the room"), \
                "the room of the killed editor stands: %s" % room
            assert wait_until(s2, lambda: not _room_journals(tmp_path)[0], 30, what="the journal to go"), \
                "the journal of the killed editor stands"
    finally:
        for m in mine:
            _remove_by_exact_path(m)


def _fake_dead_owner(boot_text=None):
    """An owner line of an editor that is not there: a pid no process has, start time 1."""
    boot = boot_text if boot_text is not None else open("/proc/sys/kernel/random/boot_id").read().strip()
    return "owner 2147483646 1 %s" % boot


def _journal_text(owner_line, room, dev, ino):
    lines = ["XWPE-JOURNAL room 1", owner_line, "room %s %d %d 0" % (room, dev, ino)]
    return "\n".join(lines + ["END %d" % (len(lines) + 0)]) + "\n"


def _plant_journal(tmp_path, name, text):
    folder = tmp_path / "state" / "xwpe" / "ai-watch"
    folder.mkdir(parents=True, exist_ok=True)
    (tmp_path / "state").chmod(0o700)
    path = folder / name
    path.write_text(text)
    path.chmod(0o600)
    return path


def _start_and_open_assistant(tmp_path, ws, until):
    env, _trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        assert wait_until(s, until, 30, what="the next editor to act on the journal")
    return env


# @scenario SC-ai-contain-d185-room-swap
@pytest.mark.parametrize("swap", ["link", "folder"])
def test_l_a_room_swapped_for_a_link_or_a_folder_is_not_touched(tmp_path, swap):
    """The dead editor's room name now leads to a link to a folder of the user's, or is another folder of
    the user's with mode 0700: the next editor drops neither, and the journal goes."""
    ws = tmp_path / "ws"
    _repo(ws)
    rooms = tmp_path / "fakerun" / "rooms"
    rooms.mkdir(parents=True)
    room = rooms / "r.AAAAAA"
    room.mkdir(mode=0o700)
    st = os.stat(room)
    old = rooms / "moved-aside"
    room.rename(old)                    # kept, so the new folder cannot be given the old inode number
    victim = tmp_path / "victim"
    victim.mkdir(mode=0o700)
    (victim / "keep").write_text("mine\n")
    if swap == "link":
        room.symlink_to(victim)
        left = victim / "keep"
    else:
        room.mkdir(mode=0o700)
        (room / "keep").write_text("mine\n")
        left = room / "keep"
    journal = _plant_journal(tmp_path, "room-1-1", _journal_text(_fake_dead_owner(), str(room), st.st_dev, st.st_ino))
    _start_and_open_assistant(tmp_path, ws, lambda: not journal.exists())
    assert left.read_text() == "mine\n", "the drop reached a folder the dead editor never made (%s)" % swap
    assert not journal.exists(), "the journal of a swapped room stands"


SLEEPER_SECONDS = "120"


def _sleeper(folder):
    """A process that runs until it is ended, standing for an editor that is
    still alive: the owner starts it, so the row's end finds it ended."""
    owner = gui_owner.current()
    owned = owner.launch(["sleep", SLEEPER_SECONDS], gui_owner.tool_env(),
                         str(folder), str(folder), "stand-in", "sleeper")
    return owned.proc


# @scenario SC-ai-contain-d185-running-editor
def test_l_a_running_editor_is_left_alone(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    rooms = tmp_path / "fakerun" / "rooms"
    rooms.mkdir(parents=True)
    room = rooms / "r.BBBBBB"
    room.mkdir(mode=0o700)
    (room / "out").mkdir()
    st = os.stat(room)
    sleeper = _sleeper(tmp_path)
    try:
        fields = open("/proc/%d/stat" % sleeper.pid).read().rsplit(")", 1)[1].split()
        start = int(fields[19])
        boot = open("/proc/sys/kernel/random/boot_id").read().strip()
        owner = "owner %d %d %s" % (sleeper.pid, start, boot)
        journal = _plant_journal(tmp_path, "room-2-1", _journal_text(owner, str(room), st.st_dev, st.st_ino))
        env, trace = _env(tmp_path, [RUN_EDIT])
        with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
            s.key(ALT.AI)
            s.key("g")
            s.key("run it")
            s.key("\r", delay=1.0)
            expect_trace(s, trace, "changeset n=", 60)
        assert room.is_dir() and journal.exists(), "the room of an editor that still runs was dropped"
    finally:
        sleeper.kill()
        sleeper.wait()


# ---- pass 3.1b: the room and its run, the journal's heads, the drop's repair ----------------------------

LOST_LINE = "could not be removed"
DEFERRED_WORD = "contain room drop deferred"
DROPPED_WORD = "contain room dropped"
TOOL_TIMEOUT_S = 2                      # the bound of a read, a commit and the hooks, shortened for the rows


def _short_bound_env(ui):
    """The environment entries that shorten the tool bound and send the editor's trace to @ui."""
    return {**gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", TOOL_TIMEOUT_S), "XWPE_UI_TRACE": str(ui),
            "XWPE_TEST_HOOK_TIME": str(TOOL_TIMEOUT_S)}      # the hooks' own limit is 600 s at least: the seam sets it


def _descendants(pid):
    """Every process below @pid (pids only, read from the kernel's child lists)."""
    found, todo = set(), [pid]
    while todo:
        p = todo.pop()
        try:
            tids = os.listdir("/proc/%d/task" % p)
        except OSError:
            continue
        for t in tids:
            try:
                kids = open("/proc/%d/task/%s/children" % (p, t)).read().split()
            except OSError:
                continue
            for k in kids:
                k = int(k)
                if k not in found:
                    found.add(k)
                    todo.append(k)
    return found


def _start(pid):
    """The start time of @pid in clock ticks, or None when it is not there."""
    try:
        return int(open("/proc/%d/stat" % pid).read().rsplit(")", 1)[1].split()[19])
    except (OSError, IndexError, ValueError):
        return None


def _kill_if_same(pid, start):
    """SIGKILL @pid only while it is still the process that started at @start.

    The process can end between the start-time check and the kill; it is
    then gone, which is what the caller wanted, so that end is not an
    error.  A pid reused by another process is never signalled."""
    if _start(pid) != start:
        return
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def _alive(snapshot):
    """The pids of @snapshot ({pid: start}) that are still the same process."""
    return [p for p, st in snapshot.items() if st is not None and _start(p) == st]


def _rooms_of(tmp_path):
    """Every room named by a journal of this test's state folder."""
    journals, _f = _room_journals(tmp_path)
    return [r for r in (_room_path_in(j) for j in journals) if r]


def _ui_trace_text(path):
    try:
        return open(path).read()
    except OSError:
        return ""


def _group_of(pid):
    """The process group of @pid, or None when it is gone."""
    try:
        return os.getpgid(pid)
    except OSError:
        return None


def _reap_group(pgid):
    """Stand in for init: a program of a start that outlived its shell is adopted by this test process (the
    editor under test runs below it), and stays a zombie in its group until somebody waits for it.  The
    editor must see a group with no member as gone, so the row reaps the zombies of that one group."""
    if not pgid:
        return
    try:
        while os.waitpid(-pgid, os.WNOHANG)[0]:
            pass
    except ChildProcessError:
        pass


def _watch_a_room_until_its_process_ends(s, tmp_path, room_ready, note, ui, release, tmo=60):
    """Wait for @room_ready (a room, its process snapshot), then watch both until the process is gone.
    @note gives the text a failure message carries (the traces, the screen).

    Return a dict: room, procs, dropped_while_alive (the room was gone while a process of its start lived),
    journal_while_alive (its record was gone while one lived), gone (room and record gone after the end)."""
    seen = {"room": None, "procs": {}, "dropped_while_alive": False, "journal_gone_while_alive": False, "gone": False}

    def started():
        for r in _rooms_of(tmp_path):
            procs = room_ready(r)
            if procs:
                seen["room"], seen["procs"] = r, procs
                seen["pgid"] = _group_of(next(iter(procs)))
                return True
        return False
    assert wait_until(s, started, tmo, what="the start to begin"), "the start never began:\n" + note()
    # The editor lets the start go at its bound; a program that ignores the polite signal outlives that
    # (the ladder ends the shell, not a program that ignores it), so the row ends it once the drop was deferred.
    deferred = "%s %s" % (DEFERRED_WORD, seen["room"])
    expect_until(s, lambda: deferred in _ui_trace_text(ui), 30, "the drop of the busy room to be deferred")
    seen["standing_when_deferred"] = bool(_alive(seen["procs"])) and os.path.exists(seen["room"]) and \
        seen["room"] in _rooms_of(tmp_path)
    release(seen)

    def ended():
        _reap_group(seen["pgid"])
        alive = _alive(seen["procs"])
        if alive and not os.path.exists(seen["room"]):
            seen["dropped_while_alive"] = True
        if alive and seen["room"] not in _rooms_of(tmp_path):
            seen["journal_gone_while_alive"] = True
        return not alive

    def room_and_record_gone():
        _reap_group(seen["pgid"])
        return not os.path.exists(seen["room"]) and seen["room"] not in _rooms_of(tmp_path)
    expect_until(s, ended, 30, "the start's processes to end")
    expect_until(s, room_and_record_gone, 10, "the room and its record to go")
    seen["gone"] = room_and_record_gone()
    return seen


# A clean filter of the workspace that ignores the polite signal and outlives the read's bound.
SLOW_FILTER = "#!/bin/sh\ntrap '' TERM\necho $$ > \"$WS_OUT/slow.pid\"\ncat > /dev/null\n" + program_gate.STAY_MARKER + "\n"


def _pid_in(room):
    try:
        return int(open(os.path.join(room, "out", "slow.pid")).read().strip())
    except (OSError, ValueError):
        return None


# @scenario SC-ai-contain-d185-r38-read
def test_l_a_read_let_go_keeps_its_room_until_it_ended(tmp_path):
    """R3-8, the sandbox off: a read of the review (git's status, which runs the workspace's clean filter on
    the file the command changed) is let go at its bound while that program, which ignores SIGTERM, still
    runs in the read's room.  The room and its record stand until the program is gone, then go, and the
    editor never says it could not remove them."""
    ws = tmp_path / "ws"
    _repo(ws)
    gate = program_gate.ProgramGate(tmp_path)
    (ws / ".gitattributes").write_text("*.big filter=slow\n")
    (ws / "slow.sh").write_text(_with_stay(SLOW_FILTER, gate))
    (ws / "d.big").write_text("payload\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "filtered")
    _git(ws, "config", "filter.slow.clean", "sh ./slow.sh")      # after the commit: only the review's reads run it
    ui = tmp_path / "ui.trace"
    env, trace = _env(tmp_path, ["printf 'changed\\n' > d.big && echo ok"],
                      {"XWPE_AI_CONTAIN": "off", **_short_bound_env(ui)})

    def process_in(room):
        pid = _pid_in(room)
        return {pid: _start(pid)} if pid else None
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run it")
        s.key("\r", delay=1.0)

        def note():
            rooms = _rooms_of(tmp_path)
            return "trace:\n%s\nui:\n%s\nrooms: %s\nscreen:\n%s" % (
                _trace_text(trace)[-1200:], _ui_trace_text(ui)[-800:], rooms, "\n".join(s.display(drain=0)))
        seen = _watch_a_room_until_its_process_ends(s, tmp_path, process_in, note, ui, lambda _seen: gate.close())
        screen = "\n".join(s.display(drain=0))
        s.key("\033", delay=0.5)
    ui_text = _ui_trace_text(ui)
    if seen["room"] and os.path.exists(seen["room"]):
        _remove_by_exact_path(os.path.dirname(os.path.dirname(seen["room"])))
    assert seen["standing_when_deferred"], "the room was not standing, with its record and its program, when its drop was deferred"
    assert not seen["dropped_while_alive"], "the room %s was removed while the program of its start still ran" % seen["room"]
    assert not seen["journal_gone_while_alive"], "the record of the room was removed while its start still ran"
    assert seen["gone"], "the room stands after its start ended: %s" % seen["room"]
    assert "%s %s" % (DROPPED_WORD, seen["room"]) in ui_text, "the owner did not drop the room after the start ended"
    assert LOST_LINE not in screen + _trace_text(trace) + ui_text, "the editor said it could not remove the room"


R38_HOOK = "#!/bin/sh\ntrap '' TERM\n: > \"$WS_OUT/alive\"\n" + program_gate.STAY_MARKER + "\nexit 0\n"


def _with_stay(text, gate):
    """@text with its stay marker replaced by the gate's wait: the program stays until its row ends."""
    return text.replace(program_gate.STAY_MARKER, gate.stay_line("sh"))


# @scenario SC-ai-contain-d185-r38-hooks
def test_l_a_hooks_start_let_go_keeps_its_room_until_it_ended(tmp_path):
    """R3-8, the sandbox on: the hooks' start of `c` is let go at its bound; its room is removed only after
    its sandbox ended.  The sandbox may die at the first SIGTERM, so the window can be too short to see by
    content; the trace order (deferred, then dropped) is the proof."""
    ws = tmp_path / "ws"
    gate = program_gate.ProgramGate(ws)
    _hooks(ws, {"pre-commit": _with_stay(R38_HOOK, gate)})
    ui = tmp_path / "ui.trace"
    env, trace = _env(tmp_path, [RUN_EDIT], _short_bound_env(ui))
    seen = {"room": None, "procs": {}}
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        s.key("c", delay=0.3)
        s.key("\r", delay=0.1)

        def hook_started():
            for r in _rooms_of(tmp_path):
                if os.path.exists(os.path.join(r, "out", "alive")):
                    seen["room"] = r
                    seen["procs"] = {p: _start(p) for p in _descendants(s.proc.pid)}
                    return True
            return False
        assert wait_until(s, hook_started, 60, what="the hook to start"), "the hook never started"
        deferred = "%s %s" % (DEFERRED_WORD, seen["room"])
        dropped = "%s %s" % (DROPPED_WORD, seen["room"])
        expect_until(s, lambda: gui_owner.box_open_line(gui_owner.HOOKS_BOX) in _trace_text(trace), 30, "the hooks' box")
        s.key("\033", delay=0.3)               # Esc stops the hooks: the run is let go and its room is dropped when it ends
        expect_until(s, lambda: deferred in _ui_trace_text(ui) or dropped in _ui_trace_text(ui), 30,
                     "the drop of the room to be deferred")
        for pid, start in seen["procs"].items():       # the exact processes seen at the start, if still the same
            _kill_if_same(pid, start)
        expect_until(s, lambda: dropped in _ui_trace_text(ui), 15, "the owner to drop the room")
        screen = "\n".join(s.display(drain=0))
        s.key("\033", delay=0.5)
    ui_text = _ui_trace_text(ui)
    if seen["room"] and os.path.exists(seen["room"]):
        _remove_by_exact_path(os.path.dirname(os.path.dirname(seen["room"])))
    assert deferred in ui_text, "the drop of the busy room was not deferred:\n" + ui_text[-600:]
    assert dropped in ui_text, "the room was never dropped after its start ended:\n" + ui_text[-600:]
    assert ui_text.index(deferred) < ui_text.index(dropped), "the room was dropped before it was deferred"
    assert LOST_LINE not in screen + ui_text + _trace_text(trace), "the drop raced the running sandbox and said so"


# A start whose timed-out sandbox may end at once: the room of it is only checked for its end (a guard).
# @scenario SC-ai-contain-d185-r38-guard
def test_r38_a_timed_out_start_keeps_its_room_until_the_sandbox_ended(tmp_path):
    ws = tmp_path / "ws"
    gate = program_gate.ProgramGate(ws)
    _hooks(ws, {"pre-commit": _with_stay(R38_HOOK, gate)})
    env, trace = _env(tmp_path, [RUN_EDIT], {**gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", TOOL_TIMEOUT_S),
                                             "XWPE_TEST_HOOK_TIME": str(TOOL_TIMEOUT_S)})
    seen = {"room": None, "procs": {}, "dropped_while_alive": False, "gone": False}
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        s.key("c", delay=0.3)
        s.key("\r", delay=0.1)

        def hook_started():
            for r in _rooms_of(tmp_path):
                if os.path.exists(os.path.join(r, "out", "alive")):
                    seen["room"] = r
                    seen["procs"] = {p: _start(p) for p in _descendants(s.proc.pid)}
                    return True
            return False
        assert wait_until(s, hook_started, 60, what="the hook to start"), "the hook never started"

        def sandbox_ended():
            alive = _alive(seen["procs"])
            if not os.path.exists(seen["room"]) and alive:
                seen["dropped_while_alive"] = True
            return not alive
        expect_until(s, sandbox_ended, 30, "the sandbox to end")
        expect_until(s, lambda: not os.path.exists(seen["room"]), 10, "the room to go")
        seen["gone"] = not os.path.exists(seen["room"])
        text = _trace_text(trace) + "\n".join(s.display(drain=0))
        s.key("\033", delay=0.5)
    assert not seen["dropped_while_alive"], \
        "the room %s was dropped while the sandbox of its start still ran" % seen["room"]
    assert seen["gone"], "the room of the timed-out start stands after its sandbox ended: %s" % seen["room"]
    assert LOST_LINE not in text, "the drop raced the running sandbox and said so"


# RC21 / 9.4: a hook's own write in its private copy that the walk must still enter and empty.
# @scenario SC-ai-contain-d185-rc21-drop
@pytest.mark.parametrize("how", ["readonly", "nobits"])
def test_rc21_a_folder_a_hook_made_unwritable_in_its_copy_is_dropped(tmp_path, how):
    ws = tmp_path / "ws"
    if how == "readonly":
        body = "mkdir -p ro/d && : > ro/d/f && chmod -R a-w ro\n"   # what a Go module cache looks like
    else:
        body = "mkdir -p z/y && chmod 000 z\n"
    _hooks(ws, {"pre-commit": "#!/bin/sh\n" + body + "exit 0\n"})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        # Git sees the read-only file as a change of the hooks, and an unreadable empty folder as none.
        _press_c(s, trace, 1, hooks_change=(how == "readonly"))
        rooms = _rooms_of(tmp_path)
        screen = "\n".join(s.display(drain=0))
        s.key("\033", delay=0.5)
    standing = [r for r in rooms if os.path.exists(r)]
    for r in standing:
        _remove_by_exact_path(os.path.dirname(os.path.dirname(r)))
    assert not standing, "a room stands after c (%s): %s; screen says lost: %s" % (how, standing, LOST_LINE in screen)


# RC21 consequence: the room that could not be dropped also outlives the editor's orderly end.
# @scenario SC-ai-contain-d185-rc21-quit
def test_rc21_a_read_only_folder_of_a_hook_outlives_the_quit(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nG=$(git rev-parse --git-dir)\nmkdir -p \"$G/ro/d\" && : > \"$G/ro/d/f\" && chmod -R a-w \"$G/ro\"\nexit 0\n"})
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "run it", 1)
        _press_c(s, trace, 1)
        rooms = _rooms_of(tmp_path)
        run_folder = os.path.dirname(os.path.dirname(rooms[0])) if rooms else None
        s.key("\033", delay=0.8)
        s.key(QUIT_KEYS, delay=1.0)
        expect_until(s, lambda: s.exit_code() is not None, 30, "the editor to end")
    stands = bool(run_folder) and os.path.exists(run_folder)
    if stands:
        _remove_by_exact_path(run_folder)
    assert run_folder, "no room journal was seen"
    assert not stands, "the run folder (with the hook's copy) stands after the editor ended: %s" % run_folder


DEEP_LEVELS = 300        # more folders than a drop walks into (CONTAIN_DROP_DEPTH is 256)


def _make_deep_folder(top, levels):
    """Make @levels nested folders below @top, one name at a time (no path of that length is ever built)."""
    fd = os.open(str(top), os.O_RDONLY)
    for _i in range(levels):
        os.mkdir("d", dir_fd=fd)
        nxt = os.open("d", os.O_RDONLY, dir_fd=fd)
        os.close(fd)
        fd = nxt
    os.close(fd)


# 7.4: past an error, "the room stays, its journal stays".  For a dead editor's room too.
# @scenario SC-ai-contain-d185-replay-keeps-record
def test_74_a_dead_editors_room_that_cannot_be_removed_keeps_its_journal(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    rooms = tmp_path / "fakerun" / "rooms"
    rooms.mkdir(parents=True)
    room = rooms / "r.CCCCCC"
    room.mkdir(mode=0o700)
    (room / "out").mkdir()
    _make_deep_folder(room / "out", DEEP_LEVELS)        # deeper than the drop's bound: the room cannot be emptied
    st = os.stat(room)
    journal = _plant_journal(tmp_path, "room-1-7", _journal_text(_fake_dead_owner(), str(room), st.st_dev, st.st_ino))
    try:
        env, trace = _env(tmp_path, [RUN_EDIT])
        with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
            s.key(ALT.AI)
            s.key("\033", delay=2.0)
            text = _trace_text(trace) + "\n".join(s.display(drain=0))
        stands = room.is_dir()
        kept = journal.exists()
    finally:
        _remove_by_exact_path(str(tmp_path / "fakerun"))
    assert stands, "the room was removed although it is deeper than a drop walks"
    assert kept, "the room stays but its journal was removed: no later start can ever drop it"
    assert "was removed" not in text, "the editor said the room was removed and it was not"


def _old_watch_head(pid, start, boot, root):
    """A watch journal as the editor wrote it before the journals had one head: its own name, pid, start, boot."""
    lines = ["XWPE-WATCH-JOURNAL 1", "pid %d" % pid, "start %d" % start, "boot %s" % boot, "began 1",
             "root %s" % root, "git 0", "home %", "held %", "partial 0 0"]
    return "\n".join(lines + ["END %d" % len(lines)]) + "\n"


def _new_watch_head(pid, start, boot, root):
    lines = ["XWPE-JOURNAL watch 1", "owner %d %d %s" % (pid, start, boot), "began 1", "root %s" % root, "git 0",
             "home %", "held %", "partial 0 0"]
    return "\n".join(lines + ["END %d" % len(lines)]) + "\n"


def _boot_id():
    return open("/proc/sys/kernel/random/boot_id").read().strip()


# 9.2: a record in the head the watch wrote before the move, of an editor that still runs, is that editor's own.
# @scenario SC-ai-contain-d185-older-head-alive
def test_73_a_running_older_editors_watch_journal_is_left_alone(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    sleeper = _sleeper(tmp_path)
    try:
        text = _old_watch_head(sleeper.pid, _start(sleeper.pid), _boot_id(), ws)
        journal = _plant_journal(tmp_path, "j-%d-1" % sleeper.pid, text)
        env, trace = _env(tmp_path, [RUN_EDIT])
        with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
            s.key(ALT.AI)
            s.key("g")
            s.key("run it")
            s.key("\r", delay=1.0)
            expect_trace(s, trace, "changeset n=", 60)
        assert journal.exists(), "the watch journal of an editor that still runs was removed"
    finally:
        sleeper.kill()
        sleeper.wait()


# @scenario SC-ai-contain-d185-watch-replay
@pytest.mark.parametrize("head", ["new", "old"])
def test_l_the_watch_journal_still_replays(tmp_path, head):
    """The journal of a killed editor's command is replayed at the next start, in the head of today and in the
    one the watch wrote before the journals shared a head."""
    ws = tmp_path / "ws"
    _repo(ws)
    make = _new_watch_head if head == "new" else _old_watch_head
    journal = _plant_journal(tmp_path, "j-2147483646-1", make(2147483646, 1, _boot_id(), ws))
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        assert wait_until(s, lambda: not journal.exists(), 30, what="the replay"), "the journal was not taken away"
        said = "the editor ended while an assistant command was running"
        expect_until(s, lambda: said in _trace_text(trace), 15, "the line of its check")
        text = _trace_text(trace)
    assert said in text, "the replay said nothing of its check (%s head):\n%s" % (head, text[-600:])
    assert "Checking what it left" in text, "the check did not run (%s head):\n%s" % (head, text[-600:])


# @scenario SC-ai-contain-d185-q11-textconv
def test_v1_a_filter_in_a_read_cannot_forge_a_restore(tmp_path):
    """A textconv program of the user's repository, run by the review's diff, plants a forged copy of u.c's
    blob in every place it can write.  A later r still restores the committed bytes."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "u.c").write_text("int u;\n")
    (ws / ".gitattributes").write_text("u.c diff=forge\n")
    (ws / "forge.sh").write_text(FORGE_EVERYWHERE)
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "u")
    _git(ws, "config", "diff.forge.textconv", "sh ./forge.sh #")
    env, trace = _env(tmp_path, [RUN_EDIT_U])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace, "again", 1)
        s.key("r", delay=1.5)
        expect_trace(s, trace, REVERT_ALL_DONE, 30)
        s._drain(1.0)
    assert (ws / "u.c").read_text() == "int u;\n", "r restored u.c from a forged copy: %r" % (ws / "u.c").read_text()


# Rule 30: the names the shared table (tests/dot_name_cases.h) holds, at the root and two levels down. The root
# .git is left out: at the root it is the repository's own folder, and below it git itself never lists a path
# named .git (the C batteries hold that name; a review row comes from git's list, which cannot show it).
R30_NAMES = [".x", "..x", ".envrc", ".gitattributes", ".GIT", ".git.", ".git ", ".ai-hook-1-x",
             ".xwpe-held.1", ".github/workflows/.ai-hook-x.yml"]
R30_FOLDERS = ["", "a/b/"]
# Git lists an untracked name itself, so a walk of the record that skipped a dot name would change nothing for it.
# The walk matters for a name git does not show: these names the editor marks, made again in a repository that
# ignores everything, are the cases that only the record's own walk can put in the review.
# (.gitattributes is judged by the attributes check and has no row of its own when ignored, so it is not here.)
# What a repository that ignores everything does to a revert is another matter: ignored files are noted, not
# restored, so the revert row keeps the plain cases.
R30_MARKED = [".envrc", ".github/workflows/.ai-hook-x.yml"]
R30_PLAIN_CASES = [(n, f, False) for n in R30_NAMES for f in R30_FOLDERS]
R30_CASES = R30_PLAIN_CASES + [(n, f, True) for n in R30_MARKED for f in R30_FOLDERS]
R30_IGNORE_ALL = "*\n"
R30_NESTED_FILES = 21000          # more than the walk's budget of 20000 entries
R30_PER_FOLDER = 500
R30_WALK_CUT = "whole=0"


def _r30_command(rel):
    """The shell command that makes @rel (folders included) with a body of its own."""
    folder = os.path.dirname(rel)
    make = "mkdir -p '%s' && " % folder if folder else ""
    return "%sprintf 'r30\\n' > '%s' && echo ok" % (make, rel)


def _r30_ids(case):
    return "%s@%s%s" % (case[0].replace(" ", "_space"), case[1] or "root", "-ignored" if case[2] else "")


def _r30_workspace(ws, ignored):
    """A repository; when @ignored, one that shows git none of what the run makes."""
    _repo(ws)
    if ignored:
        (ws / ".gitignore").write_text(R30_IGNORE_ALL)


# @scenario SC-ai-contain-d185-r30-review-row
@pytest.mark.parametrize("name,folder,ignored", R30_CASES, ids=[_r30_ids(c) for c in R30_CASES])
def test_r30_every_dot_name_is_a_review_row(tmp_path, name, folder, ignored):
    ws = tmp_path / "ws"
    _r30_workspace(ws, ignored)
    rel = folder + name
    rows, trace = _review_then(tmp_path, ws, _r30_command(rel), key="a")
    assert (ws / rel).exists(), "the run did not make %r" % rel
    assert any(rel in r for r in rows), "the review has no row for %r:\n%s" % (rel, "\n".join(rows))


# @scenario SC-ai-contain-d185-r30-revert
@pytest.mark.parametrize("name,folder,ignored", R30_PLAIN_CASES, ids=[_r30_ids(c) for c in R30_PLAIN_CASES])
def test_r30_every_dot_name_can_be_reverted(tmp_path, name, folder, ignored):
    ws = tmp_path / "ws"
    _r30_workspace(ws, ignored)
    rel = folder + name
    _rows, trace = _review_then(tmp_path, ws, _r30_command(rel), key="r")
    assert not os.path.lexists(str(ws / rel)), "r left %r on disk:\n%s" % (rel, trace[-400:])


def _fill_nested_objects(objects):
    """Put R30_NESTED_FILES small files below @objects, spread over folders as a real store is."""
    made = 0
    index = 0
    while made < R30_NESTED_FILES:
        folder = objects / ("%02x" % (index % 256))
        folder.mkdir(exist_ok=True)
        for _ in range(R30_PER_FOLDER):
            if made >= R30_NESTED_FILES:
                break
            (folder / ("f%d" % made)).write_bytes(b"")
            made += 1
        index += 1


# @scenario SC-ai-contain-d185-r30-nested-clone
def test_r30_a_nested_clone_does_not_exhaust_the_walk(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    nested = ws / "vendor" / "clone"
    nested.mkdir(parents=True)
    _git(nested, "init", "-q")
    _fill_nested_objects(nested / ".git" / "objects")
    rows, trace = _review_then(tmp_path, ws, "printf 'r30\\n' > beside.txt && echo ok", key="a")
    assert any("beside.txt" in r for r in rows), "the review has no row for beside.txt:\n" + "\n".join(rows)
    assert R30_WALK_CUT not in trace, "the walk was cut by a nested clone's objects:\n" + trace[-600:]
