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


class HoldOnAnotherStart(gui_owner.OwnerFailure):
    """The git that is held is not a descendant of the start the row meant to hold: the stand-in read the
    start line of another start (two starts made while it was reading), so the hold is on the wrong git."""


class GitStandin:
    """A git that waits while the row holds a family, and otherwise is the real one."""

    SCRIPT = ("#!/bin/sh\n"
              "if [ -p %(fifo)s ] && [ -r %(trace)s ]; then\n"
              "  fam=$(cat %(family)s 2>/dev/null)\n"
              "  m=$(cat %(match)s 2>/dev/null)\n"
              "  last=\n"
              "  while IFS= read -r line; do\n"
              "    case $line in \"%(start)s\"*) last=$line ;; esac\n"
              "  done < %(trace)s\n"
              "  case $last in\n"
              "    *\" family=$fam\")\n"
              "      if [ -z \"$m\" ]; then read held < %(fifo)s; else\n"
              "        for a in \"$@\"; do if [ \"$a\" = \"$m\" ]; then read held < %(fifo)s; break; fi; done\n"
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
        prog.write_text(self.SCRIPT % {"fifo": self.fifo, "trace": self.trace_path,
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
        """The pids of the processes that wait on the fifo now, found by the inode of what they hold open
        (no command line or environment is read)."""
        if self.writer is None:
            return []
        want = os.fstat(self.writer)
        found = []
        for name in os.listdir("/proc"):
            if not name.isdigit() or int(name) == os.getpid():
                continue
            found.extend(_pid_holding(int(name), want))
        return sorted(set(found))

    def assert_held_under(self, pid):
        """Raise HoldOnAnotherStart unless a git is held and every held git descends from @pid, the leader
        the editor said it started."""
        held = self.held_pids()
        if not held:
            raise HoldOnAnotherStart("no git waits on the hold; the stand-in did not read the editor's start line")
        stray = [h for h in held if not descends_from(h, pid)]
        if stray:
            raise HoldOnAnotherStart("git %s is held but is not under the start %d the row meant" % (stray, pid))


def _pid_holding(pid, want):
    """[pid] when the process @pid has the file whose stat is @want open, else []."""
    folder = "/proc/%d/fd" % pid
    try:
        names = os.listdir(folder)
    except OSError:
        return []
    for name in names:
        try:
            got = os.stat(os.path.join(folder, name))
        except OSError:
            continue
        if (got.st_dev, got.st_ino) == (want.st_dev, want.st_ino):
            return [pid]
    return []


def parent_of(pid):
    """The parent pid of @pid from /proc, or 0 when the process is gone."""
    try:
        with open("/proc/%d/stat" % pid, encoding="utf-8", errors="replace") as fh:
            text = fh.read()
    except OSError:
        return 0
    return int(text.rsplit(")", 1)[1].split()[1])


def descends_from(pid, ancestor):
    """True when @ancestor is @pid or one of its parents."""
    seen = set()
    while pid > 1 and pid not in seen:
        if pid == ancestor:
            return True
        seen.add(pid)
        pid = parent_of(pid)
    return False
