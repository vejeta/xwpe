"""Everyday git acts in a session go through: with one question where the settings change, with none elsewhere.

tests/test_ai_git_asked.py holds the question itself.  Here each act is one a user types without a thought, and
the row says how many boxes he may see for it: a refusal is as wrong as a box too many.
"""
import pytest

from build_config import requires
from contain_support import read_text
from gui_owner import box_settled
from host_tools import needs
from test_ai_contain_host_git_held import WAIT_S, Session, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import COMMIT, REMOTE, _box, _boxes, _screen
from wpe_driver import wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

#: git takes no submodule from a folder of this machine unless it is told to.
LOCAL = "git -c protocol.file.allow=always submodule "

#: The repository names a submodule that this clone has not fetched yet, as after `git clone`.
UNFETCHED = (REMOTE + " && " + LOCAL + "-q add \"$PWD/lib\" sub && " + COMMIT + " -m sub && "
             "git submodule -q deinit -f sub && rm -rf .git/modules && git config --remove-section submodule.sub; "
             "test ! -e sub/l")


def _through(tmp_path, home, act, before=REMOTE, key="y"):
    """One session that runs @act, each of its boxes answered with @key; what it printed, its workspace, the
    boxes' screens."""
    run = Session(tmp_path, home, before=before, plant=act + "; echo act=$?")
    up = run.ws / "engine.up"
    boxes = []
    with run.editor() as s:
        run.ask(s)
        while True:
            seen = len(boxes)
            assert wait_until(s, lambda: up.exists() or _boxes(run) > seen, WAIT_S, what="a box or the end"), _screen(s)
            if _boxes(run) == seen:
                break
            boxes.append(_box(run, s, count=seen + 1))
            s.key(key, delay=0.8)
        s._drain(0.8)
        out = read_text(run.ws / "plant.out")
        run.end_engine(s)
    assert not (run.ws / ".git" / "config.lock").exists()
    assert "act=" in out, out
    return out, run.ws, boxes


IN_SUB = " && cd sub && test -e l && " + COMMIT + " --allow-empty -m in-sub"


@pytest.mark.parametrize("act,count", [
    (LOCAL + "update --init" + IN_SUB, 1),
    (LOCAL + "update --init sub" + IN_SUB, 1),
    (LOCAL + "init && " + LOCAL + "update" + IN_SUB, 1),
    (LOCAL + "update --init && " + LOCAL + "update --init", 1),
    (LOCAL + "add \"$PWD/lib\" other && cd other && test -e l", 1),
    ("git -c protocol.file.allow=always clone -q --recurse-submodules . into && test -e into/sub/l", 0),
    ("git submodule update --init; test ! -e sub/l", 0),   # git's own no to such an address: nothing to ask
], ids=["update-init", "update-init-path", "init-then-update", "twice", "add", "clone-recursive", "not-allowed"])
def test_a_submodule_is_fetched_and_worked_in(tmp_path, home, act, count):
    out, ws, boxes = _through(tmp_path, home, act, UNFETCHED)
    assert "act=0" in out and len(boxes) == count, out + "\n".join(boxes)
    sh("git status --porcelain && git fsck", ws)


@pytest.mark.parametrize("act,count", [
    ("git worktree add -q wt && cd wt && " + COMMIT + " --allow-empty -m in-wt", 0),
    ("git clone -q lib copy && cd copy && git config user.name New && git gc -q", 0),
    ("git gc -q", 0),
    ("printf '\\n[empty]\\n' > e && git config --file .git/config --list > /dev/null", 0),
    ("git config --comment why user.name New", 1),
], ids=["worktree", "clone", "gc", "read", "comment"])
def test_everyday_work_goes_through(tmp_path, home, act, count):
    out, ws, boxes = _through(tmp_path, home, act)
    assert "act=0" in out and len(boxes) == count, out + "\n".join(boxes)
    sh("git status --porcelain && git fsck", ws)
