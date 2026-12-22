"""What ps says about a job's descendants after its leader ended.

The rows that end a run and its children (tests/test_job_cut.py, the
debugger rows) look for processes that outlived the tool.  macOS has no
subreaper, so a process whose parent ended is adopted by launchd (pid 1)
and leaves the tree a row walks.  This starts a leader in a session of its
own that starts two background children, ends the leader, and prints every
process of the leader's group and session with its parent, state and
command, before and after, then ends that group.  Prints facts and always
exits 0.
"""
import os
import signal
import subprocess
import sys

LEADER = "sleep 60 & sleep 60 & wait"
PS_COLUMNS = "pid,ppid,pgid,sess,stat,command"


def table():
    """The rows of `ps -ax` as (pid, ppid, pgid, sess, stat, command)."""
    out = subprocess.run(["ps", "-ax", "-o", PS_COLUMNS], capture_output=True,
                         text=True).stdout.splitlines()
    return [line.split(None, 5) for line in out[1:] if line.strip()]


def show(title, pgid):
    print(title)
    for row in table():
        if len(row) == 6 and (row[2] == str(pgid) or row[0] == str(pgid)):
            print("  pid=%s ppid=%s pgid=%s sess=%s stat=%s %s" % tuple(row))
    sys.stdout.flush()


def main():
    leader = subprocess.Popen(["sh", "-c", LEADER], start_new_session=True,
                              stdin=subprocess.DEVNULL)
    pgid = leader.pid
    try:
        show("while the leader waits:", pgid)
        os.kill(leader.pid, signal.SIGKILL)
        leader.wait()
        show("after the leader ended:", pgid)
    finally:
        try:
            os.killpg(pgid, signal.SIGKILL)       # the group this probe started
        except OSError:
            pass
        show("after the group was ended:", pgid)


if __name__ == "__main__":
    main()
