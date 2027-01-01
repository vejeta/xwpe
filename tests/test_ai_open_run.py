"""The editor ends while the assistant works, and the next start shows what the assistant had changed.

A logout, a kill, a crash of the editor and a power cut are one case: nothing is written at the end, because what the
next start needs is on the disk from the moment the checkpoint is taken.  In each row the assistant writes a file,
makes one, and lets a command change a third and remove a fourth; then the editor is gone.

What the run is known to have written goes back with r.  What only a command did may be the user's own doing since, so
r leaves it, says how many files it left, and f asks for each.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_open_run.py
"""
import json
import os
import re
import shutil
import signal
import textwrap

import pytest

import gui_owner
import premise
import procinfo
from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_review_kept import OWED_S, Ws
from wpe_driver import pane_rows_drawn, pane_says, wait_answering_asks, wait_screen, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

CUT_OFF = "The editor ended while the assistant worked"
HEAD = "the editor ended while the assistant worked"
HIS = {"old.txt": "his text\n", "cmd.txt": "his, for a command\n", "gone.txt": "his, to be removed\n"}
RUNS = {"old.txt": "the run's text\n", "made.txt": "made by the run\n", "cmd.txt": "by a command\n"}
ENDS = ("SIGTERM", "SIGHUP", "SIGKILL", "SIGSEGV")
# A power cut, and the line of the editor's file on the run that it leaves half written.
POWER_CUTS = {"power": r"^w \S+ .*made\.txt$",          # the run wrote made.txt
              "power-at-work": r"^d a .*$"}             # the command is still at work: said many times
IGNORED = "question ignored"        # the trace's line about a key a question did not take yet
HOLDS = ": > began; read x < go"
COMMAND = "echo by a command > cmd.txt; rm gone.txt; " + HOLDS

ENGINE = textwrap.dedent('''\
    import sys, json, os
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def write(name, text, call):
        put = {"file_path": name, "content": text}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": call, "name": "Write", "input": put}]}})
        emit({"type": "control_request", "request_id": call, "request": {
            "subtype": "can_use_tool", "tool_name": "Write", "input": put, "tool_use_id": call}})
        sys.stdin.readline()
        with open(name, "w") as fh:
            fh.write(text)
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": call, "is_error": False, "content": "done"}]}})
    emit({"type": "system", "subtype": "init", "session_id": "k"})
    sys.stdin.readline()
    for name, text in @WRITES@:
        write(name, text, name)
    ran = {"type": "tool_use", "id": "sh", "name": "Bash", "input": {"command": "change cmd.txt and gone.txt"}}
    if @REPORTS@:
        emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "Now the command."}]}})
        emit({"type": "assistant", "message": {"content": [ran]}})
    with open("cmd.txt", "w") as fh:
        fh.write("by a command\\n")
    os.unlink("gone.txt")
    if @REPORTS@:
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": "sh", "is_error": False, "content": "done"}]}})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "WROTE"}]}})
    open("began", "w").close()
    @THEN@
''')
TURN_ENDS = 'emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})\n'
READS_ON = "while sys.stdin.readline(): pass\n"


LOCK_ALONE = "agent containment flash=contained: landlock"      # the editor's words where Landlock alone holds
NO_NEW_NAME = re.compile(r"cannot create \S+: Permission denied")


def wait_command_at_work(ws, s, path=None):
    """He asked: wait for the file @path (else `began`) that the run's command makes, answering as he does where the
    editor asks because no sandbox holds the command.  Skips where the editor holds the command by Landlock alone and
    that refused the new name."""
    path = path or ws.dir / "began"

    def at_work():
        trace = ws.trace()
        return path.exists() or (LOCK_ALONE in trace and NO_NEW_NAME.search(trace) is not None)
    wait_answering_asks(s, ws.ai, at_work, OWED_S, what="the run at work")
    refused = NO_NEW_NAME.search(ws.trace())
    premise.skip_unless(path.exists(), "the editor holds this command by Landlock alone, which lets it make no new "
                        "name at the top of the workspace: %s" % (refused and refused.group(0)))


def _put_back(held, state):
    """@state holds again what its copy @held does.  Its folders stay the ones they are, as after a power cut: the
    next start tells by the time the checkpoint's folder was made what is older than the run, and a copy of that
    folder is younger than what the run wrote."""
    for at, folders, files in os.walk(state, topdown=False):
        then = held / os.path.relpath(at, state)
        for name in files:
            os.unlink(os.path.join(at, name))
        for name in folders:
            path = os.path.join(at, name)
            if os.path.islink(path):
                os.unlink(path)
            elif not (then / name).is_dir():
                os.rmdir(path)
    shutil.copytree(held, state, symlinks=True, dirs_exist_ok=True)
    shutil.rmtree(held)


class Cut(Ws):
    """A workspace whose run has done its four changes and still works."""

    def __init__(self, tmp_path, kind="builtin", git=True, command=COMMAND, then=READS_ON, reports=False, **more):
        """@reports: the hosted engine tells of the command that writes cmd.txt and removes gone.txt, as a real one
        does; without it they are written outside any call, which is what a program of it left running would do."""
        self.kind = kind
        script = None
        if kind == "builtin":
            script = "".join("TOOL write_file %s\n%s@@END@@TURN@@" % (n, RUNS[n]) for n in ("old.txt", "made.txt"))
            script += "TOOL run_command " + command + "@@TURN@@DONE ok"
        super().__init__(tmp_path, git=git, builtin=script, **more)
        self.command = command
        for name, text in HIS.items():
            (self.dir / name).write_text(text)
        os.mkfifo(self.dir / "go")
        if kind == "hosted":
            writes = [(n, RUNS[n]) for n in ("old.txt", "made.txt")]
            engine = ENGINE.replace("@WRITES@", json.dumps(writes)).replace("@REPORTS@", str(reports))
            (self.dir / "engine.py").write_text(engine.replace("@THEN@", then))
        if git:
            self.commit(*HIS, "engine.py")

    def works(self):
        """He asked; the four changes are made and the run goes on."""
        s = self.s
        self.ask()
        wait_command_at_work(self, s)
        if self.kind == "hosted":
            assert wait_screen(s, "WROTE", 60), shown(s)
        assert self.now() == dict(RUNS)
        if self.kind == "builtin" and self.command == COMMAND:
            self.command_is_dated()

    def command_is_dated(self):
        """The editor's file says the command was still at work after it had written: twice, since a cut file loses its
        last line.  Only then is what it wrote the run's at the next start, on a slow machine and on a fast one."""
        stamp = max((self.dir / n).stat().st_ctime_ns for n in ("cmd.txt", "began"))

        def two_later_lines():
            said = re.findall(r"^d a (\d+) (\d+) ", self.open_file().read_text(), re.M)
            return len([1 for s, n in said if int(s) * 10 ** 9 + int(n) >= stamp]) >= 2
        assert wait_until(self.s, two_later_lines, 30, what="two lines about the command at work"), self.trace()[-1500:]

    def now(self):
        return {n: (self.dir / n).read_text() for n in (*HIS, "made.txt") if (self.dir / n).exists()}

    def folder(self):
        at = self.top / "state" / "xwpe" / "checkpoints"
        return [at / name for name in self.folders()]

    def open_file(self):
        found = [d / "open" for d in self.folder() if (d / "open").exists()]
        assert len(found) == 1, self.folders()
        return found[0]

    def engine_gone(self):
        """The stand-in reads the end of its input and ends; while it lives the next start offers nothing yet."""
        for file in [d / "open" for d in self.folder() if (d / "open").exists()]:
            for pid in re.findall(r"^p (\d+) ", file.read_text(), re.M):
                if pid != "0":
                    gui_owner.wait_for(lambda: procinfo.run_state(int(pid)) in (procinfo.GONE, procinfo.ZOMBIE),
                                       "the engine %s to end" % pid, 30)

    def end(self, how):
        """The editor is gone in the middle of the work."""
        s = self.s
        state, held = self.top / "state", self.top / "as-the-power-left-it"
        if how in POWER_CUTS:
            shutil.copytree(state, held)
        s.kill_editor(signal.SIGKILL if how in POWER_CUTS else getattr(signal, how))
        assert s.ended_within(30) is not None, "the editor did not end"
        self.engine_gone()
        if how in POWER_CUTS:               # the disk as it was at that moment, one line cut in half and none after it
            _put_back(held, state)
            file = self.open_file()
            whole = file.read_text()
            assert whole.endswith("\n")
            cut = list(re.finditer(POWER_CUTS[how], whole, re.M))[-1]
            file.write_text(whole[:(cut.start() + cut.end()) // 2])

    def offered(self):
        assert wait_screen(self.s, CUT_OFF, 20), shown(self.s) + self.trace()[-800:]

    def nothing_left(self):
        def clean():
            return not any((d / n).exists() for d in self.folder() for n in ("open", "base", "steer", "review"))
        assert wait_until(self.s, clean, 20, what="the run's files to go"), \
            {d.name: sorted(os.listdir(d)) for d in self.folder()}


def _reverts(ws, *back):
    """r: the named files are as they were before the run, the others as the run left them."""
    ws.answer("r")
    want = dict(RUNS)
    for name in back:
        if name in HIS:
            want[name] = HIS[name]
        else:
            want.pop(name)
    assert wait_until(ws.s, lambda: ws.now() == want, 40, what="his files back"), \
        repr(ws.now()) + " and not " + repr(want) + ws.trace()[-1500:] + shown(ws.s)


# @scenario SC-ai-open-run-01
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("how, kind", [
    *[(how, "builtin") for how in (*ENDS, *POWER_CUTS)],
    *[pytest.param(how, "hosted", marks=requires("enable-ai-agent-host")) for how in (*ENDS, "power")]])
def test_the_editor_ends_in_the_middle_and_the_next_start_shows_it(tmp_path, how, kind, git):
    ws = Cut(tmp_path, kind, git)
    with ws.start():
        ws.works()
        ws.end(how)
    with ws.start() as s:
        ws.offered()
        ws.open_it()
        screen = shown(s)
        # Said before the pane opens beside Messages in some of the rows: its end is then behind the edge.
        assert pane_says("\n".join(pane_rows_drawn(s, "Messages")), HEAD[:32]), screen
        assert "not seen" not in screen, screen
        for name in (*HIS, "made.txt"):
            assert name in screen, name + " is not named:\n" + screen
        if how == "power":                    # nothing after the line on old.txt is there: the others are not known
            _reverts(ws, "old.txt")
        else:
            by_command = ["cmd.txt"] if kind == "builtin" else []       # written while the command was at work
            _reverts(ws, "old.txt", "made.txt", *by_command)
        assert re.search(r"reverted; [2-9] kept", shown(s)), shown(s)      # the two, and what the row itself put there
        ws.nothing_left()


def says_to_each(ws, answer):
    """f stands: @answer(question) for each file it asks about, Enter for one it only names."""
    s = ws.s

    def asked():
        """The question asked now: the last line of Messages that is not one of the answers, which stand below it in
        rows of their own (four rows a question, so the older ones scroll away).  "" while the review's own answers
        are the last ones."""
        lines = [line[1:39].rstrip() for line in shown(s).splitlines() if line.startswith("x")]
        lines = [line for line in lines if line.strip()]
        heads = [at for at, line in enumerate(lines) if not line.startswith(" ")]
        return "" if not heads or "   Esc = later" in lines[heads[-1]:] else lines[heads[-1]]
    question = ""
    for count in range(1, 20):
        assert wait_until(s, lambda before=question: asked() not in ("", before), 40,
                          what="question %d of f" % count), shown(s)
        question = asked()
        if question.startswith("[AI]"):                # the last line: every file was asked about
            return
        key = answer(question) if question.endswith(" ?") or " ?  y = " in question else "\r"
        said = ws.trace().count(IGNORED)
        s.key(key, delay=0.3)
        while not wait_until(s, lambda before=question: asked() != before, 5):
            assert ws.trace().count(IGNORED) > said, "a key was lost:\n" + shown(s)
            said = ws.trace().count(IGNORED)       # it came in the question's first second: he presses it again
            s.key(key, delay=0.3)


# @scenario SC-ai-open-run-02
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_f_asks_for_what_nobody_can_tell_and_does_what_he_says(tmp_path, git):
    ws = Cut(tmp_path, git=git)
    with ws.start():
        ws.works()
        ws.end("SIGKILL")
    with ws.start() as s:
        ws.offered()
        ws.open_it()
        ws.answer("f")
        says_to_each(ws, lambda question: "n")
        assert wait_until(s, lambda: ws.now() == HIS, 40, what="all four back"), repr(ws.now()) + shown(s)
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()              # the way back from what he answered
        ws.opens(count=reviews + 1)
        ws.answer("r")
        assert wait_until(s, lambda: ws.now() == RUNS, 40, what="the way back"), repr(ws.now()) + shown(s)
