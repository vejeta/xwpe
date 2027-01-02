"""r on a disk that takes two spellings of a name for one (macOS): what the run wrote under the other spelling is his.

On a disk that tells the two apart the other spelling is a file of the run's own, which other files of rows play, so
those rows need a disk of the first kind.  The rows with his own spelling say what they are compared with, and run
everywhere.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_one_name.py
"""
import os
import unicodedata

import pytest

from build_config import requires
from host_tools import needs
from test_ai_host_review_turn import shown
from test_ai_revert_basket import ALL, _in_basket, _r, _review, _ws

pytestmark = [pytest.mark.wpe_row_budget(120), requires("enable-ai")]

ONE_NAME = needs("fact:one-name-disk")
HIS_TEXT = "his words, in no commit\n"
ACCENT = "caf\u00e9.txt"            # the accent in one piece, and below in two
SPELLED = {"his-spelling": ("Notes.txt", "Link", "Src", ACCENT),
           "the-other-spelling": ("notes.txt", "link", "src", "cafe\u0301.txt")}
RUNS = {
    "written-over": "echo run > {file}",
    "written-again": "mv Notes.txt ../went; echo run > {file}",
    "renamed-and-changed": "mv Notes.txt t; mv t {file}; echo run >> {file}",
    "accent": "mv " + ACCENT + " ../went; echo run > {accent}",
    "link": "mv Link ../went; ln -s made.txt {link}",
    "in-a-folder": "mv Src t; mv t {folder}; echo run > {folder}/Inner.txt",
}
# Without git the checkpoint holds no copy of a file in a folder below.
CASES = [(run, held) for run in RUNS for held in ("no-git", "git") if (run, held) != ("in-a-folder", "no-git")]


def _stand(top):
    """What each name of his is: a link with the place it leads to, a file with its text, or a folder."""
    stand = {}
    for folder, folders, files in os.walk(top):
        for name in folders + files:
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, top)
            if unicodedata.normalize("NFC", rel).lower() not in ("notes.txt", ACCENT, "link", "src", "src/inner.txt"):
                continue                      # git's, and the editor's own
            if os.path.islink(path):
                stand[rel] = "-> " + os.readlink(path)
            else:
                stand[rel] = "folder" if os.path.isdir(path) else open(path).read()
    return stand


def _his(ws, held):
    """His four names: each committed, when there is a git, and changed since."""
    (ws.dir / "Src").mkdir()
    for name in ("Notes.txt", ACCENT, "Src/Inner.txt"):
        (ws.dir / name).write_text("as committed\n")
    os.symlink("old.txt", ws.dir / "Link")
    if held == "git":
        for name in ("Notes.txt", ACCENT, "Link", "Src/Inner.txt"):
            ws.commit(name)
    for name in ("Notes.txt", ACCENT, "Src/Inner.txt"):
        (ws.dir / name).write_text(HIS_TEXT)
    os.unlink(ws.dir / "Link")
    os.symlink("his place", ws.dir / "Link")


# @scenario SC-ai-revert-links-05
@pytest.mark.parametrize("run,held", CASES, ids=["%s-%s" % case for case in CASES])
@pytest.mark.parametrize("spelled", ["his-spelling", pytest.param("the-other-spelling", marks=ONE_NAME)])
def test_r_gives_back_what_he_had_under_the_name_he_gave_it(tmp_path, spelled, run, held):
    """After r each name of his is spelled as he spelled it and holds what it held, and no other spelling is beside it."""
    file, link, folder, accent = SPELLED[spelled]
    ws = _ws(tmp_path, RUNS[run].format(file=file, link=link, folder=folder, accent=accent), held != "no-git")
    _his(ws, held)
    before = _stand(ws.dir)
    assert set(before) == {"Notes.txt", ACCENT, "Link", "Src", "Src/Inner.txt"}, before
    with ws.start():
        _review(ws)
        assert _stand(ws.dir) != before, "the run changed nothing"
        screen = _r(ws)
    assert _stand(ws.dir) == before, "%s\nbasket %s\n%s" % (_stand(ws.dir), _in_basket(ws), screen)
    assert ALL in screen, screen


# @scenario SC-ai-revert-links-06
@ONE_NAME
@pytest.mark.parametrize("run", ["written-again", "accent", "in-a-folder"])
def test_r_gives_it_back_also_where_gits_settings_are_of_another_system(tmp_path, run):
    """A repository made on Linux says there that spellings are told apart: git then calls his tracked file a new one."""
    file, link, folder, accent = SPELLED["the-other-spelling"]
    ws = _ws(tmp_path, RUNS[run].format(file=file, link=link, folder=folder, accent=accent))
    _his(ws, "git")
    ws.git("config", "core.ignorecase", "false")
    ws.git("config", "core.precomposeunicode", "false")
    before = _stand(ws.dir)
    with ws.start():
        _review(ws)
        screen = _r(ws)
    assert _stand(ws.dir) == before, "%s\nbasket %s\n%s" % (_stand(ws.dir), _in_basket(ws), screen)
    assert ALL in screen and not _in_basket(ws), "%s\n%s" % (_in_basket(ws), screen)


# @scenario SC-ai-revert-links-06
@ONE_NAME
@pytest.mark.parametrize("was", ["empty-folder", "tracked-file"])
def test_the_review_names_what_is_new_and_nothing_he_left_alone(tmp_path, was):
    """His untracked file, its accent in two pieces, is no row; a repository made where a name of his was is shown whole."""
    ws = _ws(tmp_path, "mv Lib ../went; git init -q --template= lib; echo run > lib/new.txt")
    _his(ws, "git")
    if was == "tracked-file":
        (ws.dir / "Lib").write_text("as committed\n")
        ws.commit("Lib")
    else:
        (ws.dir / "Lib").mkdir()
    (ws.dir / "nai\u0308ve.txt").write_text(HIS_TEXT)
    with ws.start():
        _review(ws)
        said = shown(ws.s)
        screen = _r(ws)
    assert "new.txt" in said and "ve.txt" not in said, said
    assert (ws.dir / "nai\u0308ve.txt").read_text() == HIS_TEXT
    assert not (ws.dir / "lib" / "new.txt").exists(), screen


# @scenario SC-ai-revert-links-06
@ONE_NAME
def test_r_leaves_a_folder_the_name_he_gave_it_since_his_commit(tmp_path):
    """He renamed Src to src, which git does not see there: r puts a file of it back and leaves the folder his name."""
    ws = _ws(tmp_path, "echo run > src/Inner.txt")
    _his(ws, "git")
    os.rename(ws.dir / "Src", ws.dir / "aside")
    os.rename(ws.dir / "aside", ws.dir / "src")
    before = _stand(ws.dir)
    assert "src" in before, before
    with ws.start():
        _review(ws)
        screen = _r(ws)
    assert _stand(ws.dir) == before, "%s\n%s" % (_stand(ws.dir), screen)
    assert ALL in screen, screen
