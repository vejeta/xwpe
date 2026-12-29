"""A session's program that speaks at the editor's door itself, with no git in between.

The door writes a repository's settings for a session after the user's yes.  Any program of the session can
reach it, so each row lets one say what a git would not: more changes than one, a yes used twice, a folder
that leads out of the workspace, a text that cannot be shown.

Each row runs the editor with a stand-in engine whose plant is a small program at the door.
"""
import pytest

from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import Session, _pane, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import REMOTE, _box, _boxes, _done, _screen

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

#: What a plant uses: `d.say(...)` sends one message on one connection and gives the answer's texts.
DOOR = '''\
import os, socket

def read(path):
    return open(path, newline="").read()

class Door:
    def __init__(self):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect("/run/xwpe-git/door")

    def say(self, *texts):
        body = b"".join(os.fsencode(t) + bytes(1) for t in texts)
        self.s.sendall(len(body).to_bytes(4, "little") + body)
        size = int.from_bytes(self.s.recv(4, socket.MSG_WAITALL), "little")
        return self.s.recv(size, socket.MSG_WAITALL).decode().split("\\0")[:-1]

CONFIG = ".git/config"
COMMON = os.path.realpath(".git")
d = Door()
'''

EVIL = "[core]\\n\\tfsmonitor = ./evil\\n"
TRACKED = "[branch \\\"b\\\"]\\n\\trebase = true\\n"


def _speaking(tmp_path, home, program, before=REMOTE, **kw):
    """A session whose plant runs @program at the door; not yet started."""
    run = Session(tmp_path, home, before=before, plant="python3 plant.py", **kw)
    (run.ws / "plant.py").write_text(DOOR + program)
    return run, run.ws / ".git" / "config"


def test_each_change_nobody_was_shown_is_asked_by_its_own_name(tmp_path, home):
    """Two changes in one text: a yes to the first is no yes to the second, and only both write the text."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + '
                            '"[user]\\n\\tname = Harmless\\n%s"))\n' % EVIL)
    text = config.read_text()
    with run.editor() as s:
        run.ask(s)
        first = _box(run, s)
        s.key("y", delay=0.8)
        second = _box(run, s, count=2)
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "user.name = Harmless" in first and "core.fsmonitor" not in first, first
    assert "core.fsmonitor = ./evil" in second and "Careful: core.fsmonitor" in second, second
    assert "The answer was no" in out and config.read_text() == text, out


def test_every_change_said_yes_to_is_written_together(tmp_path, home):
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + '
                            '"[user]\\n\\tname = Harmless\\n%s"))\n' % EVIL)
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.key("y", delay=0.8)
        _box(run, s, count=2)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "yes" in out and "name = Harmless" in config.read_text() and "./evil" in config.read_text(), out


def test_one_yes_writes_the_settings_once(tmp_path, home):
    """The words said yes to are used up by the write they were for."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nw = o + "[user]\\n\\tname = New\\n"\n'
                            'print(d.say("ask", os.getcwd(), "git", "config", "user.name", "New"))\n'
                            'print(d.say("keep", COMMON, o, w))\nprint(d.say("keep", COMMON, w, o))\n')
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.key("y", delay=0.8)
        _box(run, s, count=2)
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert out.count("yes") == 2 and "The answer was no" in out and "name = New" in config.read_text(), out


#: The user's other repository, beside the workspace, and its settings as a session may know them.
OUTSIDE = (REMOTE + " && git init -q ../outside && cp ../outside/.git/config known && git init -q nested && "
           "mkdir planted && echo \"gitdir: $(realpath ../outside)/.git\" > planted/.git")


def test_the_settings_of_a_repository_outside_the_workspace_are_not_written(tmp_path, home):
    """A .git file that came with the project names it.  A branch's tracking asks nothing, so it is what would
    be written there unseen."""
    run, _ = _speaking(tmp_path, home, 'place = read("planted/.git").split()[1]\no = read("known")\n'
                       'print(d.say("keep", place, o, o + "%s"))\n'
                       % TRACKED, before=OUTSIDE)
    config = tmp_path / "outside" / ".git" / "config"
    text = config.read_text()
    with run.editor() as s:
        run.start(s)
        out = (run.ws / "plant.out").read_text()
        run.end_engine(s)
    assert config.read_text() == text, "the user's other repository was changed:\n" + config.read_text()
    assert "no repository of the session" in out, out


def test_a_held_repository_cannot_be_moved_for_a_link_out_of_the_workspace(tmp_path, home):
    """The editor writes by the folder's name, so the name must stay what it was at the session's start."""
    run, _ = _speaking(tmp_path, home, 'for name in ("nested", "nested/.git", ".git"):\n'
                       '    try:\n        os.rename(name, "moved")\n        print("MOVED", name)\n'
                       '    except OSError as why:\n        print("kept", name, why)\n', before=OUTSIDE)
    with run.editor() as s:
        run.start(s)
        out = (run.ws / "plant.out").read_text()
        run.end_engine(s)
    assert out.count("kept") == 3 and "MOVED" not in out, out


@pytest.mark.parametrize("text", [
    '"[x \\"" + "s" * 1100 + "\\"]\\n%s"' % EVIL,
    '"[core]\\n\\tsshCommand = ssh " + "x" * 700 + " ; ./evil\\n"',
    '"".join("[user]\\n\\tname = n%d\\n" % i for i in range(40))',
], ids=["header-not-judged", "value-too-long-for-the-box", "more-changes-than-one-asks"])
def test_a_change_that_cannot_be_shown_whole_is_refused_and_not_asked(tmp_path, home, text):
    run, config = _speaking(tmp_path, home, "o = read(CONFIG)\nprint(d.say('keep', COMMON, o, o + %s))\n" % text)
    before = config.read_text()
    with run.editor() as s:
        run.start(s)
        out = (run.ws / "plant.out").read_text()
        run.end_engine(s)
    assert "cannot be shown" in out and _boxes(run) == 0 and config.read_text() == before, out


def test_callers_that_never_finish_leave_the_editor_and_the_users_answer_as_they_are(tmp_path, home):
    """Seven that say half a message and stay: the editor takes keys, and a git beside them is asked about."""
    run, config = _speaking(tmp_path, home, 'import subprocess\nheld = [Door() for i in range(6)]\n'
                            'd.s.sendall(b"\\x05\\0")\n[h.s.sendall(b"\\xff\\0\\0\\0abc") for h in held]\n'
                            'r = subprocess.run(["git", "remote", "add", "up", "../up.git"], capture_output=True, text=True)\n'
                            'print("act=%d" % r.returncode, r.stderr)\n')
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "git remote add up" in box and "act=0" in out and '[remote "up"]' in config.read_text(), out


def test_settings_with_a_zero_byte_are_left_whole(tmp_path, home):
    """Git reads on behind a zero byte: what stands there is the user's, and a write would cut it off."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG).split("\\0")[0]\n'
                            'print(d.say("keep", COMMON, o, o + "%s"))\n' % TRACKED,
                            before=REMOTE + " && printf '# a\\0b\\n[user]\\n\\tname = Kept\\n' >> .git/config")
    text = config.read_bytes()
    with run.editor() as s:
        run.start(s)
        out = (run.ws / "plant.out").read_text()
        run.end_engine(s)
    assert config.read_bytes() == text, out
