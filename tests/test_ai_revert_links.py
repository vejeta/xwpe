"""r makes a link again that the run changed: in the same session and at the next start, with git and without.

The link was never committed as it stands, so nothing but the checkpoint knows where it led.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_links.py
"""
import os

import pytest

from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_revert_basket import _review, _ws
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
