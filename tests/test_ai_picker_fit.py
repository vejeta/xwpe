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


def _two_folders_run(tmp_path):
    """The agent reads a file of two folders outside the workspace, the user
    opens each with "this folder", then Alt-A > Read folders lists both.
    Returns the tree and the text of the picker's box."""
    tree = scope.Tree(tmp_path)
    first, second = str(tree.out / "a.txt"), str(tree.other / "e.txt")
    state = {}

    def list_folders(s, server):
        s.key(ALT.AI, delay=0.6)
        s.key("r", delay=0.8)                       # Read folders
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
