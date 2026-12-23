"""procinfo.descendants on Linux walks the kernel's children lists: the tree of a process is found without reading
the process table of the whole host (the cost a call of the test door's owner paid, 70 ms of 80)."""
import subprocess
import sys

import pytest

import procinfo

pytestmark = pytest.mark.skipif(not procinfo.has_procfs(), reason="the children lists are Linux's")

TREE = "sleep 30 & sleep 30 & echo ready; wait"      # says "ready" once both sleeps are started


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
    shell = subprocess.Popen(["sh", "-c", TREE], stdout=subprocess.PIPE, text=True)
    try:
        assert shell.stdout.readline().strip() == "ready"
        expected = sorted(_table_walk(shell.pid))
        assert len(expected) == 2, "the shell has not two sleeps: %r" % expected

        def refused():
            raise AssertionError("the whole process table was read")

        monkeypatch.setattr(procinfo, "process_table", refused)
        assert sorted(procinfo.descendants(shell.pid)) == expected
        assert procinfo.descendants(2 ** 22 + 1) == []        # a pid nobody has
    finally:
        shell.kill()
        shell.wait()
        shell.stdout.close()


if __name__ == "__main__":
    sys.exit(pytest.main([__file__]))
