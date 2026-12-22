"""AI assistant -- how long a checkpoint's folder below the state folder lives.

The checkpoint keeps copies of the user's files in <state>/xwpe/checkpoints/<time>-<pid>.  A review that
was answered leaves no folder after the editor ends; a review nobody answered leaves it, and the next start
keeps it 30 days and names it in the assistant's pane once; the folder of an editor that is gone with
nothing unreviewed is removed at a start; the folder of an editor that still runs is never touched.

Every row uses a state folder of its own, made beside the workspace.  The user's own state folder is never
read or listed.
"""
import os
import subprocess

import pytest

from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_screen, pane_text_with_history
from test_ai_changeset import _git_repo, ORIG, _wait_review, _review_missing

pytestmark = [
    requires("enable-ai"),
    needs("git"),
]

NO_SUCH_PID = 2147483646
RECORD = "owner.rec"
ANSWERED = "review was not answered"
DAY_S = 86400


def _state(tmp_path):
    """The state folder of the row: beside the workspace, never the user's."""
    return tmp_path.parent / (tmp_path.name + ".state")


def _checkpoints(tmp_path):
    return _state(tmp_path) / "xwpe" / "checkpoints"


def _env(tmp_path, reply):
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(_state(tmp_path)),
    }


def _rewrite_reply(tmp_path):
    return "TOOL write_file %s\nint main(void){return 99;}\n@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c")


def _boot_word():
    with open("/proc/sys/kernel/random/boot_id") as f:
        return f.read().strip()


def _start_ticks(pid):
    with open("/proc/%d/stat" % pid) as f:
        return int(f.read().rsplit(")", 1)[1].split()[19])


def _folder(tmp_path, name, owner_line, state):
    """A checkpoint folder as an editor leaves it: a copy, a read-only subfolder and its record."""
    d = _checkpoints(tmp_path) / name
    d.mkdir(parents=True, mode=0o700)
    (d / "0").write_text("copy\n")
    sub = d / "ro"
    sub.mkdir()
    (sub / "1").write_text("copy\n")
    sub.chmod(0o555)
    rec = d / RECORD
    rec.write_text("XWPE-JOURNAL ckdir 1\n%s\nstate %s\n" % (owner_line, state))
    rec.chmod(0o600)
    return d


def _dead(tmp_path, name, state):
    return _folder(tmp_path, name, "owner %d 1 %s" % (NO_SUCH_PID, _boot_word()), state)


def _session(tmp_path, reply="DONE nothing"):
    return WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path, reply))


def _run_and_answer(tmp_path, key):
    """Run the assistant, answer the review with @key (None: leave it open) and end the editor."""
    _git_repo(tmp_path)
    with _session(tmp_path, _rewrite_reply(tmp_path)) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        assert _wait_review(s), _review_missing(s)
        if key:
            s.key(key, delay=1.5)
            s._drain(1.0)
    return _checkpoints(tmp_path)


def _entries(folder):
    return sorted(p.name for p in folder.iterdir()) if folder.exists() else []


def _open_pane(s):
    s.key(ALT.AI)
    s.key("g")
    s.key("hello", delay=0.3)


def test_a_review_that_was_answered_leaves_no_folder_after_the_end(tmp_path):
    """Keep all, then the end of the editor: nothing is left below checkpoints/.

    Red before: the <time>-<pid> folder stayed after every end."""
    folder = _run_and_answer(tmp_path, "a")
    assert _entries(folder) == [], _entries(folder)


def test_a_revert_that_was_answered_leaves_no_folder_after_the_end(tmp_path):
    folder = _run_and_answer(tmp_path, "r")
    assert _entries(folder) == [], _entries(folder)


def test_a_review_nobody_answered_keeps_its_folder_and_marks_it_unreviewed(tmp_path):
    folder = _run_and_answer(tmp_path, None)
    names = _entries(folder)
    assert len(names) == 1, names
    record = (folder / names[0] / RECORD).read_text()
    assert record.splitlines()[0] == "XWPE-JOURNAL ckdir 1" and record.endswith("state unreviewed\n"), record


def test_a_start_removes_what_an_editor_that_is_gone_left_with_nothing_unreviewed(tmp_path):
    """A settled folder of a dead editor goes at a start, a read-only subfolder in it too; an unreviewed one
    stays, so does a folder with no record, and a link is not followed.

    Red before: nothing removed any of them."""
    _git_repo(tmp_path)
    _dead(tmp_path, "100-1", "settled")
    _dead(tmp_path, "200-2", "unreviewed")
    bare = _checkpoints(tmp_path) / "300-3"
    bare.mkdir()
    (bare / "0").write_text("copy\n")
    target = tmp_path / "linked-target"
    target.mkdir()
    (target / "keep").write_text("x\n")
    (_checkpoints(tmp_path) / "400-4").symlink_to(target)
    with _session(tmp_path) as s:
        s.key(ALT.AI)
        s._drain(1.0)
    left = _entries(_checkpoints(tmp_path))
    assert "100-1" not in left, left
    assert {"200-2", "300-3", "400-4"} <= set(left), left
    assert (target / "keep").exists()
    for p in _checkpoints(tmp_path).glob("*/ro"):
        p.chmod(0o755)


def test_an_unreviewed_folder_older_than_thirty_days_goes_and_a_younger_one_stays(tmp_path):
    _git_repo(tmp_path)
    old = _dead(tmp_path, "100-1", "unreviewed")
    young = _dead(tmp_path, "200-2", "unreviewed")
    then = (old / RECORD).stat().st_mtime - 31 * DAY_S
    os.utime(old / RECORD, (then, then))
    with _session(tmp_path) as s:
        s.key(ALT.AI)
        s._drain(1.0)
    left = _entries(_checkpoints(tmp_path))
    assert "100-1" not in left and "200-2" in left, left
    for p in _checkpoints(tmp_path).glob("*/ro"):
        p.chmod(0o755)


def test_the_folder_of_an_editor_that_still_runs_is_never_touched(tmp_path):
    """The owner is a live process told apart by pid, start time and boot: its settled folder stays."""
    _git_repo(tmp_path)
    live = subprocess.Popen(["sleep", "600"])
    try:
        owner = "owner %d %d %s" % (live.pid, _start_ticks(live.pid), _boot_word())
        _folder(tmp_path, "100-%d" % live.pid, owner, "settled")
        with _session(tmp_path) as s:
            s.key(ALT.AI)
            s._drain(1.0)
        assert "100-%d" % live.pid in _entries(_checkpoints(tmp_path))
    finally:
        live.terminate()
        live.wait()
        for p in _checkpoints(tmp_path).glob("*/ro"):
            p.chmod(0o755)


def test_the_pane_names_an_unreviewed_folder_once_with_its_place(tmp_path):
    _git_repo(tmp_path)
    _dead(tmp_path, "200-2", "unreviewed")
    with _session(tmp_path) as s:
        _open_pane(s)
        s.key("\r", delay=1.5)
        assert wait_screen(s, ANSWERED, 20), "\n".join(s.display(drain=0))
        s.key("again", delay=0.3)
        s.key("\r", delay=1.5)
        s._drain(1.0)
        text = " ".join(pane_text_with_history(s, [ANSWERED, "200-2"]))
        assert text.count(ANSWERED) == 1, text
        assert "200-2" in text, text
    for p in _checkpoints(tmp_path).glob("*/ro"):
        p.chmod(0o755)
