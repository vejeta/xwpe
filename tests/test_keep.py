"""The keeper (`xwpe-contain --keep <group>`, xwpe-keep.c): a member of the group of an assistant's command, which ends
that group when the editor is gone and never signals a program that is not in it.

The rows speak the keeper's protocol alone, with no editor: each one runs a walk of tests/keep_walk.py in a user and
process namespace of its own, where the number the next process gets can be chosen.  The editor-level rows are
tests/test_ai_host_dies_with_editor.py, the record's rows tests/test_child.c.
"""
import os
import sys

import pytest

import gui_owner
from host_tools import needs
from wpe_driver import WPE_BIN

HELPER = os.path.join(os.path.dirname(os.path.abspath(WPE_BIN)), "xwpe-contain")
WALK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "keep_walk.py")
NAMESPACE = ["unshare", "-Urp", "--fork", "--mount-proc"]
WALK_BOUND_S = 60

pytestmark = [pytest.mark.skipif(not os.access(HELPER, os.X_OK), reason="no xwpe-contain beside the editor"),
              needs("fact:plain-userns")]


def _walk(folder, name):
    done = gui_owner.run_tool(NAMESPACE + [sys.executable, "-I", WALK, HELPER, name], WALK_BOUND_S, cwd=str(folder),
                              extra_env={"XWPE_TEST_TOOLS": "unshare"})
    assert done.returncode == 0, "walk %s: %s" % (name, done.stdout)


# @scenario SC-ai-group-keeper
def test_number_is_given_to_nobody(tmp_path):
    """The keeper alone in its group keeps the number; after the let go the system gives it out.  What keeps it is the
    keeper's place in the command's session, whose number is the group's: red when the keeper leaves that session, not
    when it only leaves the group (the rows of the orders are red then)."""
    _walk(tmp_path, "number")


# @scenario SC-ai-group-keeper
def test_users_leader_with_the_old_number_lives(tmp_path):
    """Orders and the end of the socket, after the record was closed, do not reach a program that leads the old number."""
    _walk(tmp_path, "leader")


# @scenario SC-ai-group-keeper
def test_users_pipeline_with_the_old_number_lives(tmp_path):
    """The same for a pipeline whose leader has gone."""
    _walk(tmp_path, "pipeline")


# @scenario SC-ai-group-keeper
def test_group_ends_when_the_editors_end_closes(tmp_path):
    """A job, one that ignores SIGTERM, and what a gone leader left are ended."""
    _walk(tmp_path, "gone")


# @scenario SC-ai-group-keeper
def test_group_ends_when_the_editor_leaves_an_answer_unread(tmp_path):
    """The socket then ends with a reset, not with the end of file."""
    _walk(tmp_path, "unread")


# @scenario SC-ai-group-keeper
def test_orders_reach_the_group_and_a_let_go_leaves_it(tmp_path):
    _walk(tmp_path, "orders")


# @scenario SC-ai-group-keeper
def test_stopped_group_is_ended_when_it_goes_on(tmp_path):
    """A stopped keeper answers nothing and ends nothing; what it was told it does once the group goes on."""
    _walk(tmp_path, "stopped")


# @scenario SC-ai-group-keeper-rest
def test_the_keeper_of_a_command_at_rest_sleeps(tmp_path):
    """A chat left open for hours wakes nothing, and after a kill the keeper still says when its engine was over."""
    _walk(tmp_path, "rest")


# @scenario SC-ai-group-keeper-rest
def test_the_words_go_into_the_file_handed_last(tmp_path):
    """The run's file while a run is open, the command's own before and after it."""
    _walk(tmp_path, "switch")
