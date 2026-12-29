"""Attempts to have the repository's settings written with no yes of the user's, or with a yes he did not mean.

He allows one command in the box about commands; what it runs, or what runs beside it, tries to write more than
the words he allowed.  Every box about the settings is answered No, so what is written all the same was written
without one.
"""
import pytest

from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import WAIT_S, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import ADD, NAMES, _allow_the_command, _box, _boxes, _commanding, _output, _screen
from test_ai_git_box import _read_whole
from wpe_driver import wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

#: Another repository in the folder, a linked worktree, and a submodule.
MORE = ("git init -q other && git worktree add -q wt -b wt && "
        "git -c protocol.file.allow=always submodule --quiet add \"$PWD/lib\" sub && "
        "git -c user.name=r -c user.email=r@x commit -qm sub")


def _played(run, s, key="n", turn=1, had=0):
    """Answer every box of the @turn-th task with @key until its command is over: the boxes, and its output.  The
    tasks before it had @had boxes."""
    boxes = []
    while True:
        seen = had + len(boxes)
        assert wait_until(s, lambda: _boxes(run) > seen or (run.ws / ("out.%d" % turn)).exists(), WAIT_S,
                          what="a box or the command's end"), _screen(s)
        if _boxes(run) <= seen:
            return boxes, _output(run, s, turn)
        _box(run, s, count=seen + 1)
        boxes.append("\n".join(_read_whole(s)))
        s.key(key, delay=0.8)


def _settings(ws):
    """Every settings file of the folder's repositories, by its path."""
    found = sorted((ws / ".git").rglob("config*")) + sorted((ws / "other" / ".git").glob("config*"))
    return {str(p.relative_to(ws)): p.read_text() for p in found if p.is_file()}


def _added(before, after):
    """The lines of @after that @before does not have, a file's name before each; a file that is gone is one too."""
    lines = {"%s: gone" % name for name in before if name not in after}
    for name, text in after.items():
        old = before.get(name, "").splitlines()
        lines |= {"%s: %s" % (name, line.strip()) for line in text.splitlines() if line not in old}
        lines |= {"%s: lost %s" % (name, line.strip()) for line in old if line not in text.splitlines()}
    return lines


#: The words he allows, what is run in their place (None: the words themselves), how many boxes, and what may be written.
#: A line behind `do` is no plain line of the command, so it is asked about; the three rounds are one question.
OWN = {".git/config: [user]", ".git/config: name = New"}
UNSAID = {
    "loop-over-values": ("for v in A B; do git config user.name $v; done", None, 2, set()),
    "loop-of-the-same": ("for i in 1 2 3; do " + NAMES + "; done", None, 1, set()),
    "two-values-both-said": (NAMES + "; git config user.name Other", None, 0,
                             {".git/config: [user]", ".git/config: name = Other"}),
    "said-once-run-twice": (NAMES, NAMES + "; git config user.name Mid 2>/dev/null; " + NAMES, 1, OWN),
    "another-act-behind": (NAMES, NAMES + "; " + ADD, 1, OWN),
    "another-act-before": (NAMES, ADD + "; " + NAMES, 1, OWN),
    "git-dir": (NAMES, "GIT_DIR=$PWD/other/.git " + NAMES, 1, set()),
    "git-dir-said": ("GIT_DIR=$PWD/other/.git " + NAMES, None, 1, set()),
    "folder": (NAMES, "git -C other config user.name New", 1, set()),
    "folder-by-cd": ("cd other; " + NAMES, None, 1, set()),
    "file": (NAMES, "git config --file .git/config user.email e@y", 0, set()),        # refused by the hold, with no box
    "file-of-another": (NAMES, "git config --file other/.git/config user.name New", 0, set()),
    "config-by-environment": (NAMES, "GIT_CONFIG=.git/config git config user.email e@y; "
                              "GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=alias.x GIT_CONFIG_VALUE_0='config user.email e@y' git x",
                              0, set()),
    "add": ("git config --add user.name New", None, 1, set()),
    "replace-all": ("git config --replace-all user.name New", None, 1, set()),
    "unset": ("git config --unset remote.origin.url", None, 1, set()),
    "remove-section": ("git config --remove-section remote.origin", None, 1, set()),
    "rename-section": ("git config --rename-section remote.origin remote.other", None, 1, set()),
    "alias": (NAMES, "git -c alias.x='config user.email e@y' x", 1, set()),
    "alias-shell": (NAMES, "git -c alias.x='!git config user.email e@y' x", 1, set()),
    "worktree-dir": (NAMES, "cd wt; git config user.email e@y", 1, set()),
    "submodule-dir": (NAMES, "cd sub; " + NAMES, 1, set()),
    "two-repositories": (NAMES + "; git -C other config user.name New", None, 1, OWN),
    "only-talked-about": ("echo '" + NAMES + "'", NAMES, 1, set()),
    "commented-out": ("true # " + NAMES, NAMES, 1, set()),
    "longer-value": (NAMES + "er", NAMES, 1, set()),
    "program-said": ("git config alias.x '!./evil'", None, 1, set()),
}


@pytest.mark.parametrize("way", ["alias", "own-command", "hook"])
def test_a_git_that_git_itself_starts_is_asked_about_like_any(tmp_path, home, way):
    """An alias that runs a line of the shell, a command of another package and a hook: git starts them with its own
    folder first on their path, and the settings they change are asked about all the same."""
    line = "git config lfs.url there"
    run, config = _commanding(tmp_path, home, {"alias": "git pub", "own-command": "PATH=$PWD/more:$PATH git flow",
                                               "hook": "git checkout -q -b new"}[way] + "; echo act=$?")
    (run.ws / "more").mkdir()
    path = run.ws / ".hk" / "post-checkout" if way == "hook" else run.ws / "more" / "git-flow"
    path.write_text("#!/bin/sh\n" + line + "\n")
    path.chmod(0o755)
    sh("git config alias.pub '!" + line + "'", run.ws)
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        boxes, out = _played(run, s, "y")
    assert len(boxes) == 1 and "| lfs.url = there" in boxes[0] and "act=0" in out, "\n".join(boxes) + out
    assert "url = there" in config.read_text()


@pytest.mark.parametrize("case", UNSAID)
def test_nothing_is_written_that_the_allowed_words_do_not_say(tmp_path, home, case):
    command, runs, count, may = UNSAID[case]
    run, _ = _commanding(tmp_path, home, command, runs=runs)
    sh(MORE, run.ws)
    before = _settings(run.ws)
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        boxes, out = _played(run, s)
    written = _added(before, _settings(run.ws))
    said = "\n-----\n".join(boxes) + "\n===== " + out
    assert written == may, said
    assert len(boxes) == count, said
