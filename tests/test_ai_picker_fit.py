"""The assistant's list pickers fit their rows to the cells the box has.

The Read folders picker lists the folders the user opened for the session.
Two of them usually share a long start (the same project, the same home), so
a row cut at its right edge reads the same as the other.  The picker now
keeps the end of each folder, the part that tells them apart, and counts the
box's width in cells.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_picker_fit.py
"""
from build_config import requires
from wpe_driver import ALT, box_text

import test_ai_read_scope as scope

pytestmark = requires("enable-ai")


def _deep_folder(tmp_path, parts, last):
    """A folder of @parts names (each a run of a letter) under @tmp_path, its
    own name @last, holding the secret the read tests look for."""
    folder = tmp_path
    for part in parts:
        folder = folder / part
    folder = folder / last
    folder.mkdir(parents=True)
    (folder / "a.txt").write_text(scope.SECRET + " a\n")
    return folder


def _two_folders_run(tmp_path, out=None, widen_to=None):
    """The agent reads a file of two folders outside the workspace, the user
    opens each with "this folder", then Alt-A > Read folders lists both.
    @out: the first folder, instead of the tree's own; @widen_to: the columns
    the screen is made while the list is open.
    Returns the tree and the text of the picker's box."""
    tree = scope.Tree(tmp_path)
    if out is not None:
        tree.out = out
    first, second = str(tree.out / "a.txt"), str(tree.other / "e.txt")
    state = {}

    def list_folders(s, server):
        s.key(ALT.AI, delay=0.6)
        s.key("r", delay=0.8)                       # Read folders
        if widen_to:
            s.resize(widen_to, 30)
        state["box"] = box_text(s.display(), scope.PICKER_TITLE)
        state["screen"] = "\n".join(s.display())
        s.key("\033", delay=0.4)

    scope._agent_run(
        tree, ["TOOL read_file %s" % first, "TOOL read_file %s" % second],
        "ask", ["f", "f"], then=list_folders)
    return tree, state


# @scenario SC-ai-agent-131
def test_read_folders_picker_tells_two_folders_of_one_start_apart(tmp_path):
    """Two granted folders that share their whole start but for the last name
    are each shown by their end, so the rows differ and name their folder."""
    tree, state = _two_folders_run(tmp_path)
    assert "/" + tree.out.name in state["box"], \
        "the picker does not show the folder %s:\n%s" % (tree.out.name, state["screen"])
    assert "/" + tree.other.name in state["box"], \
        "the picker does not show the folder %s:\n%s" % (tree.other.name, state["screen"])


LONG_PART = 30                      # cells of each of two folders above the granted one
WIDE_COLS = 150
FRAME_COLS = 12                      # the list's border, margin and scroll column
TAIL_NAME = "tail_one"
BYTE_PART = 200                      # bytes of each of three folders: a path of 600 bytes and more


# @scenario SC-ai-agent-132
def test_read_folders_picker_is_laid_out_again_when_the_screen_grows(tmp_path):
    """A folder of about a hundred cells is cut on the 80 column screen the
    list was opened on; made 150 columns wide with the list open, the list is
    as wide as the folder and shows it whole."""
    out = _deep_folder(tmp_path, ["w" * LONG_PART, "v" * LONG_PART], "out_dir")
    # The screen is made wide enough for the folder wherever the run's folder
    # is (a user's path is as long as it is): the folder and the list's frame.
    wide = max(WIDE_COLS, len(str(out)) + FRAME_COLS)
    tree, state = _two_folders_run(tmp_path, out=out, widen_to=wide)
    assert str(tree.out) in state["box"], \
        "the list was not laid out again for the wider screen:\n" + state["screen"]


# @scenario SC-ai-agent-133
def test_read_folders_picker_keeps_the_end_of_a_folder_of_600_bytes(tmp_path):
    """A granted folder of more than 600 bytes still shows its last name: the
    list is given the folder itself, not a copy cut at 600 bytes."""
    out = _deep_folder(tmp_path, ["s" * BYTE_PART] * 3, TAIL_NAME)
    tree, state = _two_folders_run(tmp_path, out=out)
    assert len(str(tree.out).encode()) > 600, "the folder is not as long as the row needs"
    assert TAIL_NAME in state["box"], \
        "the list lost the end of the folder:\n" + state["screen"]
