"""The review's reads and the line that names ignored files, second set of rows.

The rows that need a write at an exact point of the review run the editor under gdb with
breakpoints on the review's own functions, so each write lands there at any speed of the machine.
"""
import pytest

from test_ai_contain_d185_commit_fixes import _under_gdb, SNEAKY, _flat
from test_ai_contain_d185_commit import RUN_EDIT, _session, _press_c, _end_of_commit, _out, _run_c
from test_ai_contain_git_escapes import _repo, _git
from test_ai_contain_round13 import _show, _head
from host_tools import needs
from build_config import requires

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces"),
]

GDB_HEAD = """set pagination off
set confirm off
set startup-with-shell off
set print inferior-events off
handle all nostop noprint pass
"""

# A (the run's bytes) at the first read, B written when the next build's diff starts, A put back at
# the read after that diff.  No clock: each write is at a named point of the review.
GDB_ABA = GDB_HEAD + """python
import gdb
state = [0]
class Bp(gdb.Breakpoint):
    def stop(self):
        s = state[0]
        if self.location == "ws_ident_take" and s == 0:
            state[0] = 1
        elif self.location == "ws_collect_git_edits" and s == 1:
            open(%(path)r, "w").write(%(b)r)
            state[0] = 2
        elif self.location == "ws_ident_take" and s == 2:
            open(%(path)r, "w").write(%(a)r)
            state[0] = 3
        return False
Bp("ws_ident_take")
Bp("ws_collect_git_edits")
end
run
"""

# A new file made at the first read: the next build names a path the first read did not.
GDB_NEW_ONCE = GDB_HEAD + """python
import gdb
state = [0]
class Bp(gdb.Breakpoint):
    def stop(self):
        if state[0] == 0:
            open(%(path)r, "w").write("int n;\\n")
            state[0] = 1
        return False
Bp("ws_ident_take")
end
run
"""

# A new file made at every read: every build names a path no read came before.
GDB_NEW_EVERY = GDB_HEAD + """python
import gdb
state = [0]
class Bp(gdb.Breakpoint):
    def stop(self):
        if state[0] < 600:          # more than all the reads of every build: each build meets a new name
            open(%(dir)r + "/n%%d.c" %% state[0], "w").write("int n;\\n")
            state[0] += 1
        return False
Bp("ws_ident_take")
end
run
"""


def _c_now(s, trace):
    _press_c(s)
    _end_of_commit(s, trace)


# @scenario SC-ai-contain-d185-c-aba
def test_vA_a_write_put_back_around_the_diff_is_not_committed_unseen(tmp_path, monkeypatch):
    """The diff is built from B, both reads see A: the review must not show B and commit A.  The
    identity holds the change time and the file's number too, so the write is seen."""
    ws = tmp_path / "ws"
    _repo(ws)
    _under_gdb(tmp_path, monkeypatch, GDB_ABA % {"path": str(ws / "t.c"), "a": "int x;\n", "b": SNEAKY})
    shown, trace = _session(tmp_path, ws, RUN_EDIT, _c_now)
    committed = _show(ws, tmp_path, "HEAD:t.c")
    if committed == "int x;\n":
        assert "t.c:1: [AI] +1 -1" in shown, "the commit holds 'int x;' but the review showed:\n" + shown


# @scenario SC-ai-contain-d185-c-path-set
def test_vP_a_path_the_first_read_did_not_name_is_read_before_it_is_committed(tmp_path, monkeypatch):
    """n.c appears at the first read; the review is built again and lists it.  Nothing of the run's wrote it, so `c`
    leaves it out and names it.  Red when the check that both builds name the same paths always says yes."""
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    _under_gdb(tmp_path, monkeypatch, GDB_NEW_ONCE % {"path": str(ws / "n.c")})
    shown, trace = _session(tmp_path, ws, RUN_EDIT, _c_now)
    assert _head(ws, tmp_path) != before, trace[-800:] + shown
    assert "n.c" not in _out(ws, tmp_path, "ls-tree", "-r", "--name-only", "HEAD"), shown
    assert "not committed, changed by it or by you: n.c" in _flat(shown), shown


# @scenario SC-ai-contain-d185-c-unread-rows
def test_vU_a_row_no_read_came_before_is_said_as_changing(tmp_path, monkeypatch):
    """Every build names a new path: after the last try the unread rows are 'keeps changing'.
    Red when the last round does not mark a row no read came before."""
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    _under_gdb(tmp_path, monkeypatch, GDB_NEW_EVERY % {"dir": str(ws)})
    shown, trace = _session(tmp_path, ws, RUN_EDIT, _c_now)
    assert _head(ws, tmp_path) == before
    assert "keeps changing" in trace, trace[-800:]


def _ignoring(ws, pattern):
    _repo(ws)
    (ws / ".gitignore").write_text(pattern + "\n")
    _git(ws, "add", ".gitignore")
    _git(ws, "commit", "-q", "-m", "ignore")


# @scenario SC-ai-contain-d185-c-ignored-many
def test_vI1_many_ignored_names_are_named_three_and_counted(tmp_path):
    ws = tmp_path / "ws"
    _ignoring(ws, "*.log")
    shown, trace = _run_c(tmp_path, ws, "for i in 1 2 3 4 5; do printf x > r$i.log; done; printf 'int x;\\n' > t.c && echo ok")
    assert "and 2 more" in _flat(shown), shown
    assert "changeset ignored made=5" in trace


# @scenario SC-ai-contain-d185-c-ignored-long
def test_vI2_long_ignored_names_are_still_said(tmp_path):
    """Three ignored files of about 1820 bytes each (beside a new row, so git names the files and not
    their folder): the line that names them is still said."""
    ws = tmp_path / "ws"
    _ignoring(ws, "*.log")
    cmd = ("D=$(printf %0200d 0); P=$D/$D/$D/$D/$D/$D/$D/$D/$D; mkdir -p $P && printf 'int k;\\n' > $P/k.c && "
           "for i in 1 2 3; do printf x > $P/r$i.log; done; printf 'int x;\\n' > t.c && echo ok")
    shown, trace = _run_c(tmp_path, ws, cmd)
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n"
    assert "changeset ignored made=" in trace, "nothing was said of the three ignored files:\n" + shown[-600:]


# @scenario SC-ai-contain-d185-c-ignored-row
def test_vI3_an_ignored_name_that_is_a_row_is_not_named_as_left_out(tmp_path):
    """keep.log is ignored but tracked: the run's edit to it is a row and committed, never 'not listed'."""
    ws = tmp_path / "ws"
    _ignoring(ws, "*.log")
    (ws / "keep.log").write_text("a\n")
    _git(ws, "add", "-f", "keep.log")
    _git(ws, "commit", "-q", "-m", "keep")
    shown, trace = _run_c(tmp_path, ws, "printf 'b\\n' > keep.log && printf x > new.log && printf 'int x;\\n' > t.c && echo ok")
    assert _show(ws, tmp_path, "HEAD:keep.log") == "b\n", shown
    said = _flat(shown).split("ignored by your .gitignore:")
    assert len(said) == 2 and "new.log" in said[1] and "keep.log" not in said[1], shown
