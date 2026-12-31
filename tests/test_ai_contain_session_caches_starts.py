"""What happens between the two starts of a command whose first start fails with the session's downloads.

A start that fails before the command ran drops the downloads and is made once more without them.  Each row stands
at one moment of that: the limit of the command, the web switch, the end of the editor.  A stand-in for the
sandbox's helper waits there for the row and then does what the real helper does, or ends without a word.
"""
import os
import shutil
import signal

import pytest

import gui_owner
import procinfo
from build_config import requires
from host_tools import needs
from test_ai_claudecli_init_gate import DIALOG_OK, ENDED_COMMAND, TOGGLE_WEB
from test_ai_contain_session_caches import AGAIN, NPM, Asked, _gone, _holders
from test_ai_contain_tool_caches import RUN_POLL_S
from wpe_driver import ALT, WPE_BIN, pane_logical_lines, pane_text_with_history, wait_screen, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

MARK = "echo ran >> runs.txt"        # the command a row judges; every other start goes straight to the real helper
KEEPS = "echo ADDED > ~/%s/new" % NPM
TREE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
LIMIT_S = 4
TIMED_OUT = "timed out"

# Start number n of the marked command reads the pipe hold.n where there is one, and ends with no word where fail.n is.
HELPER = """#!/bin/sh
c='%(ctl)s'
case "$*" in *"%(mark)s"*) ;; *) exec "$c/real" "$@" ;; esac
echo $$ >> "$c/starts"
n=$(wc -l < "$c/starts")
[ -p "$c/hold.$n" ] && read -r go < "$c/hold.$n"
[ -e "$c/fail.$n" ] && exit 1
[ -e "$c/slow.so" ] && export LD_PRELOAD="$c/slow.so"
exec "$c/real" "$@"
"""

# Put in front of the helper: it stands still where it makes the command's process, once it has said "started".
SLOW_FORK = """
#include <dlfcn.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "we_contain_proto.h"
static int told;
ssize_t write(int fd, const void *what, size_t n)
{
 ssize_t (*real)(int, const void *, size_t) = (ssize_t (*)(int, const void *, size_t))dlsym(RTLD_NEXT, "write");
 int word = 0;

 if (n == sizeof word)
  memcpy(&word, what, n);
 told |= word == WPE_CONTAIN_STARTED_FLAG;
 return real(fd, what, n);
}
pid_t fork(void)
{
 pid_t (*real)(void) = (pid_t (*)(void))dlsym(RTLD_NEXT, "fork");

 if (told) {
  close(open("%(ctl)s/forking", O_CREAT | O_WRONLY, 0600));
  close(open("%(ctl)s/hold.fork", O_RDONLY));      /* until the row opens the pipe */
 }
 return real();
}
"""


class Starts(Asked):
    """An editor whose marked command is started by the stand-in; @held starts wait, the first one fails."""

    def __init__(self, tmp_path, commands, held, env_more=None):
        super().__init__(tmp_path, commands, env_more)
        self.ctl = self.work / "ctl"
        self.ctl.mkdir()
        shutil.copy2(os.path.join(os.path.dirname(os.path.realpath(WPE_BIN)), "xwpe-contain"), self.ctl / "real")
        helper = tmp_path / "helper"
        helper.write_text(HELPER % {"ctl": self.ctl, "mark": MARK})
        helper.chmod(0o755)
        self.env["XWPE_AI_CONTAIN_HELPER"] = str(helper)
        (self.ctl / "fail.1").write_text("")
        self.pipe = self.ctl / ("hold.%s" % held)
        os.mkfifo(self.pipe)
        self.opened = None
        self.xwperc = self.home / ".config" / "xwpe" / "xwperc"
        self.xwperc.parent.mkdir(parents=True)
        self.xwperc.write_text("[Programming]\nAIWeb : on\n")

    def __exit__(self, *exc):
        super().__exit__(*exc)
        if self.opened is not None:
            os.close(self.opened)

    def go(self):
        """Let the start that waits go on; never blocks, also when nobody waits any more."""
        self.opened = os.open(self.pipe, os.O_RDWR)
        os.write(self.opened, b"go\n")

    def starts(self):
        path = self.ctl / "starts"
        return len(path.read_text().split()) if path.exists() else 0

    def waits(self, nth):
        assert wait_until(self.s, lambda: self.starts() == nth, RUN_POLL_S, what="start %d" % nth), \
            self.traced() + "\n".join(self.s.display())

    def web_dialog(self):
        """Options > AI with the web switch turned and Ok not yet given."""
        self.s.key(ALT.OPTIONS)
        self.s.key("i", delay=1.0)
        assert wait_screen(self.s, "AI settings"), "\n".join(self.s.display(drain=0))
        self.s.key(TOGGLE_WEB, delay=0.5)

    def web_is_off(self):
        assert wait_until(self.s, lambda: "AIWeb : off" in self.xwperc.read_text(), 10, what="the switch saved"), \
            self.xwperc.read_text()

    def told_once(self, words):
        said = " ".join(pane_logical_lines(pane_text_with_history(self.s, [words])))
        assert said.count(words) == 1, "%d times in the pane: %s\n%s" % (said.count(words), words, said)

    def nothing_held(self):
        rooms = self.rooms()
        assert rooms, "the command was never given the session's folder:\n" + self.traced()
        held = [r for r in rooms if r.exists() and set(_holders(r)) - {self.s.proc.pid}]
        assert not held, "a sandbox still holds the lock: %r" % held
        return rooms


# @scenario SC-ai-contain-session-caches-limit
def test_the_limit_in_the_second_start_ends_it_and_there_is_no_third(tmp_path):
    with Starts(tmp_path, [KEEPS, MARK, "ls ~/%s > got.txt" % NPM], 2,
                gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LIMIT_S)) as a:
        a.run()
        a.ask()
        a.waits(2)
        a.answered()
        a.go()
        assert a.run("got.txt") == "a.jar\n", "the next command did not run without the dropped downloads"
        assert not a.read("runs.txt"), "the command ran after its limit"
        assert a.starts() == 2, "it was started a third time"
        assert a.traced().count(AGAIN) == 1, a.traced()
        a.told_once(TIMED_OUT)
        rooms = a.nothing_held()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-killed-between
@needs("fact:ld-preload")        # measured by building one, so it answers for the compiler too
def test_an_editor_killed_before_the_command_is_made_leaves_nothing_and_it_never_runs(tmp_path):
    with Starts(tmp_path, [MARK], "fork") as a:
        source = tmp_path / "slow.c"
        source.write_text(SLOW_FORK % {"ctl": a.ctl})
        gui_owner.run_tool(["cc", "-D_GNU_SOURCE", "-shared", "-fPIC", "-I", TREE, "-o", str(a.ctl / "slow.so"),
                            str(source), "-ldl"], RUN_POLL_S, check=True)
        a.ask()
        assert wait_until(a.s, (a.ctl / "forking").exists, RUN_POLL_S, what="the helper to say started"), a.traced()
        rooms = a.rooms()
        lock = rooms[-1]
        assert _holders(lock), "nothing held the lock: the row judges nothing"
        a.s.kill_editor()
        a.s.ended_within(RUN_POLL_S)
        a.go()
        assert wait_until(a.s, lambda: not _holders(lock), RUN_POLL_S, what="the sandbox to end"), _holders(lock)
    b = Asked(tmp_path, ["ls ~/%s > got.txt" % NPM])
    b.work = tmp_path / "other"          # the first workspace has a review of the killed editor's to answer
    b.work.mkdir()
    with b:
        assert b.run("got.txt") == "a.jar\n", b.traced()
        assert not a.read("runs.txt"), "the command ran after its editor was gone"
        rooms += b.rooms()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-web-off
@pytest.mark.parametrize("nth", [1, 2])
def test_the_web_switched_off_ends_the_start_that_waits(tmp_path, nth):
    with Starts(tmp_path, [MARK], nth) as a:
        a.ask()
        a.waits(nth)
        a.web_dialog()
        a.s.key(DIALOG_OK, delay=1.0)
        a.web_is_off()
        a.go()
        a.answered()
        assert not a.read("runs.txt"), "the command ran after the web was switched off"
        assert a.starts() == nth, "it was started again"
        a.told_once(ENDED_COMMAND)
        rooms = a.nothing_held()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-web-between
def test_the_web_switched_off_between_the_starts_leaves_the_command_unstarted(tmp_path):
    """Ok of the dialog is read when the first start has ended and its end has not been told yet."""
    with Starts(tmp_path, [MARK], 1) as a:
        a.ask()
        a.waits(1)
        a.web_dialog()
        below = [pid for pid, (parent, _) in procinfo.process_table().items() if parent == a.s.proc.pid]
        os.kill(a.s.proc.pid, signal.SIGSTOP)
        try:
            a.go()
            ended = lambda: any(procinfo.run_state(pid) == procinfo.ZOMBIE for pid in below)
            assert wait_until(a.s, ended, RUN_POLL_S, what="the first start to end"), below
            os.write(a.s.input_fd, DIALOG_OK.encode())
        finally:
            os.kill(a.s.proc.pid, signal.SIGCONT)
        a.web_is_off()
        a.answered()
        assert not a.read("runs.txt"), "it ran with a network the user had taken away:\n" + a.traced()
        a.told_once(ENDED_COMMAND)
        rooms = a.nothing_held()
    _gone(rooms)
