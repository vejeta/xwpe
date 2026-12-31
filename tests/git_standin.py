"""The one stand-in git of the assistant's rows: a git that waits while a row holds its family.

A row holds a family of commands (the review's round, the check before a command) by name, before the
editor starts, and never "the next git at the right moment".  The editor says the family of every start in
its own trace, one line before the fork (`agent tool start n=K family=F`, tests/gui_owner.py); the
stand-in reads that file itself and waits only when the last start line names the held family (and, when
the row gave one, an argument equals the match).  So a hold armed before the launch holds exactly the
commands of that family under any load, and the row waits at the editor's own event
(gui_owner.family_started).

The script is generated once and never rewritten after the editor starts (the editor judges the program it
pinned at every start).  It lives in a folder beside the workspace that the sandbox is shown; the trace the
editor writes is a file of that folder, so the stand-in reads it inside the sandbox.  The hold is a fifo the
row keeps open for writing: a stand-in that must wait blocks reading it, and is let go when the row removes
the fifo and closes its end.
"""
import os

import gui_owner
import host_git
import procinfo


class HoldOnAnotherStart(gui_owner.OwnerFailure):
    """The git that is held is not a descendant of the start the row meant to hold: the stand-in read the
    start line of another start (two starts made while it was reading), so the hold is on the wrong git."""


HELD_PREFIX = "held."        # an empty file with the pid of each stand-in that began to wait, beside the fifo
# The stand-in's wait.  Its folder is read-only in a sandbox, where nothing is written and /proc answers: the write
# is made in a subshell, for a redirection that fails ends the shell that makes it on `:`.
WAIT_ON_THE_HOLD = ("wait_on_the_hold() {\n"
                    "  ( : > %(held)s$$ ) 2>/dev/null\n"
                    "  read held < %(fifo)s\n"
                    "}\n")


class GitStandin:
    """A git that waits while the row holds a family, and otherwise is the real one."""

    SCRIPT = ("#!/bin/sh\n" + WAIT_ON_THE_HOLD +
              "if [ -p %(fifo)s ] && [ -r %(trace)s ]; then\n"
              "  fam=$(cat %(family)s 2>/dev/null)\n"
              "  m=$(cat %(match)s 2>/dev/null)\n"
              "  last=\n"
              "  while IFS= read -r line; do\n"
              "    case $line in \"%(start)s\"*) last=$line ;; esac\n"
              "  done < %(trace)s\n"
              "  case $last in\n"
              "    *\" family=$fam\")\n"
              "      if [ -z \"$m\" ]; then wait_on_the_hold; else\n"
              "        for a in \"$@\"; do if [ \"$a\" = \"$m\" ]; then wait_on_the_hold; break; fi; done\n"
              "      fi ;;\n"
              "  esac\n"
              "fi\n"
              "exec %(real)s \"$@\"\n")

    def __init__(self, tmp_path):
        self.dir = tmp_path.parent / (tmp_path.name + ".gbin")
        self.dir.mkdir()
        self.fifo = self.dir / "hold"
        self.family_file = self.dir / "family"
        self.match_file = self.dir / "match"
        self.trace_path = self.dir / "trace.txt"
        self.family_file.write_text("")
        self.match_file.write_text("")
        prog = self.dir / "git"
        prog.write_text(self.SCRIPT % {"fifo": self.fifo, "held": self.dir / HELD_PREFIX, "trace": self.trace_path,
                                       "family": self.family_file, "match": self.match_file,
                                       "start": gui_owner.START_FAMILY_LINE,
                                       "real": host_git.real_path()})
        prog.chmod(0o755)
        self.writer = None

    def env(self):
        """The editor's environment for the stand-in: it first on PATH, its folder shown to the sandbox, and
        the trace it reads (the row reads the same file through `trace_path`)."""
        return {"PATH": str(self.dir) + ":" + os.environ.get("PATH", ""),
                "XWPE_AI_CONTAIN_READ": str(self.dir),
                "XWPE_AI_TRACE": str(self.trace_path)}

    def hold_family(self, family, match=""):
        """Hold every git whose start the editor says belongs to @family (a BoxFamily; only those of
        subcommand @match when given).

        May be called before the editor starts, or while the editor waits for the row's own key at a settled
        question (an event of the editor).  It is never called to "hold the next git": a hold has a family."""
        self.family_file.write_text(family.hold)
        self.match_file.write_text(match)
        os.mkfifo(self.fifo)
        self.writer = os.open(self.fifo, os.O_RDWR)

    def release(self):
        """Let every held git go and hold none from now on."""
        if self.writer is None:
            return
        os.unlink(self.fifo)
        os.close(self.writer)
        self.writer = None

    def held_pids(self):
        """The pids of the processes that wait on the fifo now.  Linux answers by what they hold open
        (procinfo.holders_of: the inode through /proc, right for a git in a sandbox too, whose own number is
        another one there).  Elsewhere no sandbox gives a git another number, and the stand-in wrote its own
        before it waited: lsof on macOS named no holder of the fifo of a git that was waiting."""
        if self.writer is None:
            return []
        if procinfo.has_procfs():
            return procinfo.holders_of(self.fifo)
        return sorted(pid for pid in self._said_pids() if gui_owner.process_running(pid))

    def _said_pids(self):
        """The numbers the stand-ins wrote as they began to wait."""
        return [int(name[len(HELD_PREFIX):]) for name in os.listdir(self.dir) if name.startswith(HELD_PREFIX)]

    def held_under(self, pid):
        """The held gits that descend from @pid, for a row to wait on.  held_pids alone may name for a moment
        a child this process has just forked, which still has the fifo open and is no git."""
        return [held for held in self.held_pids() if descends_from(held, pid)]

    def assert_held_under(self, pid):
        """Raise HoldOnAnotherStart unless a git is held and every held git descends from @pid, the leader
        the editor said it started."""
        held = self.held_pids()
        if not held:
            raise HoldOnAnotherStart("no git waits on the hold; the stand-in did not read the editor's start line")
        stray = [h for h in held if not descends_from(h, pid)]
        if stray:
            raise HoldOnAnotherStart("git %s is held but is not under the start %d the row meant" % (stray, pid))


TOOL_START_LINE = "agent tool start n="      # the line the editor writes before each command the assistant starts


class KthGit(GitStandin):
    """A git that waits on the fifo at the start the row names (counted in the editor's trace), then goes on.
    Armed with @later it waits at every start after that one too, as a git that hangs does."""
    SCRIPT = ("#!/bin/sh\n" + WAIT_ON_THE_HOLD +
              "if [ -p %(fifo)s ] && [ -r %(trace)s ]; then\n"
              "  want=$(cat %(family)s 2>/dev/null)\n"
              "  n=0\n"
              "  while IFS= read -r line; do\n"
              "    case $line in \"" + TOOL_START_LINE + "\"*) n=$((n+1)) ;; esac\n"
              "  done < %(trace)s\n"
              "  : \"%(start)s\"\n"
              "  if [ \"$n\" = \"$want\" ] || { [ -s %(match)s ] && [ \"$n\" -gt \"$want\" ]; }; then wait_on_the_hold; fi\n"
              "fi\n"
              "exec %(real)s \"$@\"\n")

    def arm(self, n, later=False):
        """Hold the n-th start of the editor's trace, and with @later every one after it."""
        self.family_file.write_text(str(n))
        self.match_file.write_text("later" if later else "")
        os.mkfifo(self.fifo)
        self.writer = os.open(self.fifo, os.O_RDWR)

    def starts_so_far(self):
        """How many starts the editor's trace holds now: the count `arm` takes its n-th from."""
        with open(self.trace_path) as fh:
            return sum(1 for line in fh if line.startswith(TOOL_START_LINE))


class GitAtText(GitStandin):
    """A git that waits when it is asked for one stored text, named by its object id, and otherwise is the
    real one.  A row that ends the editor while it copies old texts stops the copying there, however quick
    the machine is."""
    SCRIPT = ("#!/bin/sh\n" + WAIT_ON_THE_HOLD +
              "if [ -p %(fifo)s ]; then\n"
              "  m=$(cat %(match)s 2>/dev/null)\n"
              "  for a in \"$@\"; do if [ \"$a\" = \"$m\" ]; then wait_on_the_hold; break; fi; done\n"
              "fi\n"
              "exec %(real)s \"$@\"\n")

    def hold_text(self, object_id):
        """Hold every git that is asked for @object_id.  Called before the editor starts."""
        self.match_file.write_text(object_id)
        os.mkfifo(self.fifo)
        self.writer = os.open(self.fifo, os.O_RDWR)


def descends_from(pid, ancestor):
    """True when @ancestor is @pid or one of its parents (procinfo.parent_of: /proc or ps)."""
    seen = set()
    while pid and pid > 1 and pid not in seen:
        if pid == ancestor:
            return True
        seen.add(pid)
        pid = procinfo.parent_of(pid)
    return False
