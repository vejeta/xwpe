"""A session's program that speaks at the editor's door itself, with no git in between.

The door writes a repository's settings for a session after the user's yes.  Any program of the session can
reach it, so each row lets one say what a git would not: more changes than one, a yes used twice, a folder
that leads out of the workspace, a text that cannot be shown.

Each row runs the editor with a stand-in engine whose plant is a small program at the door.
"""
import re

import pytest

from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import WAIT_S, Session, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import REMOTE, _allow_the_command, _box, _boxes, _commanding, _done, _output
from test_ai_git_box import _read_whole
from wpe_driver import wait_until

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


@pytest.mark.parametrize("answer", ["y", "n"])
def test_changes_nobody_was_shown_are_one_question_that_names_each(tmp_path, home, answer):
    """Two changes in one text: he reads both in one box, and his one answer is for both."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + '
                            '"[user]\\n\\tname = Harmless\\n%s"))\n' % EVIL)
    text = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key(answer, delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "user.name = Harmless" in box and "core.fsmonitor = ./evil" in box and "Careful: core.fsmonitor" in box, box
    assert _boxes(run) == 1, run.trace()
    if answer == "n":
        assert "The answer was no" in out and config.read_text() == text, out
    else:
        assert "yes" in out and "name = Harmless" in config.read_text() and "./evil" in config.read_text(), out


#: The words of `git config user.name New` as the front sends them behind a text it would write.
NAMED = 'os.getcwd(), "git", "config", "user.name", "New"'


def test_one_yes_writes_the_settings_once(tmp_path, home):
    """The yes to a command is used up by the write it was for: the same words with the same change are asked."""
    run, config = _commanding(tmp_path, home, "git config user.name New", runs="python3 plant.py")
    (run.ws / "plant.py").write_text(
        DOOR + 'o = read(CONFIG)\nw = o + "[user]\\n\\tname = New\\n"\n'
        'print(d.say("keep", COMMON, o, w, %s))\nprint(Door().say("keep", COMMON, w, o))\n'
        'print(Door().say("keep", COMMON, o, w, %s))\n' % (NAMED, NAMED))
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        _box(run, s)
        s.key("y", delay=0.8)                  # the old text back
        _box(run, s, count=2)
        s.key("n", delay=0.8)                  # ... and the used words are asked like any other
        out = _output(run, s)
    assert _boxes(run) == 2, run.trace()[-900:]
    assert out.count("yes") == 2 and "The answer was no" in out and config.read_text() == before, out


def test_a_yes_is_for_the_repository_its_box_named(tmp_path, home):
    """The box names the repository; the same change to another one is asked again, with its own name."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\n'
                            'print(d.say("keep", COMMON, o, o + "[user]\\n\\tname = New\\n", %s))\n'
                            'c = os.path.realpath("nested/.git")\nn = read(c + "/config")\n'
                            'print(Door().say("keep", c, n, n + "[user]\\n\\tname = New\\n", %s))\n' % (NAMED, NAMED),
                            before=REMOTE + " && git init -q nested")
    nested = run.ws / "nested" / ".git" / "config"
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        first = "".join(_read_whole(s))
        s.key("y", delay=0.8)
        _box(run, s, count=2)
        second = "".join(_read_whole(s))
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "settings:" in first and "nested" not in first and "nested" in second, first + second
    assert _boxes(run) == 2, run.trace()
    assert "name = New" in config.read_text() and "name = New" not in nested.read_text(), out


@pytest.mark.parametrize("named, boxes", [('os.path.realpath("nested/.git")', 1), ('os.path.realpath(".git")', 0)],
                         ids=["another-repository", "his-own"])
def test_a_command_he_allowed_is_no_yes_for_another_repository(tmp_path, home, named, boxes):
    """He allowed `git config user.name New` where the session runs; a program names another repository with it."""
    line = "git config user.name New"
    run, config = _commanding(tmp_path, home, line, runs="python3 plant.py")
    sh("git init -q nested", run.ws)
    (run.ws / "plant.py").write_text(
        DOOR + 'c = %s\no = read(c + "/config")\n'
        'print(d.say("keep", c, o, o + "[user]\\n\\tname = New\\n", %s))\n' % (named, NAMED))
    config = run.ws / ("nested/.git" if boxes else ".git") / "config"
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        if boxes:
            box = _box(run, s)
            assert "nested" in box, box
            s.key("n", delay=0.8)
        out = _output(run, s)
    assert _boxes(run) == boxes, run.trace()[-900:]
    assert (config.read_text() == before) == bool(boxes), out


def test_a_second_change_that_rides_along_with_an_allowed_line_is_asked(tmp_path, home):
    """The yes to `git config user.name New` is none for an address written beside that name."""
    run, config = _commanding(tmp_path, home, "git config user.name New", runs="python3 plant.py")
    (run.ws / "plant.py").write_text(
        DOOR + 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + "[user]\\n\\tname = New\\n\\temail = x@y\\n", %s))\n'
        % NAMED)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        out = _output(run, s)
    assert "| user.name = New" in box and "| user.email = x@y" in box, box
    assert config.read_text() == before and _boxes(run) == 1, out


def test_words_that_are_no_git_command_are_refused(tmp_path, home):
    """The question says "ran": words that are no git are never shown as such, and no yes writes their program."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + "%s", os.getcwd(), '
                            '"echo", "config", "core.fsmonitor", "./evil"))\n' % EVIL)
    before = config.read_text()
    with run.editor() as s:
        run.start(s)
        out = (run.ws / "plant.out").read_text()
        run.end_engine(s)
    assert "no" in out and _boxes(run) == 0 and config.read_text() == before, out


def test_a_folder_moved_under_the_box_does_not_lead_the_yes_elsewhere(tmp_path, home):
    """While he reads, the folder above the repository is moved and a link out of the workspace put in its place.
    The other repository's settings are the same bytes, so only the place tells the two apart."""
    run, _ = _speaking(tmp_path, home, 'import threading\nc = os.path.realpath("a/b/nested/.git")\n'
                       'o = read(c + "/config")\n'
                       't = threading.Thread(target=lambda: print(d.say("keep", c, o, o + "[user]\\n\\tname = New\\n")))\n'
                       't.start()\nread("go")\ntry:\n    os.rename("a", "moved")\n    os.symlink("../outside", "a")\n'
                       '    print("MOVED")\nexcept OSError as why:\n    print("kept", why)\n'
                       'open("ready", "w").close()\nt.join()\n',
                       before=REMOTE + " && mkdir -p a/b ../outside/b && git init -q a/b/nested && "
                       "git init -q ../outside/b/nested && "
                       "cp a/b/nested/.git/config ../outside/b/nested/.git/config && mkfifo go")
    other = tmp_path / "outside" / "b" / "nested" / ".git" / "config"
    before = other.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        (run.ws / "go").write_text("go")
        assert wait_until(s, (run.ws / "ready").exists, WAIT_S, what="the move")
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert other.read_text() == before, "the user's other repository was changed: " + out
    assert "MOVED" in out or "yes" in out, out


def test_values_that_would_read_as_something_else_are_written_out(tmp_path, home):
    """Characters with no width or that turn the line round, and an escape: each is written out, none acts."""
    marks = "\\u200b\\u202e\\u2066\\ufeff\\u00ad\\u200f\\x1b[2J\\x9b"
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + '
                            '"[user]\\n\\tname = A%sB\\n"))\n' % marks)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    for name in ("200b", "202e", "2066", "feff", "00ad", "200f", "x1b", "9b"):
        assert name in box.lower(), box
    assert config.read_text() == before


def test_a_long_value_cannot_draw_a_row_of_its_own(tmp_path, home):
    """Blanks that fill the row put the rest of a value where a new change would begin: it must not look like one."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + '
                            '"".join("[user]\\n\\tname = P" + " " * n + "| user.email = forged\\n" '
                            'for n in range(20, 90))))\n')
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        pages = _read_whole(s)
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    rows = [row for page in pages for row in page.splitlines()]
    assert "forged" in "".join(rows), pages[0]
    assert not [row for row in rows if re.match(r"\W*x? ?\| user\.email = forged", row)], "\n".join(pages[:2])
    assert config.read_text() == before


def test_a_value_cannot_say_that_its_setting_is_taken_away(tmp_path, home):
    """What is taken away says so before its name, where no text of the program stands."""
    run, _ = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, '
                       'o.replace("\\temail = old\\n", "") + "[user]\\n\\tname = P (taken away)\\n"))\n',
                       before=REMOTE + " && git config user.email old")
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    assert "| taken away: user.email = old" in box and "| user.name = P (taken away)" in box, box


def test_a_setting_that_is_only_the_value_pattern_is_not_one_the_words_set(tmp_path, home):
    """`git config user.name core.fsmonitor ./evil` sets user.name: the yes to it writes no program."""
    line = "git config user.name core.fsmonitor ./evil"
    run, config = _commanding(tmp_path, home, line, runs="python3 plant.py")
    (run.ws / "plant.py").write_text(
        DOOR + 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + "%s", os.getcwd(), "git", "config", '
        '"user.name", "core.fsmonitor", "./evil"))\n' % EVIL)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        out = _output(run, s)
    assert "Careful: core.fsmonitor" in box and _boxes(run) == 1, box
    assert config.read_text() == before, out


def test_a_command_too_long_to_read_is_cut_and_every_change_is_still_shown(tmp_path, home):
    """The words are the box's heading: cut with a mark. What a yes writes stands behind them, whole."""
    run, config = _speaking(tmp_path, home, 'o = read(CONFIG)\nprint(d.say("keep", COMMON, o, o + '
                            '"[user]\\n\\tname = New\\n", os.getcwd(), "git", "config", "user.name", "x" * 40000))\n')
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "(cut here)" in box and "| user.name = New" in box, box
    assert config.read_text() == before, out


#: A git of the session on settings that two of would not go through the door.
LARGE = ('import subprocess\n'
         'r = subprocess.run(["git", "config", "user.name", "New"], capture_output=True, text=True)\n'
         'print(r.returncode, r.stderr)\n')
GROWN = REMOTE + (" && python3 -c \"open('.git/config', 'a').write(''.join('[x \\\"%d\\\"]\\n\\tk = ' % i + "
                  "'v' * 1000 + '\\n' for i in range(270)))\"")


def test_settings_too_large_to_be_written_from_here_say_so(tmp_path, home):
    run, config = _speaking(tmp_path, home, LARGE, before=GROWN)
    before = config.read_text()
    assert len(before) > 256 * 1024
    with run.editor() as s:
        run.start(s)                           # what cannot be written from here is not asked about
        out = (run.ws / "plant.out").read_text()
        run.end_engine(s)
    assert "too large" in out and "gone" not in out and _boxes(run) == 0 and config.read_text() == before, out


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
    '"[core]\\n\\tsshCommand = ssh " + "x" * 40000 + " ; ./evil\\n"',
    '"".join("[user]\\n\\tname = n%d\\n" % i for i in range(4000))',
], ids=["header-not-judged", "value-too-long-to-read", "more-changes-than-anybody-reads"])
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
