"""r on a disk that takes two spellings of a name for one (macOS): what the run wrote under the other spelling is his.

On a disk that tells the two apart the other spelling is a file of the run's own, which other files of rows play, so
those rows need a disk of the first kind.  The rows with his own spelling say what they are compared with, and run
everywhere.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_one_name.py
"""
import os

import pytest

from build_config import requires
from host_tools import needs
from test_ai_revert_basket import ALL, _in_basket, _r, _review, _ws

pytestmark = [pytest.mark.wpe_row_budget(120), requires("enable-ai")]

HIS_TEXT = "his words, in no commit\n"
SPELLED = {"his-spelling": ("Notes.txt", "Link", "Src"), "the-other-spelling": ("notes.txt", "link", "src")}
RUNS = {
    "written-over": "echo run > {file}",
    "written-again": "mv Notes.txt ../went; echo run > {file}",
    "renamed-and-changed": "mv Notes.txt t; mv t {file}; echo run >> {file}",
    "link": "mv Link ../went; ln -s made.txt {link}",
    "in-a-folder": "mv Src t; mv t {folder}; echo run > {folder}/Inner.txt",
}
# Without git the checkpoint holds no copy of a file in a folder below.
CASES = [(run, held) for run in RUNS for held in ("no-git", "git") if (run, held) != ("in-a-folder", "no-git")]


def _stand(top):
    """What each of his names is: a link with the place it leads to, or a file with its text."""
    stand = {}
    for folder, folders, files in os.walk(top):
        for name in folders + files:
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, top)
            if rel.lower() in ("notes.txt", "link", "src/inner.txt"):
                stand[rel] = "-> " + os.readlink(path) if os.path.islink(path) else open(path).read()
    return stand


# @scenario SC-ai-revert-links-05
@pytest.mark.parametrize("run,held", CASES, ids=["%s-%s" % case for case in CASES])
@pytest.mark.parametrize("spelled", ["his-spelling", pytest.param("the-other-spelling", marks=needs("fact:one-name-disk"))])
def test_r_gives_back_what_he_had_under_the_name_he_gave_it(tmp_path, spelled, run, held):
    """After r each name of his is spelled as he spelled it and holds what it held, and no other spelling is beside it."""
    file, link, folder = SPELLED[spelled]
    ws = _ws(tmp_path, RUNS[run].format(file=file, link=link, folder=folder), held != "no-git")
    (ws.dir / "Src").mkdir()
    (ws.dir / "Notes.txt").write_text("as committed\n")
    (ws.dir / "Src" / "Inner.txt").write_text("as committed\n")
    os.symlink("old.txt", ws.dir / "Link")
    if held == "git":
        for name in ("Notes.txt", "Link", "Src/Inner.txt"):
            ws.commit(name)
    (ws.dir / "Notes.txt").write_text(HIS_TEXT)
    (ws.dir / "Src" / "Inner.txt").write_text(HIS_TEXT)
    os.unlink(ws.dir / "Link")
    os.symlink("his place", ws.dir / "Link")
    before = _stand(ws.dir)
    assert len(before) == 3, before
    with ws.start():
        _review(ws)
        assert _stand(ws.dir) != before, "the run changed nothing"
        screen = _r(ws)
    assert _stand(ws.dir) == before, "%s\nbasket %s\n%s" % (_stand(ws.dir), _in_basket(ws), screen)
    assert ALL in screen, screen
