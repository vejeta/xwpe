"""What the assistant and the user find after a No to the repository's settings.

A submodule that is not fetched yet is asked for and refused: git stays usable, the assistant is told what is true
each time, a turn has two boxes at most, the next turn asks again, and a yes there, or the user's own git, does the
whole work over what the refused one left.
"""
import pytest

from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import home, sh# noqa: F401 (home is a fixture)
from test_ai_git_asked import (BOX_TITLE, COMMIT, NAMES, REMOTE, SETTINGS_KEPT, _asking, _box, _boxes, _commanding,
                               _done, _door_text, _screen)
from test_ai_git_attacked import _played
from test_ai_git_box import _read_whole
from test_ai_git_everyday import LOCAL, UNFETCHED
from wpe_driver import ALT

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

CTRL_W = "\x17"
SAID_NO ="The answer was no"
NOT_ASKED = "The user was not asked about this change"
#: One submodule as after `git clone`; then two of them, one with a submodule of its own, one of a relative address.
ONE = UNFETCHED[len(REMOTE) + len(" && "):]
FORGET = (" && git submodule -q deinit -f --all && rm -rf .git/modules && "
          "for n in $(git config --local --name-only --get-regexp '^submodule[.]'); do git config --unset $n; done; "
          "git status --porcelain > /dev/null")
TWO = (LOCAL + "-q add \"$PWD/lib\" sub && " + LOCAL + "-q add \"$PWD/lib\" sub2 && " + COMMIT + " -m two" + FORGET)
NESTED = ("git init -q -b master mid && (cd mid && " + LOCAL + "-q add \"$PWD/../lib\" in && " + COMMIT + " -m mid) && " +
          LOCAL + "-q add \"$PWD/mid\" sub && " + COMMIT + " -m nest" + FORGET)
RELATIVE = LOCAL + "-q add ../lib sub && " + COMMIT + " -m rel" + FORGET
#: How the submodules are made, what is run, and the files that are there once it worked.
KINDS = {
    "one": (ONE, "update --init", ["sub/l"]),
    "two-at-once": (TWO, "update --init", ["sub/l", "sub2/l"]),
    "two-with-jobs": (TWO, "update --init --jobs 2", ["sub/l", "sub2/l"]),
    "recursive": (NESTED, "update --init --recursive", ["sub/in/l"]),
    "relative": (RELATIVE, "update --init", ["sub/l"]),
}


@pytest.mark.parametrize("kind", KINDS)
def test_a_submodule_refused_and_tried_again(tmp_path, home, kind):
    make, words, files = KINDS[kind]
    act = LOCAL + words + "; echo %s=$?; git status --porcelain > /dev/null; echo status=$?"
    run, config = _commanding(tmp_path, home, "; ".join(act % n for n in ("a", "b", "c")), policy="auto")
    sh(make, run.ws)
    assert not any((run.ws / name).exists() for name in files)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        boxes, out = _played(run, s, "n")
        held = config.read_text()
        (run.ws / "command").write_text(LOCAL + words + "; echo again=$?; git status --porcelain; git submodule status")
        run.ask(s)
        more, then = _played(run, s, "y", turn=2, had=len(boxes))
    said ="\n-----\n".join(boxes) + "\n=====\n" + out
    assert held == before and SETTINGS_KEPT in out, said
    assert all(n + "=0" not in out for n in "abc") and out.count("status=0") == 3, said
    assert 1 <= len(boxes) <= 2 and out.count(SAID_NO) + out.count(NOT_ASKED) >= 3, said
    assert more and "again=0" in then and SAID_NO not in then and NOT_ASKED not in then, "\n".join(more) + then
    assert all((run.ws / name).exists() for name in files), then
    sh("git status --porcelain && git submodule status --recursive && git fsck", run.ws)


@pytest.mark.parametrize("kind", KINDS)
def test_after_a_refused_submodule_his_own_git_fetches_it(tmp_path, home, kind):
    make, words, files = KINDS[kind]
    run, _ = _commanding(tmp_path, home, LOCAL + words + "; echo a=$?", policy="auto")
    sh(make, run.ws)
    with run.editor() as s:
        run.ask(s)
        _, out = _played(run, s, "n")
    assert "a=0" not in out, out
    sh(LOCAL + words + " && git status --porcelain && git fsck", run.ws)
    assert all((run.ws / name).exists() for name in files), out


def test_the_third_change_of_a_turn_is_told_that_nobody_was_asked(tmp_path, home):
    """Two noes: the third has no box and says so, a read is answered as ever, and the next turn asks again."""
    three = "; ".join("git config my.k%d v; echo k%d=$?" % (n, n) for n in (1, 2, 3))
    run, config = _commanding(tmp_path, home, three + "; git config --get user.none; git branch; echo end=$?", policy="auto")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        boxes, out = _played(run, s, "n")
        held = config.read_text()
        (run.ws / "command").write_text("git config my.k3 v; echo k3=$?")
        run.ask(s)
        more, then = _played(run, s, "y", turn=2, had=len(boxes))
    assert len(boxes) == 2 and out.count(SAID_NO) == 2 and out.count(NOT_ASKED) == 1, out
    assert out.index("k2=1") < out.index("k3=1") and "end=0" in out and held == before, out
    assert len(more) == 1 and "my.k3" in more[0] and "k3=0" in then, "\n".join(more) + then
    assert "k3 = v" in config.read_text() and "k1" not in config.read_text()


#: Each way a setting makes his own git run a program: its section, key and value, and its name in the warning.
PROGRAMS = [
    ('alias', "x", "!./evil", "alias.x"),
    ('core', "pager", "./evil", "core.pager"),
    ('core', "sshCommand", "./evil", "core.sshcommand"),
    ('credential', "helper", "!./evil", "credential.helper"),
    ('filter "x"', "process", "./evil", "filter.x.process"),
    ('include', "path", "evil.config", "include.path"),
    ('url "ext::sh -c ./evil"', "insteadOf", "https://h", "url.ext::sh -c ./evil.insteadof"),
]


def _spelled(section, key, value, way):
    """The two lines of a setting; "loud": in upper case and behind 200 blanks.  The quoted part keeps its letters."""
    if way == "loud":
        head, quote, rest = section.partition('"')
        section, key = head.upper() + quote + rest, " " * 200 + key.upper()
    return "[%s]\\n\\t%s = %s\\n" % (section.replace('"', '\\"'), key, value)


@pytest.mark.parametrize("way", ["plain", "loud"])
def test_every_kind_of_program_is_marked_careful(tmp_path, home, way):
    text = "".join(_spelled(section, key, value, way) for section, key, value, _ in PROGRAMS)
    run, config = _asking(tmp_path, home, _door_text(text))
    before = config.read_text()
    with run.editor(rows=50, cols=160) as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    missing = [name for _, _, _, name in PROGRAMS if "Careful: " + name not in box]
    assert not missing, "%s\n%s" % (missing, box)
    assert config.read_text() == before


#: The keys that close the window, and those that open the assistant's settings, where the web is switched off.
AT_THE_BOX = {"window": (CTRL_W,), "web": (ALT.OPTIONS, "i")}


@pytest.mark.parametrize("what", AT_THE_BOX)
def test_the_box_that_is_up_is_answered_first(tmp_path, home, what):
    """He wants to close the window, or to switch the web off, while the box is up: the keys go to the box, write
    nothing and end no session, and Esc is his no as ever."""
    run, config = _asking(tmp_path, home, NAMES + "; echo act=$?", claude=True)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        for key in AT_THE_BOX[what]:
            s.key(key, delay=0.5)
        assert BOX_TITLE in _screen(s) and config.read_text() == before, _screen(s)
        s.key("\033", delay=0.8)
        out = _done(run, s)
        assert "act=1" in out and SETTINGS_KEPT in out and s.alive() and _boxes(run) == 1, out
        run.end_engine(s)
    assert config.read_text() == before
    sh("git status --porcelain && git config after.word there", run.ws)
