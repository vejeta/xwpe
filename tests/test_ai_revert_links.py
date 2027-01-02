"""r makes a link again that the run changed: in the same session and at the next start, with git and without.

The link was never committed as it stands, so nothing but the checkpoint knows where it led.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_links.py
"""
import os

import pytest

from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_revert_basket import _again, _r, _review, _ws
from wpe_driver import wait_screen, wait_until

pytestmark = [pytest.mark.wpe_row_budget(120), requires("enable-ai")]

HIS = "his own place"                       # where his link leads: a place with a blank, that nobody committed
WAITS = "for your review"
REVERTED = "changeset revert all failed="
WAYS = {
    "elsewhere": "ln -sfn made.txt link",
    "a-file": "mv link ../went; echo run > link",
    "gone": "mv link ../went",
    "his-file-over-it": "mv loose.txt link",
}


def _links(tmp_path, git, tracked, command):
    ws = _ws(tmp_path, command, git)
    os.symlink("old.txt", ws.dir / "link")
    if git and tracked:
        ws.commit("link")
    os.unlink(ws.dir / "link")
    os.symlink(HIS, ws.dir / "link")
    (ws.dir / "loose.txt").write_text("his loose file\n")
    return ws


# @scenario SC-ai-revert-links-01
@pytest.mark.parametrize("when", ["now", "next-start"])
@pytest.mark.parametrize("held", ["git", "git-untracked", "no-git"])
@pytest.mark.parametrize("way", list(WAYS))
def test_r_makes_his_link_again(tmp_path, way, held, when):
    """Whatever the run did to a link, r leads it where it led, and his file that was moved over it is not lost."""
    ws = _links(tmp_path, held != "no-git", held == "git", WAYS[way])
    with ws.start() as s:
        screen = _review(ws)
        if when == "now":
            ws.answer("r")
            assert wait_until(s, lambda: REVERTED in ws.trace(), 60, what="the revert"), shown(s)
            screen = shown(s)
    if when == "next-start":
        with ws.start() as s:
            assert wait_screen(s, WAITS, 30), shown(s)
            ws.open_it()
            screen = shown(s)
            ws.answer("r")
            assert wait_until(s, lambda: REVERTED in ws.trace(), 60, what="the revert"), shown(s)
            screen += shown(s)
    link = ws.dir / "link"
    assert link.is_symlink() and os.readlink(link) == HIS, screen
    assert "link:1: [AI] changed, no copy" not in screen and "link:1: [AI] removed, no copy" not in screen, screen
    if way == "his-file-over-it":
        found = [os.path.join(d, n) for top in (str(ws.dir), ws.env["HOME"]) for d, _, names in os.walk(top) for n in names]
        assert any(os.path.isfile(p) and open(p, errors="replace").read() == "his loose file\n" for p in found), screen


# A name as its two spellings of an accent, and one the run writes with another case: on a disk that takes two spellings
# for one name (macOS) the run's command meets his link, elsewhere it makes one of its own.
SPELLED = {
    "accent-in-one": ("enlac\u00e9", "enlac\u00e9"),
    "accent-apart": ("enlace\u0301", "enlace\u0301"),
    "the-other-accent": ("enlac\u00e9", "enlace\u0301"),
    "the-other-case": ("Link", "link"),
}


# @scenario SC-ai-revert-links-04
@pytest.mark.parametrize("held", ["git", "git-untracked", "no-git"])
@pytest.mark.parametrize("spelled", list(SPELLED))
def test_r_makes_his_link_again_whatever_its_name_is_spelled_like(tmp_path, spelled, held):
    """His link leads where it led, under the name he gave it, and no link of the run's is left beside it."""
    his, runs = SPELLED[spelled]
    place = "su caf\u00e9"
    ws = _ws(tmp_path, "ln -sfn made.txt '%s'" % runs, held != "no-git")
    os.symlink("old.txt", ws.dir / his)
    if held == "git":
        ws.commit(his)
    os.unlink(ws.dir / his)
    os.symlink(place, ws.dir / his)

    def links():
        return {n: os.readlink(ws.dir / n) for n in os.listdir(ws.dir) if (ws.dir / n).is_symlink()}
    before = links()
    with ws.start() as s:
        _review(ws)
        assert "made.txt" in links().values()
        _r(ws)
        screen = shown(s)
    assert os.readlink(ws.dir / his) == place, screen
    assert links() == before, screen


BACK_WAYS = dict(WAYS, **{"new-link": "ln -s made.txt fresh", "over-a-file": "ln -sf made.txt old.txt"})
NAMES = ("link", "fresh", "old.txt")


def _stand(ws):
    """What each name is: a link with the place it leads to, a file with its text, or None."""
    stand = {}
    for name in NAMES:
        path = ws.dir / name
        stand[name] = "-> " + os.readlink(path) if path.is_symlink() else path.read_text() if path.exists() else None
    return stand


GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])


# @scenario SC-ai-revert-links-02
@GIT
@pytest.mark.parametrize("way", list(BACK_WAYS))
def test_r_again_makes_the_runs_link_again_and_once_more_his(tmp_path, way, git):
    """The way back holds a link as it holds a file: r again leaves each name as the run had left it, and r after
    that as it was before the run."""
    ws = _links(tmp_path, git, True, BACK_WAYS[way])
    his = _stand(ws)
    with ws.start() as s:
        _review(ws)
        runs = _stand(ws)
        assert runs != his
        _r(ws)
        assert _stand(ws) == his, shown(s)
        _again(ws)
        _r(ws, 2)
        assert _stand(ws) == runs, shown(s)
        files = 2 if way == "his-file-over-it" and not git else 1      # git does not list the name his loose file had
        assert "brought back: %d file" % files in shown(s), shown(s)
        _again(ws)
        _r(ws, 3)
        assert _stand(ws) == his, shown(s)


# @scenario SC-ai-revert-links-03
@GIT
@pytest.mark.parametrize("later", ["another-link", "a-file"])
def test_r_again_leaves_a_link_he_led_elsewhere_since(tmp_path, later, git):
    """He puts another link, or a file, at the name after the revert: r again names it and leaves it."""
    ws = _links(tmp_path, git, True, WAYS["elsewhere"])
    with ws.start() as s:
        _review(ws)
        _r(ws)
        os.unlink(ws.dir / "link")
        if later == "a-file":
            (ws.dir / "link").write_text("his later work\n")
        else:
            os.symlink("his later place", ws.dir / "link")
        mine = _stand(ws)
        _again(ws)
        assert "link (changed since" in " ".join(shown(s).split()), shown(s)
        _r(ws, 2)
        assert _stand(ws) == mine, shown(s)
