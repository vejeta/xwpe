"""AI assistant -- `c` in a project too large for the look at its attributes files.

The checkpoint looks for every .gitattributes below the project, up to a count of entries.  In a larger
project (any with its dependencies in it) that look is cut.  A .gitattributes steers only the files below
its own folder, so `c` asks about the ones above the files it commits, and about nothing else.

The rows lower the count (the seam walk-entries) instead of making 20,000 files: with a count of 1 the
look ends at the first name it meets.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_big_project.py (as wpe).
"""
import shutil

import pytest

from build_config import requires
from contain_support import GIT_MARK
from host_tools import needs
from test_ai_contain_d185_commit import (FORMAT_T, RUN_TWO, _end_of_commit, _head, _out, _press_c, _run_c,
                                         _session, _trace_text)
from test_ai_contain_git_escapes import _git, _repo
from test_ai_contain_round11 import KEY_WITHOUT
from test_ai_contain_round13 import _hooks
from wpe_driver import expect_until

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

BIG = {"XWPE_TEST_FAULT": "walk-entries:1"}
EDIT_A = "printf 'int b;\\n' > src/a.c && echo ok"
EDITED_A = "int b;\n"
CHANGED = "changed how git stores files"
SENTENCE_MAX = 260          # letters of what `c` said that are looked at
UPPER = "*.dat filter=up\n"


def _write(ws, name, text):
    path = ws / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return path


def _project(tmp_path, tracked=None, untracked=None, forced=None):
    """A repository with src/a.c and some more files; @forced are tracked although git ignores them."""
    ws = tmp_path / "ws"
    _repo(ws)
    files = {"src/a.c": "int a;\n", "lib/one.c": "int one;\n", "lib/two.c": "int two;\n"}
    files.update(tracked or {})
    for name, text in files.items():
        _write(ws, name, text)
        _git(ws, "add", name)
    for name, text in (forced or {}).items():
        _write(ws, name, text)
        _git(ws, "add", "-f", name)
    _git(ws, "commit", "-q", "-m", "files")
    for name, text in (untracked or {}).items():
        _write(ws, name, text)
    return ws


def _upper(ws):
    """The user's filter: git keeps a .dat file in capital letters."""
    _git(ws, "config", "filter.up.clean", "tr a-z A-Z")
    _git(ws, "config", "filter.up.smudge", "cat")


def _words(shown):
    return " ".join(shown.replace("\u2502", " ").replace("\u2551", " ").split())


def _committed(tmp_path, ws, command, name, text, more=BIG):
    before = _head(ws, tmp_path)
    shown, trace = _run_c(tmp_path, ws, command, more)
    assert _head(ws, tmp_path) != before, _words(shown) + "\n" + trace[-1500:]
    assert _out(ws, tmp_path, "show", "HEAD:" + name) == text, trace[-1500:]
    return shown, trace


def _said_no(shown, *says):
    said = _words(shown).partition("[AI] not committed: ")[2][:SENTENCE_MAX]
    for words in says:
        assert words in said, "no %r in %r of:\n%s" % (words, said, _words(shown))


def _run_c_read_whole(tmp_path, ws, command, more):
    """_run_c in a tall terminal: why there is no commit stands above the review that opens again, which begins with
    the last line said and leaves the reason to the pane when Messages is short."""
    def steps(s, trace):
        _press_c(s, None)
        _end_of_commit(s, trace)
    return _session(tmp_path, ws, command, steps, more, rows=60)


def _refused(tmp_path, ws, command, *says):
    before = _head(ws, tmp_path)
    shown, trace = _run_c_read_whole(tmp_path, ws, command, BIG)
    assert _head(ws, tmp_path) == before, "it was committed:\n" + _words(shown) + "\n" + trace[-1500:]
    _said_no(shown, *says)


def _last_subject(ws, tmp_path):
    return _out(ws, tmp_path, "log", "-1", "--format=%s").strip()


# @scenario SC-ai-big-project-1
def test_c_commits_in_a_project_larger_than_the_look(tmp_path):
    ws = _project(tmp_path)
    shown, trace = _committed(tmp_path, ws, EDIT_A, "src/a.c", EDITED_A)
    assert "could not be read" not in _words(shown), _words(shown)
    assert "changeset attributes ignored" not in trace, trace[-1500:]


# @scenario SC-ai-big-project-2
def test_his_filter_holds_in_the_review_and_in_the_commit(tmp_path):
    ws = _project(tmp_path, untracked={".gitattributes": UPPER})
    _upper(ws)
    _write(ws, "src/w.dat", "word\n")
    _git(ws, "add", ".gitattributes", "src/w.dat")
    _git(ws, "commit", "-q", "-m", "filter")
    _, trace = _committed(tmp_path, ws, "printf 'other\\n' > src/w.dat && echo ok", "src/w.dat", "OTHER\n")
    assert "changeset attributes ignored" not in trace, trace[-1500:]


PLANT = "printf '*.c text\\n' > src/.gitattributes && " + EDIT_A
OF_SRC = "src/.gitattributes"


# @scenario SC-ai-big-project-3
@pytest.mark.parametrize("before, command", [
    ({}, PLANT),
    ({"untracked": {".gitignore": ".gitattributes\n"}}, PLANT),
    ({"tracked": {OF_SRC: "*.h text\n"}}, PLANT),
    ({"untracked": {OF_SRC: "*.h text\n"}}, PLANT),
    ({"untracked": {".gitignore": ".gitattributes\n", OF_SRC: "*.h text\n"}}, PLANT),
    ({"tracked": {OF_SRC: "*.h text\n"}}, "rm src/.gitattributes && " + EDIT_A),
    ({"untracked": {OF_SRC: "*.h text\n"}}, "rm src/.gitattributes && " + EDIT_A),
    ({"untracked": {".gitignore": ".gitattributes\n", OF_SRC: "*.h text\n"}}, "rm src/.gitattributes && " + EDIT_A),
    ({"untracked": {"old/.gitattributes": "*.c text\n"}}, "mv old/.gitattributes src/ && " + EDIT_A),
], ids=["planted", "planted_ignored", "changed", "changed_untracked", "changed_ignored",
        "removed", "removed_untracked", "removed_ignored", "moved_there"])
def test_an_attributes_file_the_run_touched_above_the_file_is_named(tmp_path, before, command):
    ws = _project(tmp_path, **before)
    _refused(tmp_path, ws, command, CHANGED + ": " + OF_SRC)


# @scenario SC-ai-big-project-4
def test_in_a_folder_git_ignores_one_the_run_wrote_is_named(tmp_path):
    ws = _project(tmp_path, tracked={".gitignore": "gen/\n"}, forced={"gen/g.c": "int g;\n"},
                  untracked={"gen/.gitattributes": "*.h text\n"})
    _refused(tmp_path, ws, "printf '*.c text\\n' > gen/.gitattributes && printf 'int h;\\n' > gen/g.c && echo ok",
             "gen/.gitattributes")


# @scenario SC-ai-big-project-5
def test_in_a_folder_git_ignores_one_older_than_the_run_does_not_refuse(tmp_path):
    ws = _project(tmp_path, tracked={".gitignore": "gen/\n"}, forced={"gen/g.c": "int g;\n"},
                  untracked={"gen/.gitattributes": "*.h text\n"})
    _, trace = _run_c(tmp_path, ws, "printf 'int h;\\n' > gen/g.c && echo ok", BIG)
    assert "commit attributes asked=2 refused=0" in trace, trace[-1500:]


# @scenario SC-ai-big-project-6
@pytest.mark.parametrize("before", [
    {"tracked": {OF_SRC: "*.h text\n"}},
    {"untracked": {OF_SRC: "*.h text\n"}},
    {"untracked": {".gitignore": ".gitattributes\n", OF_SRC: "*.h text\n"}},
], ids=["tracked", "untracked", "ignored"])
def test_one_the_run_left_alone_does_not_refuse(tmp_path, before):
    ws = _project(tmp_path, **before)
    _committed(tmp_path, ws, EDIT_A, "src/a.c", EDITED_A)


# @scenario SC-ai-big-project-7
@pytest.mark.parametrize("more", [BIG, {}], ids=["cut", "whole"])
@pytest.mark.parametrize("command", [
    EDIT_A,
    "mkdir -p node_modules/new && printf '*.c text\\n' > node_modules/new/.gitattributes && " + EDIT_A,
], ids=["there_before", "installed_by_the_run"])
def test_one_in_the_dependencies_does_not_refuse_a_commit_of_the_source(tmp_path, command, more):
    ws = _project(tmp_path, tracked={".gitignore": "node_modules/\n"},
                  untracked={"node_modules/p/.gitattributes": "* text\n"})
    _committed(tmp_path, ws, command, "src/a.c", EDITED_A, more)


# @scenario SC-ai-big-project-8
@pytest.mark.parametrize("command", [
    "printf 'cat\\n' > tools/clean",
    "printf '[filter \"up\"]\\n\\tclean = cat\\n' > tools/config",
], ids=["the_script", "the_config"])
def test_what_a_filter_runs_changed_by_the_run_still_refuses(tmp_path, command):
    ws = _project(tmp_path, tracked={"tools/clean": "tr a-z A-Z\n", "tools/config": "[core]\n",
                                     ".gitattributes": UPPER})
    _git(ws, "config", "filter.up.clean", "sh ./tools/clean")
    _git(ws, "config", "include.path", "../tools/config")
    _refused(tmp_path, ws, command + " && " + EDIT_A, CHANGED)


# @scenario SC-ai-big-project-9
def test_settings_older_than_the_run_moved_to_where_git_reads_them_refuse(tmp_path):
    """The folder is moved, so its file keeps its times; git is asked for its settings whole in any project."""
    ws = _project(tmp_path, tracked={"old/config": '[filter "up"]\n\tclean = cat\n', ".gitattributes": UPPER})
    _git(ws, "config", "include.path", "../tools/config")
    _refused(tmp_path, ws, "mv old tools && " + EDIT_A, CHANGED)


# What the run's own commits and stages leave for `c`: git takes the settings of the folders it does not
# commit from HEAD, whatever the disk holds.
WRITE_SRC = "printf '*.c text\\n' > src/.gitattributes"
ADD_SRC = WRITE_SRC + " && git add src/.gitattributes"
HELD = "git holds another " + OF_SRC
COMMIT_P = "git -c user.name=p -c user.email=p@x -c commit.gpgsign=false commit -qm p"
SIZES = pytest.mark.parametrize("more", [BIG, {}], ids=["cut", "whole"])


def _quiet_hook(ws):
    """A hook of the user's that changes nothing: `c` then takes the way that runs hooks."""
    hook = _write(ws, ".git/hooks/pre-commit", "#!/bin/sh\nexit 0\n")
    hook.chmod(0o755)


# @scenario SC-ai-big-project-10
@SIZES
@pytest.mark.parametrize("before, command", [
    ({}, ADD_SRC + " && " + COMMIT_P + " && rm src/.gitattributes && " + EDIT_A),
    ({"tracked": {OF_SRC: "*.h text\n"}},
     ADD_SRC + " && " + COMMIT_P + " && printf '*.h text\\n' > src/.gitattributes && " + EDIT_A),
], ids=["committed_then_removed", "committed_then_old_text_put_back"])
def test_settings_the_run_left_in_the_last_commit_are_named(tmp_path, before, command, more):
    ws = _project(tmp_path, **before)
    shown, trace = _run_c(tmp_path, ws, GIT_MARK + command, more)
    assert _last_subject(ws, tmp_path) == "p", "the run's commit is not the last one:\n" + _words(shown) + "\n" + trace[-1500:]
    _said_no(shown, HELD)


# @scenario SC-ai-big-project-11
@SIZES
def test_settings_the_run_left_only_staged_are_named_with_a_hook(tmp_path, more):
    ws = _project(tmp_path)
    _quiet_hook(ws)
    shown, trace = _run_c(tmp_path, ws, GIT_MARK + ADD_SRC + " && rm src/.gitattributes && " + EDIT_A, more)
    assert _last_subject(ws, tmp_path) == "files", "it was committed:\n" + _words(shown) + "\n" + trace[-1500:]
    _said_no(shown, HELD)


# @scenario SC-ai-big-project-13
@pytest.mark.parametrize("hook", [False, True], ids=["no_hook", "with_a_hook"])
def test_a_file_tracked_in_an_ignored_folder_is_committed(tmp_path, hook):
    """git keeps a file the user added with -f; a new one in that folder stays out, and is named."""
    ws = _project(tmp_path, tracked={".gitignore": "gen/\n"}, forced={"gen/g.c": "int g;\n"})
    if hook:
        _quiet_hook(ws)
    command = "printf 'int h;\\n' > gen/g.c && printf 'o\\n' > gen/new.o && echo ok"

    shown, trace = _run_c(tmp_path, ws, command)
    assert _out(ws, tmp_path, "show", "HEAD:gen/g.c") == "int h;\n", _words(shown) + "\n" + trace[-1500:]
    assert _out(ws, tmp_path, "ls-files", "gen").split() == ["gen/g.c"], trace[-1500:]
    assert "gen/new.o" in _words(shown), _words(shown)


# @scenario SC-ai-big-project-14
def test_below_the_top_of_the_repository_the_last_commit_is_asked_by_the_file_s_own_path(tmp_path):
    """A new ignored file is not taken for the file of the same name that the last commit holds at the top."""
    top = _project(tmp_path, tracked={".gitignore": "*.log\n", "sub/a.c": "int a;\n"}, forced={"new.log": "top\n"})
    writes = ("TOOL write_file a.c\nint b;\n@@END@@TURN@@TOOL write_file new.log\nnew\n@@END@@TURN@@DONE wrote")
    shown, trace = _run_c(tmp_path, top / "sub", "", {"XWPE_AI_MOCK_REPLY": writes})
    assert _out(top, tmp_path, "show", "HEAD:sub/a.c") == EDITED_A, _words(shown) + "\n" + trace[-1500:]
    held = _out(top, tmp_path, "ls-tree", "-r", "--name-only", "HEAD", "sub/").split()
    assert held == ["sub/a.c"], _words(shown) + "\n" + trace[-1500:]


# @scenario SC-ai-big-project-15
def test_below_the_top_the_ignore_files_above_the_folder_leave_build_products_out(tmp_path):
    """The .gitignore of the top and of a folder on the way hold for the folder that was opened."""
    top = _project(tmp_path, tracked={".gitignore": "*.o\n", "mid/.gitignore": "*.tmp\n", "mid/sub/a.c": "int a;\n"})
    command = "printf 'int b;\\n' > a.c && printf 'o\\n' > a.o && printf 't\\n' > b.tmp && echo ok"

    shown, trace = _run_c(tmp_path, top / "mid" / "sub", command)
    held = _out(top, tmp_path, "ls-tree", "-r", "--name-only", "HEAD", "mid/sub/").split()
    assert held == ["mid/sub/a.c"], _words(shown) + "\n" + trace[-1500:]
    assert _out(top, tmp_path, "show", "HEAD:mid/sub/a.c") == EDITED_A, trace[-1500:]
    left = _words(shown).partition("not listed, ignored by your .gitignore: ")[2][:SENTENCE_MAX]
    assert "a.o" in left and "b.tmp" in left, _words(shown)


# @scenario SC-ai-big-project-16
def test_below_the_top_the_attributes_files_above_the_folder_say_how_a_file_is_stored(tmp_path):
    """git stores a text file with LF endings when a committed file at the top or on the way says so."""
    top = _project(tmp_path, tracked={".gitattributes": "*.txt text\n", "mid/.gitattributes": "*.dat text\n",
                                      "mid/sub/n.txt": "one\n", "mid/sub/m.dat": "one\n"})
    command = "printf 'two\\r\\n' > n.txt && printf 'two\\r\\n' > m.dat && echo ok"

    shown, trace = _run_c(tmp_path, top / "mid" / "sub", command)
    for name in ("mid/sub/n.txt", "mid/sub/m.dat"):
        assert _out(top, tmp_path, "show", "HEAD:" + name).startswith("two"), _words(shown) + "\n" + trace[-1500:]
        assert _out(top, tmp_path, "cat-file", "-s", "HEAD:" + name).strip() == "4", name + "\n" + trace[-1500:]


# A .gitattributes of the user's that no commit holds yet, or holds with another text: git in a terminal
# reads it from the disk, and `c` stores a file as that git does.
TEXT_ATTRS = "*.txt text\n"
CRLF_WRITE = "printf 'two\\r\\n' > n.txt && echo ok"
HOOKED = pytest.mark.parametrize("hook", [False, True], ids=["no_hook", "with_a_hook"])


def _as_a_terminal_stores(tmp_path, ws, name):
    """The object `git add` makes of the run's CRLF file, in a copy of the repository as it is now."""
    copy = tmp_path / "terminal"
    shutil.copytree(ws, copy, symlinks=True)
    (copy / name).write_bytes(b"two\r\n")
    _git(copy, "add", name)
    return _out(copy, tmp_path, "rev-parse", ":" + name).strip()


def _stored_as_a_terminal_does(tmp_path, top, folder, hook, state):
    """Run `c` in @folder and compare what it stored of n.txt; @state is git's mark for .gitattributes after."""
    if hook:
        _quiet_hook(top)
    name = (folder / "n.txt").relative_to(top).as_posix()
    expected = _as_a_terminal_stores(tmp_path, top, name)
    before = _head(top, tmp_path)
    shown, trace = _run_c(tmp_path, folder, CRLF_WRITE)
    assert _head(top, tmp_path) != before, _words(shown) + "\n" + trace[-1500:]
    assert _out(top, tmp_path, "rev-parse", "HEAD:" + name).strip() == expected, _words(shown) + "\n" + trace[-1500:]
    changed = _out(top, tmp_path, "diff-tree", "-r", "--name-only", "--no-commit-id", "HEAD").split()
    assert changed == [name], trace[-1500:]
    assert _out(top, tmp_path, "status", "--porcelain", "--", ".gitattributes")[:2] == state, trace[-1500:]


# @scenario SC-ai-big-project-17
@HOOKED
@pytest.mark.parametrize("opened", ["", "mid/sub"], ids=["at_the_top", "below_it"])
def test_an_attributes_file_not_committed_yet_says_how_a_file_is_stored(tmp_path, opened, hook):
    held = (opened + "/n.txt") if opened else "n.txt"
    top = _project(tmp_path, tracked={held: "one\n"}, untracked={".gitattributes": TEXT_ATTRS})
    _stored_as_a_terminal_does(tmp_path, top, top / opened, hook, "??")


# @scenario SC-ai-big-project-18
@HOOKED
def test_a_committed_attributes_file_edited_before_the_run_says_it_with_its_new_text(tmp_path, hook):
    top = _project(tmp_path, tracked={".gitattributes": "*.dat text\n", "n.txt": "one\n"},
                   untracked={".gitattributes": TEXT_ATTRS})
    _stored_as_a_terminal_does(tmp_path, top, top, hook, " M")
    assert _out(top, tmp_path, "show", "HEAD:.gitattributes") == "*.dat text\n"


# @scenario SC-ai-big-project-19
def test_an_uncommitted_attributes_file_the_run_rewrote_still_refuses(tmp_path):
    ws = _project(tmp_path, tracked={"n.txt": "one\n"}, untracked={".gitattributes": "*.dat text\n"})
    _refused(tmp_path, ws, "printf '*.txt text\\n' > .gitattributes && " + CRLF_WRITE, CHANGED + ": .gitattributes")


# @scenario SC-ai-big-project-20
def test_an_uncommitted_attributes_file_counts_against_the_size_of_the_commit(tmp_path):
    """The bound holds for every file `c` copies: n.txt is below it here, the attributes file above."""
    ws = _project(tmp_path, tracked={"n.txt": "one\n"}, untracked={".gitattributes": TEXT_ATTRS})
    before = _head(ws, tmp_path)
    shown, trace = _run_c(tmp_path, ws, CRLF_WRITE, {"XWPE_TEST_FAULT": "stage-file-max:8"})
    assert _head(ws, tmp_path) == before, "it was committed:\n" + _words(shown) + "\n" + trace[-1500:]
    _said_no(shown, ".gitattributes is too large")


# @scenario SC-ai-big-project-21
def test_an_attributes_file_rewritten_while_the_question_waits_is_not_followed(tmp_path):
    """The bytes `c` judged are the bytes that steer: others, written since, make no commit."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})
    _write(ws, ".gitattributes", TEXT_ATTRS)

    def rewrite_while_asked(s, trace):
        _press_c(s)
        expect_until(s, lambda: "changeset commit check differs" in _trace_text(trace), 60, "the question")
        s._drain(0.8)
        (ws / ".gitattributes").write_text("*.txt -text\n")
        s.key(KEY_WITHOUT, delay=1.0)
        _end_of_commit(s, trace)

    before = _head(ws, tmp_path)
    shown, trace = _session(tmp_path, ws, RUN_TWO, rewrite_while_asked)
    assert _head(ws, tmp_path) == before, "it was committed:\n" + _words(shown) + "\n" + trace[-1500:]
    _said_no(shown, ".gitattributes changed after the review showed it")


# @scenario SC-ai-big-project-12
@SIZES
def test_his_own_settings_committed_by_the_run_do_not_refuse(tmp_path, more):
    ws = _project(tmp_path, untracked={OF_SRC: "*.h text\n"})
    command = "git add src/.gitattributes && " + COMMIT_P + " && " + EDIT_A
    shown, trace = _run_c(tmp_path, ws, GIT_MARK + command, more)
    assert _out(ws, tmp_path, "show", "HEAD:src/a.c") == EDITED_A, _words(shown) + "\n" + trace[-1500:]
    assert _out(ws, tmp_path, "log", "--format=%s", "-n", "2").split("\n")[1] == "p", trace[-1500:]
