"""The walks of the keeper (`xwpe-contain --keep`), run by tests/test_keep.py inside a user and process namespace of
their own: the walk is its first process, so it may choose the number the next process gets, and everything it started
ends with it.

The walk speaks the keeper's protocol itself, over a socket pair, as the editor does (we_contain_proto.h), and starts
the keeper as the editor's child does: from the leader of a new session, through a process that leaves at once, deaf to
the signals a group is sent.

Arguments: the path of xwpe-contain, the name of the walk.  Exit code 0 when the walk saw what it must see.
"""
import os
import signal
import socket
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_owner  # noqa: E402
import procinfo  # noqa: E402

LET_GO, ASK, MEMBERS, ALONE = b"\0", b"q", b"m", b"a"
NOTE, NOTE_OWN = b"\xf0", b"\xf1"
LOOK_S = 0.2           # how often a keeper with a run's file looks for the editor
KEEP_FD = 3
BOUND_S = 2            # the bound for what an order or an end of file must do
WATCH_S = 1.5          # how long a program that must live is watched: past the keeper's own grace
TRIES = 50             # starts that ask for a number that is taken
DEAF = (signal.SIGTERM, signal.SIGHUP, signal.SIGINT, signal.SIGQUIT, signal.SIGTSTP, signal.SIGTTIN,
        signal.SIGTTOU, signal.SIGPIPE, signal.SIGUSR1, signal.SIGUSR2, signal.SIGALRM)
HELPER = ""


def fail(text):
    print("walk: " + text, flush=True)
    os._exit(1)


def reap():
    """The first process of the namespace takes the orphans that ended."""
    try:
        while os.waitpid(-1, os.WNOHANG)[0] > 0:
            pass
    except ChildProcessError:
        pass


def is_gone(pid):
    reap()
    return procinfo.run_state(pid) in (procinfo.GONE, procinfo.ZOMBIE)


def gone_within(pid):
    return gui_owner.holds_within(lambda: is_gone(pid), "process %d to be gone" % pid, BOUND_S, poll=0.02)


def is_reaped(pid):
    reap()
    return procinfo.run_state(pid) == procinfo.GONE


def left_the_table(pid):
    """An orphan that ended holds its group's number until it is reaped, here by the walk."""
    return gui_owner.holds_within(lambda: is_reaped(pid), "process %d to be reaped" % pid, BOUND_S, poll=0.02)


def stays(pid):
    """True when @pid still runs after the watch."""
    return not gui_owner.holds_within(lambda: is_gone(pid), "process %d to end" % pid, WATCH_S, poll=0.02)


def run_on():
    """A job that only waits."""
    while True:
        signal.pause()


class Group:
    """The group of one command: its leader, its keeper and the editor's end of the keeper's socket."""

    def __init__(self, job="run", deaf=False):
        """@job: "run", the leader runs on; "leave", it ends at once; "member", it leaves a member and ends."""
        self.editor, keeper_end = socket.socketpair()
        self.editor.settimeout(BOUND_S)
        told_r, told_w = os.pipe()
        pid = os.fork()
        if pid == 0:
            self.editor.close()
            os.close(told_r)
            os.setsid()
            self._keeper(keeper_end)
            if deaf:
                signal.signal(signal.SIGTERM, signal.SIG_IGN)
            member = os.getpid()
            if job == "member":
                member = os.fork()
                if member == 0:
                    os.close(told_w)
                    keeper_end.close()
                    run_on()
            keeper_end.close()
            os.write(told_w, b"%d" % member)
            os.close(told_w)
            if job == "run":
                run_on()
            os._exit(0)
        os.close(told_w)
        keeper_end.close()
        self.leader = self.group = pid
        self.member = int(os.read(told_r, 16))
        os.close(told_r)
        self.keeper = self._keeper_pid()
        if job != "run":
            os.waitpid(self.leader, 0)

    def _keeper(self, keeper_end):
        """In the leader: start the helper as the editor's child does, and wait for its end; the keeper it forked is
        a member of the group that the command does not see as its child."""
        started = os.fork()
        if started == 0:
            for sig in DEAF:
                signal.signal(sig, signal.SIG_IGN)
            os.dup2(keeper_end.fileno(), KEEP_FD)
            null = os.open(os.devnull, os.O_RDWR)
            for fd in (0, 1, 2):
                os.dup2(null, fd)
            os.closerange(KEEP_FD + 1, 256)
            os.execv(HELPER, [HELPER, "--keep", str(os.getpgrp())])
        os.waitpid(started, 0)

    def _keeper_pid(self):
        return struct.unpack("i", self.editor.recv(4, socket.MSG_WAITALL))[0]

    def send(self, byte):
        """One byte to the keeper; a keeper that has ended is no error."""
        try:
            self.editor.send(byte, socket.MSG_NOSIGNAL)
        except OSError:
            pass

    def hand(self, path, order):
        """Hand the keeper the emptied file @path to say the editor's end in."""
        with open(path, "w") as note:
            socket.send_fds(self.editor, [order], [note.fileno()])

    def ask(self):
        """MEMBERS or ALONE, or b"" when the keeper has ended, or None when it did not answer in the bound."""
        self.send(ASK)
        try:
            return self.editor.recv(1)
        except socket.timeout:
            return None
        except OSError:
            return b""

    def answered(self):
        """True when an answer is there within the watch."""
        return gui_owner.holds_within(self._has_answer, "the keeper's answer", WATCH_S, poll=0.02)

    def _has_answer(self):
        try:
            return self.editor.recv(1, socket.MSG_DONTWAIT | socket.MSG_PEEK) != b""
        except OSError:
            return False


def number_taken_by(number, body):
    """Start a process with the number @number that runs @body; None when the number is not given to it."""
    if not procinfo.choose_next_pid(number):
        fail("the next number cannot be chosen here")
    pid = os.fork()
    if pid == 0:
        if os.getpid() == number:
            body()
        os._exit(0)
    if pid != number:
        os.waitpid(pid, 0)
        return None
    return pid


def walk_number():
    """While the keeper is in the group the group's number is given to nobody; after the let go it is given out."""
    g = Group("member")
    if g.ask() != MEMBERS:                        # the keeper runs, and has not been found alone
        fail("a keeper beside a member did not answer that it has members")
    os.kill(g.member, signal.SIGKILL)
    if not gone_within(g.member):
        fail("the member did not end")
    for _ in range(TRIES):
        if number_taken_by(g.group, run_on) is not None:
            fail("the number of a group with a keeper was given out")
    g.send(LET_GO)
    if not left_the_table(g.keeper):
        fail("the keeper did not end when the group was let go")
    if number_taken_by(g.group, run_on) is None:
        fail("control: the number is not given out after the let go either, so the walk proves nothing")


def _end_of_group(way):
    """A group that is over and that the editor has closed the record of, by @way: asked, or let go."""
    g = Group("leave")
    if way == "let-go":
        g.send(LET_GO)
    elif g.ask() != ALONE:
        fail("a keeper alone in its group did not say so")
    if not left_the_table(g.keeper):
        fail("the keeper did not end (%s)" % way)
    return g


def _everything_the_editor_can_send(g):
    """The orders, then the end of the socket."""
    for sig in (signal.SIGTERM, signal.SIGKILL):
        g.send(bytes([sig]))
    g.editor.close()


def walk_leader():
    """The group's old number is a leader's of a program of the user's: nothing of the editor's reaches it."""
    for way in ("asked", "let-go"):
        g = _end_of_group(way)
        told_r, told_w = os.pipe()

        def users():
            os.setsid()
            os.write(told_w, b"1")
            run_on()

        his = number_taken_by(g.group, users)
        if his is None:
            fail("the number was not given to the user's program (%s)" % way)
        os.read(told_r, 1)
        _everything_the_editor_can_send(g)
        if not stays(his):
            fail("the user's program with the old number was ended (%s)" % way)
        os.kill(his, signal.SIGKILL)
        os.waitpid(his, 0)


def walk_pipeline():
    """The group's old number is a pipeline's of the user's whose leader has gone: nothing reaches what runs on."""
    for way in ("asked", "let-go"):
        g = _end_of_group(way)
        told_r, told_w = os.pipe()

        def users():
            os.setsid()
            second = os.fork()
            if second == 0:
                run_on()
            os.write(told_w, b"%d" % second)

        his = number_taken_by(g.group, users)
        if his is None:
            fail("the number was not given to the user's pipeline (%s)" % way)
        second = int(os.read(told_r, 16))
        os.waitpid(his, 0)
        _everything_the_editor_can_send(g)
        if not stays(second):
            fail("the user's pipeline with the old number was ended (%s)" % way)
        os.kill(second, signal.SIGKILL)
        if not gone_within(second):
            fail("the row's own end of the pipeline did not end it")


def walk_gone():
    """The editor's end closes: the group is ended within the bound, one that ignores the polite signal too."""
    for deaf in (False, True):
        g = Group("run", deaf=deaf)
        if g.ask() != MEMBERS:
            fail("a keeper beside a running job did not answer that it has members")
        g.editor.close()
        if not gone_within(g.leader):
            fail("the job (deaf=%s) still runs after the editor's end closed" % deaf)
        if not gone_within(g.keeper):
            fail("the keeper still runs after its group ended")
    g = Group("member", deaf=True)
    g.editor.close()
    if not gone_within(g.member):
        fail("what a gone leader left still runs after the editor's end closed")


def walk_unread():
    """The editor ends with the keeper's answer unread: that is the editor gone too."""
    g = Group("run", deaf=True)
    g.send(ASK)
    if not g.answered():
        fail("no answer")
    g.editor.close()
    if not gone_within(g.leader):
        fail("the job still runs: an answer left unread hid the editor's end")


def walk_orders():
    """A signal's byte reaches the group; a let go leaves it running and ends the keeper."""
    g = Group("member")
    g.send(bytes([signal.SIGTERM]))
    if not gone_within(g.member):
        fail("an order of SIGTERM did not reach the group")
    if g.ask() != ALONE:
        fail("a keeper left alone did not say so")
    g = Group("member")
    g.send(LET_GO)
    if not left_the_table(g.keeper):
        fail("the keeper did not end when the group was let go")
    g.editor.close()
    if not stays(g.member):
        fail("a group that was let go was ended")
    os.kill(g.member, signal.SIGKILL)


def walk_stopped():
    """A stopped group's keeper answers nothing and ends nothing until the group goes on; then it does."""
    g = Group("run")
    if g.ask() != MEMBERS:
        fail("no answer before the stop")
    os.killpg(g.group, signal.SIGSTOP)
    g.send(ASK)
    if g.answered():
        fail("a stopped keeper answered")
    g.editor.close()
    if not stays(g.leader):
        fail("a stopped group was ended")
    os.killpg(g.group, signal.SIGCONT)
    if not gone_within(g.leader):
        fail("the group that went on was not ended")


def _sleeps_in_the_watch(g):
    """How often the keeper went to sleep again in the watch: nothing is sent to it meanwhile."""
    if g.ask() != MEMBERS:                        # what was sent before is read
        fail("a keeper beside a running job did not answer that it has members")
    before = procinfo.sleeps_begun(g.keeper)
    if not stays(g.keeper):
        fail("the keeper ended while the editor was there")
    return procinfo.sleeps_begun(g.keeper) - before


def _letters(path):
    """What the keeper said in the file: the first letter of each line."""
    with open(path) as said:
        return "".join(line[0] for line in said)


def walk_rest():
    """With the file of its own command the keeper sleeps until the editor's end, and says both words there."""
    g = Group("run")
    g.hand("run", NOTE)
    looks = _sleeps_in_the_watch(g)
    if looks < WATCH_S / LOOK_S / 2:
        fail("control: a keeper with a run's file looked %d times, so the count shows nothing" % looks)
    g.hand("own", NOTE_OWN)
    woke = _sleeps_in_the_watch(g)
    if woke > 1:                                  # the sleep after the answer may be counted late
        fail("the keeper of a command at rest woke %d times" % woke)
    g.editor.close()
    if not gone_within(g.keeper):
        fail("the keeper still runs after its group ended")
    if (_letters("own"), _letters("run")) != ("ge", ""):
        fail("said in its own file %r, in the closed run's %r" % (_letters("own"), _letters("run")))


def walk_switch():
    """A run opens: the words go into its file and none into the command's own; it closes: into the own one again."""
    for last, other in (("run", "own"), ("own", "run")):
        g = Group("run")
        for name in (other, last, other, last):
            g.hand(name, NOTE if name == "run" else NOTE_OWN)
        if _sleeps_in_the_watch(g) is None:       # a run's file is spoken in once the editor was seen
            fail("the keeper is gone")
        g.editor.close()
        if not gone_within(g.keeper):
            fail("the keeper still runs after its group ended")
        if (_letters(last), _letters(other)) != ("ge", ""):
            fail("last handed %s: said there %r, in the other %r" % (last, _letters(last), _letters(other)))


def main(helper, name):
    global HELPER
    if os.getpid() != 1:
        fail("not the first process of a namespace of its own")
    HELPER = helper
    globals()["walk_" + name]()
    print("walk %s: seen" % name, flush=True)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
