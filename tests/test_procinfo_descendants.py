"""procinfo.descendants on Linux walks the kernel's children lists: the tree of a process is found without reading
the process table of the whole host (the cost a call of the test door's owner paid, 70 ms of 80)."""
import sys

import pytest

import gui_owner
import procinfo

pytestmark = pytest.mark.skipif(not procinfo.has_procfs(), reason="the children lists are Linux's")

# Two readers that wait for input that never comes, and "ready" once both are started.
TREE = "tail -f /dev/null & tail -f /dev/null & echo ready; wait"
READY_S = 10


def _start_tree():
    """The shell of TREE, started through the owner (its own process group, pipes for its words)."""
    owner = gui_owner.current()
    home = owner.tool_home()
    return owner.launch(["sh", "-c", TREE], gui_owner.tool_env(), home, home, "tool", "tree",
                        stdio=gui_owner.PIPES, text=True)


def _table_walk(ppid):
    """The same answer from the whole process table, the way the walk was made before."""
    children = procinfo._children_by_parent(procinfo.process_table())
    found, pending = [], [ppid]
    while pending:
        for pid, state in children.get(pending.pop(), []):
            if state not in (procinfo.GONE, procinfo.ZOMBIE):
                found.append(pid)
                pending.append(pid)
    return found


def test_the_children_lists_find_the_tree_the_process_table_finds(monkeypatch):
    owned = _start_tree()
    shell = owned.proc
    try:
        assert gui_owner.holds_within(lambda: shell.stdout.readline().strip() == "ready",
                                      "the shell to start its two readers", READY_S)
        expected = sorted(_table_walk(shell.pid))
        assert len(expected) == 2, "the shell has not two readers: %r" % expected

        def refused():
            raise AssertionError("the whole process table was read")

        monkeypatch.setattr(procinfo, "process_table", refused)
        assert sorted(procinfo.descendants(shell.pid)) == expected
        assert procinfo.descendants(2 ** 22 + 1) == []        # a pid nobody has
    finally:
        monkeypatch.undo()        # the group's end reads the process table the row had refused
        # Killing only the shell would leave the two readers for ever: the whole group goes.
        procinfo.end_group(shell.pid, why="the tree of the descendants row")
        owned.end()


if __name__ == "__main__":
    sys.exit(pytest.main([__file__]))
