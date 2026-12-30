"""The commit `c` makes is built from the bytes the review showed.

What the review showed is what the commit holds.  The review records
the identity of every listed file (a digest of its bytes, its kind and its
executable bit); at `c` the editor reads each listed file once, refuses the
commit when a file is no longer the one shown, writes the bytes it read into a
stage, and makes the commit from the stage in one start, moving the branch and
the index together or neither.  When a `c` makes no commit the review is built
again and its keys wait.

A row asserts on the HOST (the disk, git) and not on the screen alone.
"""
import os
import stat

import pytest
from host_tools import needs
from wpe_driver import (WpeSession, ALT, expect_trace, expect_until, wait_box_keys,
                        wait_screen, wait_trace, wait_until, pane_rows_if_drawn)
from gui_owner import REVIEW_SETTLED
from contain_support import SEED
from build_config import requires
from test_ai_changeset import _messages_now, _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _host, _repo
from test_ai_contain_round11 import KEY_WITHOUT, IDENT_ENV
from test_ai_contain_round13 import _hooks, _show, _head

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

RUN_EDIT = "printf 'int x;\\n' > t.c && echo ok"
RUN_TWO = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"
# a formatter that changes t.c, so the question about applying its change comes
FORMAT_T = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"
COMMIT_ENDS = "changeset commit end"


PLANT_ENV = "XWPE_TEST_HOOK_PLANT"
# The paths a row has the editor offer as files the hooks made, by the row's own folder (git refuses to add
# the hostile ones, so no hook can make them): the seam applies to the sessions of that row only.
PLANTED_PATHS = {}


def _env(tmp_path, command, more=None):
    trace = tmp_path / "trace.txt"
    planted = PLANTED_PATHS.get(str(tmp_path))
    if planted:
        more = dict(more or {})
        more[PLANT_ENV] = "\n".join(os.fsdecode(p) for p in planted)
    reply = "@@TURN@@".join(["TOOL run_command %s" % command, "DONE ran it"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state")}
    env.update(IDENT_ENV)
    env.update(more or {})
    return env, trace


def _open_review(s, trace):
    """Ask the assistant for the run and wait until its review is on screen."""
    s.key(ALT.AI)
    s.key("g")
    s.key("run it")
    s.key("\r", delay=1.0)
    expect_trace(s, trace, "changeset n=", 60)
    expect_until(s, lambda: bool(pane_rows_if_drawn(s.display(drain=0), "Messages")), 15,
                 "the Messages window of the review")
    wait_box_keys(s, trace, REVIEW_SETTLED)


def _press_c(s, message=None):
    """Press c, type @message when given, press Enter."""
    s.key("c", delay=1.2)
    if message:
        s.key(message, delay=0.4)
    s.key("\r", delay=1.2)


def _open_message(s):
    """Press c and wait for the box of the commit message: the next key is the box's."""
    s.key("c", delay=0)
    assert wait_screen(s, "Commit message", 30), "\n".join(s.display(drain=0))


def _screen(s):
    """The Messages rows, once its frame is drawn whole: a look right after
    the end of a commit can come in the middle of the repaint it started."""
    return "\n".join(_messages_now(s))


def _session(tmp_path, ws, command, steps, more=None, cols=160, rows=40, filename="t.c", from_pane=False):
    """Run @command, open the review, call @steps(s, trace); (the Messages text, the trace).  With @from_pane he
    asks for the run in the assistant's pane, so the pane is the window he types in after the review."""
    env, trace = _env(tmp_path, command, more)
    with WpeSession(str(ws), ORIG, filename=filename, env_extra=env, cols=cols, rows=rows) as s:
        if from_pane:
            s.key(ALT.AI, delay=0.3)
            s.key("a", delay=0.8)
        _open_review(s, trace)
        steps(s, trace)
        s._drain(0.8)
        shown = _screen(s)
        if "The assistant has finished" not in s.display(drain=0)[-1]:
            s.key("a", delay=0.8)            # a review that is still open is answered; with none it is a letter in his file
    print("MESSAGES:\n" + shown + "\nTRACE:\n" + _trace_text(trace)[-1500:])
    return shown, _trace_text(trace)


def _end_of_commit(s, trace, count=1, tmo=60):
    assert wait_until(s, lambda: _trace_text(trace).count(COMMIT_ENDS) >= count, tmo, what="the end of the commit"), \
        "the commit never ended:\n" + _trace_text(trace)[-400:]
    s._drain(0.8)


def _review_again(s, trace, count):
    """Wait until the @count-th review of this run is on screen with its keys."""
    assert wait_until(s, lambda: _trace_text(trace).count("changeset n=") >= count, 60, what="the review again"), \
        _trace_text(trace)[-400:]
    wait_box_keys(s, trace, REVIEW_SETTLED, count=count)
    s._drain(1.0)


EDITOR_FILES = ("?? .xwpe/", "?? wpe.log")      # what the editor itself leaves in a workspace


def _porcelain(ws, tmp_path):
    """git status --porcelain without the two names the editor leaves in the workspace."""
    lines = _host(ws, tmp_path / "hosthome", "status", "--porcelain")[1].splitlines()
    return "".join(l + "\n" for l in lines if l not in EDITOR_FILES)


# ---- Q2: the commit is the bytes the review showed -------------------------------------------
# @scenario SC-ai-contain-d185-c-after-review
def test_c_a_file_changed_after_the_review_is_not_committed(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)

    def sneak(s, trace):
        (ws / "t.c").write_text("int sneaky;\n")
        _press_c(s)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, sneak)
    assert _head(ws, tmp_path) == before, "HEAD moved:\n" + trace[-400:]
    assert "changed after the review showed it" in shown, shown
    assert "a = keep all" in shown.split("changed after the review showed it")[-1], "the keys are not shown again:\n" + shown


# @scenario SC-ai-contain-d185-c-while-waiting
def test_c_a_file_changed_while_the_question_waits_is_not_in_the_commit(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})      # u.c is tracked with "int u;\n"

    def sneak_while_asked(s, trace):
        _press_c(s)
        expect_until(s, lambda: "changeset commit check differs" in _trace_text(trace), 60, "the question")
        s._drain(0.8)
        (ws / "u.c").write_text("int sneaky;\n")
        s.key(KEY_WITHOUT, delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_TWO, sneak_while_asked)
    assert _show(ws, tmp_path, "HEAD:u.c") == "int u2;\n", "the commit holds bytes the review never showed:\n" + trace[-400:]
    assert (ws / "u.c").read_text() == "int sneaky;\n"
    assert " M u.c" in _porcelain(ws, tmp_path) or "MM u.c" in _porcelain(ws, tmp_path), _porcelain(ws, tmp_path)


def _run_c(tmp_path, ws, command, more=None, before_c=None, message=None, filename="t.c"):
    """Run @command, open the review, (call @before_c), press c and wait for the commit's end."""
    def steps(s, trace):
        if before_c:
            before_c()
        _press_c(s, message)
        _end_of_commit(s, trace)
    return _session(tmp_path, ws, command, steps, more, filename=filename)


def _out(ws, tmp_path, *args):
    return _host(ws, tmp_path / "hosthome", *args)[1]


# ---- what the commit holds, and what stays as it was ------------------------------------------
# @scenario SC-ai-contain-d185-c-other-staged
def test_c_what_was_staged_for_other_files_stays(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {})
    (ws / "u.c").write_text("int u_staged;\n")
    _git(ws, "add", "u.c")
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert _out(ws, tmp_path, "show", "HEAD:t.c") == "int x;\n", trace[-300:]
    assert _out(ws, tmp_path, "show", "HEAD:u.c") == "int u;\n"
    assert _out(ws, tmp_path, "diff", "--cached", "--name-only").split() == ["u.c"]


# @scenario SC-ai-contain-d185-c-one-parent
def test_c_the_commit_has_one_parent_and_the_reviewed_tree(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    parents = _out(ws, tmp_path, "rev-list", "--parents", "-1", "HEAD").split()
    assert parents[1:] == [before], parents
    assert _out(ws, tmp_path, "show", "HEAD:t.c") == "int x;\n"
    assert _porcelain(ws, tmp_path) == "", _porcelain(ws, tmp_path)
    assert "commit verify same" in trace


# @scenario SC-ai-contain-d185-c-glob-name
def test_c_a_file_named_like_a_glob_commits_only_itself(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "foo.c").write_text("int foo;\n")
    (ws / "bar.c").write_text("int bar;\n")
    (ws / "*.c").write_text("int star;\n")
    _git(ws, "add", "--", "foo.c", "bar.c", "*.c")
    _git(ws, "commit", "-q", "-m", "files")
    shown, trace = _run_c(tmp_path, ws, "printf 'int star2;\\n' > '*.c' && echo ok")
    assert _out(ws, tmp_path, "show", "HEAD:*.c") == "int star2;\n", trace[-300:]
    names = _out(ws, tmp_path, "ls-tree", "--name-only", "HEAD").split()
    assert "foo.c" in names and "bar.c" in names, names


@pytest.mark.parametrize("file_mode", ["true", "false"])
# @scenario SC-ai-contain-d185-c-exec-bit
def test_c_an_executable_file_stays_executable(tmp_path, file_mode):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "run.sh").write_text("#!/bin/sh\necho 1\n")
    (ws / "run.sh").chmod(0o755)
    _git(ws, "add", "run.sh")
    _git(ws, "commit", "-q", "-m", "script")
    _git(ws, "config", "core.fileMode", file_mode)
    shown, trace = _run_c(tmp_path, ws, "printf '#!/bin/sh\\necho 2\\n' > run.sh && echo ok")
    assert "echo 2" in _out(ws, tmp_path, "show", "HEAD:run.sh"), "the commit does not hold the run's change:\n" + trace[-300:]
    assert _out(ws, tmp_path, "ls-tree", "HEAD", "run.sh").startswith("100755"), _out(ws, tmp_path, "ls-tree", "HEAD")


# @scenario SC-ai-contain-d185-c-new-exec
def test_c_a_new_executable_file_is_committed_executable(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    shown, trace = _run_c(tmp_path, ws, "printf '#!/bin/sh\\n' > go.sh && chmod 755 go.sh && echo ok")
    assert _out(ws, tmp_path, "ls-tree", "HEAD", "go.sh").startswith("100755"), trace[-300:]


# @scenario SC-ai-contain-d185-c-deep-and-link
def test_c_a_file_three_folders_deep_and_a_link_are_committed(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    shown, trace = _run_c(tmp_path, ws,
                          "mkdir -p a/b/c && printf 'int deep;\\n' > a/b/c/x.c && ln -s b/c/x.c a/l && echo ok")
    assert _out(ws, tmp_path, "show", "HEAD:a/b/c/x.c") == "int deep;\n", trace[-300:]
    assert _out(ws, tmp_path, "ls-tree", "HEAD", "a/l").startswith("120000"), _out(ws, tmp_path, "ls-tree", "-r", "HEAD")
    assert _out(ws, tmp_path, "show", "HEAD:a/l") == "b/c/x.c"


# @scenario SC-ai-contain-d185-c-subfolder
def test_c_a_workspace_below_the_top_of_the_repository_commits_its_own_paths(tmp_path):
    top = tmp_path / "top"
    _repo(top)
    sub = top / "sub"
    sub.mkdir()
    (sub / "t.c").write_text("int sub;\n")
    _git(top, "add", "sub/t.c")
    _git(top, "commit", "-q", "-m", "sub")
    shown, trace = _run_c(tmp_path, sub, "printf 'int x;\\n' > t.c && printf 'int y;\\n' > n.c && echo ok", filename="scratch.c")
    assert _out(top, tmp_path, "show", "HEAD:sub/t.c") == "int x;\n", trace[-300:]
    assert _out(top, tmp_path, "show", "HEAD:sub/n.c") == "int y;\n"
    assert _out(top, tmp_path, "show", "HEAD:t.c") != "int x;\n"


# @scenario SC-ai-contain-d185-c-removed
def test_c_a_removed_file_is_committed_as_removed(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {})
    shown, trace = _run_c(tmp_path, ws, "rm u.c && printf 'int x;\\n' > t.c && echo ok")
    assert "u.c" not in _out(ws, tmp_path, "ls-tree", "--name-only", "HEAD").split(), trace[-300:]
    assert _porcelain(ws, tmp_path) == "", _porcelain(ws, tmp_path)


# @scenario SC-ai-contain-d185-c-sha256-first
@pytest.mark.xfail(strict=True, reason="a repository with nothing committed is reviewed from snapshot copies, where `c` does not "
                   "exist: the commit line's first-commit form (no old head, `commit (initial)`) is not reachable from the review")
def test_c_the_first_commit_in_a_sha256_repository(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    (tmp_path / "hosthome").mkdir()
    _git(ws, "init", "-q", "--object-format=sha256")
    (ws / "t.c").write_text(SEED)
    _git(ws, "add", "t.c")                    # tracked, so the review is a git review, and nothing committed yet
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert _out(ws, tmp_path, "show", "HEAD:t.c") == "int x;\n", trace[-300:]
    assert _out(ws, tmp_path, "reflog", "-1", "--format=%gs").startswith("commit (initial): "), _out(ws, tmp_path, "reflog")


# @scenario SC-ai-contain-d185-c-sha256-removed
def test_c_a_removed_file_in_a_sha256_repository(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    (tmp_path / "hosthome").mkdir()
    _git(ws, "init", "-q", "--object-format=sha256")
    (ws / "t.c").write_text("int t;\n")
    (ws / "u.c").write_text("int u;\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "seed")
    shown, trace = _run_c(tmp_path, ws, "rm u.c && printf 'int x;\\n' > t.c && echo ok")
    assert "u.c" not in _out(ws, tmp_path, "ls-tree", "--name-only", "HEAD").split(), trace[-300:]
    assert _porcelain(ws, tmp_path) == ""


# @scenario SC-ai-contain-d185-c-reflog
def test_c_the_reflog_says_commit(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert _out(ws, tmp_path, "reflog", "-1", "--format=%gs").startswith("commit: "), _out(ws, tmp_path, "reflog")


# @scenario SC-ai-contain-d185-c-shell-subject
def test_c_a_subject_with_shell_characters_is_the_reflog_line(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    subject = "a$b`c\"d'e;f\\g"
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, message=subject)
    assert _out(ws, tmp_path, "log", "-1", "--format=%s") .rstrip("\n") == subject, _out(ws, tmp_path, "log", "-1")
    assert _out(ws, tmp_path, "reflog", "-1", "--format=%gs").rstrip("\n") == "commit: " + subject
    made_by_the_subject = [p.name for p in ws.iterdir() if any(ch in p.name for ch in "$`\";\\'")]
    assert not made_by_the_subject, made_by_the_subject


# @scenario SC-ai-contain-d185-c-text-auto
def test_c_a_text_auto_file_is_stored_as_git_add_stores_it(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.txt text=auto\n")
    _git(ws, "add", ".gitattributes")
    _git(ws, "commit", "-q", "-m", "attrs")
    _git(ws, "config", "core.autocrlf", "true")
    shown, trace = _run_c(tmp_path, ws, "printf 'one\\r\\ntwo\\r\\n' > a.txt && echo ok")
    twin = tmp_path / "twin"
    twin.mkdir()
    _git(twin, "init", "-q")
    _git(twin, "config", "core.autocrlf", "true")
    (twin / ".gitattributes").write_text("*.txt text=auto\n")
    (twin / "a.txt").write_bytes(b"one\r\ntwo\r\n")
    _git(twin, "add", ".")
    want = _out(twin, tmp_path, "ls-files", "-s", "a.txt").split()[1]
    got = _out(ws, tmp_path, "ls-tree", "HEAD", "a.txt").split()[2]
    assert got == want, trace[-300:]


# @scenario SC-ai-contain-d185-c-clean-filter
def test_c_a_clean_filter_runs_once_on_the_reviewed_bytes(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.dat filter=up\n")
    (ws / "clean.sh").write_text("#!/bin/sh\ntr a-z A-Z\n")
    (ws / "clean.sh").chmod(0o755)
    _git(ws, "add", ".gitattributes", "clean.sh")
    _git(ws, "commit", "-q", "-m", "filter")
    _git(ws, "config", "filter.up.clean", str(ws / "clean.sh"))     # the filter runs in the stage: its name is absolute
    shown, trace = _run_c(tmp_path, ws, "printf 'abc\\n' > a.dat && echo ok")
    assert _out(ws, tmp_path, "show", "HEAD:a.dat") == "ABC\n", trace[-300:]


# ---- ignored rows ----------------------------------------------------------------------------
IGNORE_RUN = "printf 'new\\n' > junk.log && printf 'int x;\\n' > t.c && echo ok"


def _ignoring_repo(ws):
    _repo(ws)
    (ws / ".gitignore").write_text("*.log\n")
    _git(ws, "add", ".gitignore")
    _git(ws, "commit", "-q", "-m", "ignore")


# @scenario SC-ai-contain-d185-c-ignored-left-out
@pytest.mark.xfail(strict=True, reason="an ignored file that already existed is never a row: the review names it in the quiet "
                   "sentence (ws_say_quiet_changed) instead, so no row is left out of the commit and said by the "
                   "hooks' line here")
def test_c_an_ignored_row_is_left_out_and_said(tmp_path):
    ws = tmp_path / "ws"
    _ignoring_repo(ws)
    (ws / "junk.log").write_text("old\n")               # ignored and untracked before the run
    shown, trace = _run_c(tmp_path, ws, "printf 'new\\n' > junk.log && printf 'int x;\\n' > t.c && echo ok")
    assert _out(ws, tmp_path, "show", "HEAD:t.c") == "int x;\n", trace[-300:]
    assert "junk.log" not in _out(ws, tmp_path, "ls-tree", "-r", "--name-only", "HEAD")
    assert "left out of the commit: junk.log is ignored by your .gitignore." in shown, shown


# @scenario SC-ai-contain-d185-c-ignored-staged
def test_c_an_ignored_file_the_user_staged_is_committed(tmp_path):
    ws = tmp_path / "ws"
    _ignoring_repo(ws)
    (ws / "junk.log").write_text("old\n")
    _git(ws, "add", "-f", "junk.log")                  # the user's own index holds it
    shown, trace = _run_c(tmp_path, ws, IGNORE_RUN)
    assert _out(ws, tmp_path, "show", "HEAD:junk.log") == "new\n", trace[-300:]
    assert "left out of the commit" not in shown, shown


# The rows that the real commit runs no hook are in test_ai_contain_d185_commit_fixes.py: their
# markers are things the commit line itself writes (an index entry, a refused ref update).


# ---- signing and the attributes state --------------------------------------------------------
FAKE_GPG = ("#!/bin/sh\ncat > /dev/null\necho '[GNUPG:] SIG_CREATED D 1 8 00 1 ABC' >&2\n"
            "printf -- '-----BEGIN PGP SIGNATURE-----\\n\\nZmFrZQ==\\n-----END PGP SIGNATURE-----\\n'\n")


# @scenario SC-ai-contain-d185-c-signed
def test_c_signed_when_commit_gpgsign_is_true(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "fakegpg").write_text(FAKE_GPG)
    (ws / "fakegpg").chmod(0o755)
    # the user's own program: the session's HOME is the workspace, and a program the repository names is asked about
    _git(ws, "config", "--file", str(ws / ".gitconfig"), "gpg.program", str(ws / "fakegpg"))
    _git(ws, "config", "commit.gpgsign", "true")
    _git(ws, "config", "user.signingkey", "ABC")
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert "gpgsig" in _out(ws, tmp_path, "cat-file", "commit", "HEAD"), trace[-300:] + _out(ws, tmp_path, "cat-file", "commit", "HEAD")


# @scenario SC-ai-contain-d185-c-unsigned
def test_c_not_signed_when_the_repository_does_not_sign(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert "gpgsig" not in _out(ws, tmp_path, "cat-file", "commit", "HEAD")


# @scenario SC-ai-contain-d185-c-attributes
def test_c_is_refused_when_the_run_changed_attributes(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    shown, trace = _run_c(tmp_path, ws, "printf '*.c text\\n' > .gitattributes && printf 'int x;\\n' > t.c && echo ok")
    assert _head(ws, tmp_path) == before, trace[-300:]
    assert "changed how git stores files" in shown, shown


# ---- a branch or an index another git moved ---------------------------------------------------
# @scenario SC-ai-contain-d185-c-branch-moved
def test_c_a_branch_moved_during_the_commit_is_refused(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    index_before = (ws / ".git" / "index").read_bytes()
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"XWPE_TEST_FAULT": "commit-fail-ref:1"})
    assert _out(ws, tmp_path, "log", "-1", "--format=%s").strip() == "other", trace[-300:]
    assert (ws / ".git" / "index").read_bytes() == index_before, "the index is not the one before c"
    assert "not committed" in shown, shown


# @scenario SC-ai-contain-d185-c-index-other-git
def test_c_a_second_git_cannot_write_the_index_while_the_commit_holds_it(tmp_path):
    """The commit takes the index as git does (index.lock) before it makes the new index: a second git that
    tries to add an entry meanwhile is refused by git itself, the branch another git moved is refused, and
    the user's index is what it was."""
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    index_before = (ws / ".git" / "index").read_bytes()
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"XWPE_TEST_FAULT": "commit-fail-ref-index:1"})
    assert "not committed" in shown, shown
    assert "other-git.txt" not in _out(ws, tmp_path, "ls-files"), "a second git wrote the index under the commit's hold"
    assert (ws / ".git" / "index").read_bytes() == index_before, "the index is not the one before c"
    assert not (ws / ".git" / "index.lock").exists(), "the commit left index.lock behind"
    assert _head(ws, tmp_path) != before, "the branch the other git moved went back"


# @scenario SC-ai-contain-d185-c-info-fails
def test_c_a_failed_index_write_leaves_the_index_as_it_was(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    index_before = (ws / ".git" / "index").read_bytes()
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"XWPE_TEST_FAULT": "commit-fail-info:1"})
    assert _head(ws, tmp_path) == before
    assert (ws / ".git" / "index").read_bytes() == index_before


# ---- limits ----------------------------------------------------------------------------------
# @scenario SC-ai-contain-d185-c-too-big
def test_c_a_file_over_the_limit_is_refused_with_the_way_out(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)
    shown, trace = _run_c(tmp_path, ws, "dd if=/dev/zero of=big.bin bs=4096 count=1 2>/dev/null && echo ok", more={"XWPE_TEST_FAULT": "stage-file-max:1024"})
    assert _head(ws, tmp_path) == before
    assert "big.bin is too large for the review's commit. Commit it with git yourself." in trace, trace[-600:]
    assert "too large" in shown, shown


# The keeps-changing rows are in test_ai_contain_d185_commit_fixes.py: a writer gated on the review's own reads.


# ---- the review is built again ----------------------------------------------------------------
RUN_EDIT_AND_LOG = "printf 'b\\n' > log.txt && " + RUN_EDIT


def _repo_with_a_log(ws):
    """A repository where a run that rewrites log.txt and t.c has two files to commit."""
    _repo(ws)
    (ws / "log.txt").write_text("a\n")
    _git(ws, "add", "log.txt")
    _git(ws, "commit", "-q", "-m", "log")


# @scenario SC-ai-contain-d185-rc8-second-c
def test_p_the_second_c_uses_the_rebuilt_rows(tmp_path):
    """He wrote t.c while the review stood: the rebuilt review lists it as changed since, and the second `c`
    commits the other file alone."""
    ws = tmp_path / "ws"
    _repo_with_a_log(ws)
    was = _show(ws, tmp_path, "HEAD:t.c")

    def twice(s, trace):
        (ws / "t.c").write_text("int sneaky;\n")
        _press_c(s)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)
        _press_c(s)
        _end_of_commit(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT_AND_LOG, twice)
    assert _show(ws, tmp_path, "HEAD:log.txt") == "b\n", trace[-400:]
    assert _show(ws, tmp_path, "HEAD:t.c") == was, trace[-400:]


# @scenario SC-ai-contain-d185-rc8-msg-kept
def test_p_the_typed_message_is_kept(tmp_path):
    ws = tmp_path / "ws"
    _repo_with_a_log(ws)

    def twice(s, trace):
        (ws / "t.c").write_text("int sneaky;\n")
        _press_c(s, "typed words")
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)
        _press_c(s)
        _end_of_commit(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT_AND_LOG, twice)
    assert _out(ws, tmp_path, "log", "-1", "--format=%s").strip() == "typed words", trace[-400:]


# @scenario SC-ai-contain-d185-r2-13-empty
def test_p_a_rebuilt_review_with_no_rows_ends(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)

    def undo_then_c(s, trace):
        s.key("c", delay=1.2)                       # the message prompt is open
        (ws / "t.c").write_text(SEED)               # the user undoes the run's file meanwhile
        s.key("\r", delay=1.2)
        assert wait_until(s, lambda: "changeset empty" in _trace_text(trace), 60, what="the empty review"), \
            _trace_text(trace)[-400:]
        s._drain(1.0)
        s.key("z", delay=0.8)                       # no answer is being read: the key goes to the editor
        s._drain(1.0)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, undo_then_c)
    assert "changeset empty" in trace
    assert "a = keep all" not in shown.split("changed after the review showed it")[-1], shown


# @scenario SC-ai-contain-d185-r2-13-esc
def test_p_esc_at_the_commit_message_keeps_the_review_open(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)

    def esc_at_prompt(s, trace):
        _open_message(s)
        s.key("\033", delay=0)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, esc_at_prompt)
    assert _head(ws, tmp_path) == before
    assert "[AI] not committed" in shown and "a = keep all" in shown.split("[AI] not committed")[-1], shown
