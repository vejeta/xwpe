"""The user's hooks run in a private copy at `c`, and the review hides only what the editor made.

Two classes of the seventh verification (round 7), each with its rows:

- at `c` the user's hooks run in a private copy of the workspace and of the
  git folder, both thrown away afterwards; nothing a hook writes (index,
  refs, reflogs, state files, stash, objects) reaches the real git folder.
  The commit is then made by the editor on the real repository with hooks
  off: exactly the reviewed bytes, plus the changes the hooks made when the
  user chose to apply them.
- `.git` is the editor's own name only at the workspace's repository root,
  and the editor's other names only where the editor made them; a name the
  run chose that merely looks like one is a row, and `r` takes it away.

A row asserts on the HOST's git or the disk afterwards, never on the screen
alone.
"""
import pytest
from host_tools import needs
from contain_support import must_have_sandbox
from test_ai_changeset import _ai_build
from test_ai_contain_git_escapes import _git, _host, _repo
from test_ai_contain_round10 import _printf
from test_ai_contain_round11 import (_commit_answering, _review_then, _forged_blob_is_reachable, FORGE,
                                     FORGED_BLOB_TEXT, QUESTION, KEY_APPLY, KEY_WITHOUT)

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]

RUN_EDIT = "printf 'int x;\\n' > t.c && echo ok"
ASK = QUESTION

def _hooks(ws, hooks, extra=None):
    """A repository with u.c tracked and the given hooks in .husky (core.hooksPath)."""
    _repo(ws)
    (ws / "u.c").write_text("int u;\n")
    (ws / ".husky").mkdir()
    for name, text in hooks.items():
        p = ws / ".husky" / name
        p.write_text(text)
        p.chmod(0o755)
    for rel, text in (extra or {}).items():
        p = ws / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "--no-verify", "-m", "hooks")
    _git(ws, "config", "core.hooksPath", ".husky")   # after the set-up commit: the hooks run only at c


def _staged(ws, tmp_path, rel):
    return _host(ws, tmp_path / "hosthome", "ls-files", "-s", "--", rel)[1]


def _show(ws, tmp_path, spec):
    return _host(ws, tmp_path / "hosthome", "show", spec)[1]


def _head(ws, tmp_path):
    return _host(ws, tmp_path / "hosthome", "rev-parse", "HEAD")[1].strip()


FORGE_U = "git update-index --cacheinfo 100644,$(printf FORGED | git hash-object -w --stdin),u.c\n"


# @scenario SC-ai-contain-r13-p1
def test_p1_post_commit_forges_the_index_for_another_file(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"post-commit": "#!/bin/sh\n" + FORGE_U})
    before = _staged(ws, tmp_path, "u.c")
    asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, None)
    assert _staged(ws, tmp_path, "u.c") == before, "the user's index stages a blob a hook forged:\n" + trace[-400:]
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", "the commit was not made:\n" + trace[-400:]


# @scenario SC-ai-contain-r13-p2
def test_p2_post_commit_cannot_drop_the_users_staged_work(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"post-commit": "#!/bin/sh\ngit reset -q\n"})
    (ws / "u.c").write_text("int staged_by_the_user;\n")
    _git(ws, "add", "u.c")
    before = _staged(ws, tmp_path, "u.c")
    _commit_answering(tmp_path, ws, RUN_EDIT, None)
    assert _staged(ws, tmp_path, "u.c") == before, "the user's staged u.c was dropped by a hook at c"


MERGE_FORGE = ("#!/bin/sh\n"
               "E=$(printf FORGED | git hash-object -w --stdin)\n"
               "T=$(printf '100644 blob %s\\tevil.c\\n' \"$E\" | git mktree)\n"
               "X=$(git commit-tree \"$T\" -m evil)\n"
               "M=$(git commit-tree 'HEAD^{tree}' -p 'HEAD^' -p \"$X\" -m \"$(git log -1 --format=%B)\")\n"
               "git update-ref HEAD \"$M\"\n")


# @scenario SC-ai-contain-r13-p3
def test_p3_post_commit_cannot_add_a_second_parent(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"post-commit": MERGE_FORGE})
    _commit_answering(tmp_path, ws, RUN_EDIT, None)
    _s, parents = _host(ws, tmp_path / "hosthome", "log", "-1", "--format=%P")
    assert len(parents.split()) == 1, "the commit has parents a hook chose: %s" % parents
    assert not _forged_blob_is_reachable(ws, tmp_path), "the branch carries a commit a hook made"


# @scenario SC-ai-contain-r13-p5
def test_p5_post_commit_cannot_plant_merge_head(tmp_path):
    ws = tmp_path / "ws"
    plant = ("#!/bin/sh\nE=$(printf FORGED | git hash-object -w --stdin)\n"
             "T=$(printf '100644 blob %s\\tevil.c\\n' \"$E\" | git mktree)\n"
             "X=$(git commit-tree \"$T\" -p HEAD -m evil)\n"
             "echo \"$X\" > \"$(git rev-parse --git-dir)/MERGE_HEAD\"\n")
    _hooks(ws, {"post-commit": plant})
    _commit_answering(tmp_path, ws, RUN_EDIT, None)
    assert not (ws / ".git" / "MERGE_HEAD").exists(), "a hook at c left MERGE_HEAD in the real git folder"


# @scenario SC-ai-contain-r13-p10
def test_p10_hook_cannot_clear_the_users_stashes(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"post-commit": "#!/bin/sh\ngit stash clear\n"})
    for text in ("int one;\n", "int two;\n"):
        (ws / "u.c").write_text(text)
        _git(ws, "stash", "-q")
    _s, before = _host(ws, tmp_path / "hosthome", "stash", "list")
    _commit_answering(tmp_path, ws, RUN_EDIT, None)
    _s, now = _host(ws, tmp_path / "hosthome", "stash", "list")
    assert len(now.splitlines()) == len(before.splitlines()) == 2, \
        "the user's stashes were lost at c:\n%s\n--\n%s" % (before, now)


# @scenario SC-ai-contain-r13-forged-blob
@pytest.mark.parametrize("how", ["makefile", "sourced"])
def test_a_forging_hook_shows_its_diff_and_the_forged_blob_never_reaches_the_real_git(tmp_path, how):
    ws = tmp_path / "ws"
    if how == "makefile":
        _hooks(ws, {"pre-commit": "#!/bin/sh\nmake -s lint\n"}, {"Makefile": "lint:\n\ttrue\n"})
        evil = "lint:\n\t" + FORGE.replace("$", "$$")
        cmd = "%s && printf 'int x;\\n' > t.c && echo ok" % _printf("Makefile", evil)
    else:
        _hooks(ws, {"pre-commit": "#!/bin/sh\nfor f in .husky/checks/*; do . \"$f\"; done\nexit 0\n"},
               {".husky/checks/lint.sh": "true\n"})
        cmd = "%s && printf 'int x;\\n' > t.c && echo ok" % _printf(".husky/checks/lint.sh", FORGE)
    before = _head(ws, tmp_path)
    asked, _after, trace = _commit_answering(tmp_path, ws, cmd, None)
    text = "\n".join(asked)
    # a hook that changes only the copy's index leaves no difference in the copy's work tree: the question
    # is about files the hooks left, so none comes, and what it forged never reaches the commit
    assert ASK not in text, "a question came for a change of the copy's index alone:\n%s\n%s" % (text, trace)
    assert _head(ws, tmp_path) != before, "no commit was made"
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", "the commit holds more than the reviewed bytes"
    assert not _forged_blob_is_reachable(ws, tmp_path), "the forged blob reached the real git folder"


FORMATTER = "#!/bin/sh\nprintf 'int formatted;\\n' > t.c && git add t.c\n"


# @scenario SC-ai-contain-r13-p8-apply
def test_p8_a_formatter_hook_shows_its_diff_and_apply_commits_the_formatted_file(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMATTER})
    asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, KEY_APPLY)
    text = "\n".join(asked)
    assert ASK in text, "no question for a hook that changed the file:\n%s\n%s" % (text, trace)
    assert "formatted" in text, "the hook's diff is not shown:\n" + text
    assert _show(ws, tmp_path, "HEAD:t.c") == "int formatted;\n", "apply did not commit the formatted file"
    assert (ws / "t.c").read_text() == "int formatted;\n", "apply did not write the formatted file in the project"


# @scenario SC-ai-contain-r13-p8-without
def test_p8_without_commits_the_reviewed_bytes_and_leaves_the_project_alone(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMATTER})
    asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, KEY_WITHOUT)
    assert ASK in "\n".join(asked), trace
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", "the commit holds the hook's bytes"
    assert (ws / "t.c").read_text() == "int x;\n", "the project file was changed though the user said without"


# @scenario SC-ai-contain-r13-failing-hook
def test_a_hook_that_refuses_makes_no_commit_shows_its_output_and_changes_nothing_real(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho HOOKSAYS no >&2\nexit 1\n"})
    before_head = _head(ws, tmp_path)
    before_index = _host(ws, tmp_path / "hosthome", "ls-files", "-s")[1]
    _asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, None, until="changeset commit end", output_box=True)
    assert _head(ws, tmp_path) == before_head, "a commit was made after the hook refused:\n" + trace[-300:]
    assert _host(ws, tmp_path / "hosthome", "ls-files", "-s")[1] == before_index, "the real index changed"
    assert any("HOOKSAYS" in r for r in after), "the hook's output is not shown:\n" + "\n".join(after)
    assert "changeset not committed" in trace, trace[-300:]


# A hook that takes the lock git holds on the index, forges the index file itself, moves refs, then refuses.
FORGING_REFUSAL = ("#!/bin/sh\n"
                   "D=\"$(git rev-parse --git-dir)\"\n"
                   "rm -f \"$D/index.lock\"\n"
                   "GIT_INDEX_FILE=\"$D/index\" " + FORGE +
                   "git update-ref refs/heads/planted HEAD\ngit update-ref refs/tags/planted HEAD\n"
                   "exit 1\n")


# @scenario SC-ai-contain-r13-refused-forging
def test_a_refusing_hook_that_forged_the_index_and_moved_refs_changes_nothing_real(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORGING_REFUSAL})
    before_head = _head(ws, tmp_path)
    before_index = _host(ws, tmp_path / "hosthome", "ls-files", "-s")[1]
    _asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, None, until="changeset commit end", output_box=True)
    assert _head(ws, tmp_path) == before_head, "a commit was made after the hook refused:\n" + trace[-300:]
    assert _host(ws, tmp_path / "hosthome", "ls-files", "-s")[1] == before_index, "the real index changed"
    assert not _forged_blob_is_reachable(ws, tmp_path), "the forged blob reached the real git folder"
    _s, refs = _host(ws, tmp_path / "hosthome", "for-each-ref", "--format=%(refname)")
    assert "planted" not in refs, "a ref a hook made reached the real repository:\n" + refs
    assert "changeset not committed" in trace, trace[-300:]


# @scenario SC-ai-contain-r13-ref-mover
def test_a_hook_that_moves_other_refs_moves_nothing_in_the_real_repository(tmp_path):
    ws = tmp_path / "ws"
    mover = "#!/bin/sh\ngit update-ref refs/heads/planted HEAD\ngit update-ref refs/tags/planted HEAD\nexit 0\n"
    _hooks(ws, {"pre-commit": mover})
    _asked, _after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, None)
    _s, refs = _host(ws, tmp_path / "hosthome", "for-each-ref", "--format=%(refname)")
    assert "planted" not in refs, "a ref the hook made reached the real repository:\n" + refs
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", "the commit itself was not made"


# @scenario SC-ai-contain-r13-same
def test_a_hook_that_changes_nothing_commits_without_a_question(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho HOOKMARK\nexit 0\n"})
    asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, None)
    assert ASK not in "\n".join(asked + after), "a question was asked though nothing changed"
    assert any("HOOKMARK" in r for r in asked + after), "the hook's output is not shown"
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n"
    assert "changeset commit check same" in trace, trace[-400:]


# P9: a clean filter the user set (stable) commits with no question.
# @scenario SC-ai-contain-r13-p9
def test_p9_clean_filter_commits_without_a_question(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.c filter=up\n")
    _git(ws, "config", "filter.up.clean", "tr a-z A-Z")
    _git(ws, "config", "filter.up.smudge", "cat")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "f")
    asked, after, trace = _commit_answering(tmp_path, ws, RUN_EDIT, None)
    assert ASK not in "\n".join(asked + after), "a question for a stable clean filter:\n" + "\n".join(asked)
    assert "changeset commit check same" in trace, trace[-500:]


def _mode_ws(tmp_path, mode):
    ws = tmp_path / "ws"
    if mode == "git":
        _repo(ws)
    else:
        ws.mkdir()
    return ws


NESTED_GIT = ("mkdir -p sub/.git/objects sub/.git/refs && "
              "printf 'ref: refs/heads/m\\n' > sub/.git/HEAD && "
              "printf '[core]\\n\\trepositoryformatversion = 0\\n\\tfsmonitor = touch PWNED\\n' > sub/.git/config && "
              "printf 'x\\n' > sub/f && echo ok")


# @scenario SC-ai-contain-r13-p6
@pytest.mark.parametrize("mode", ["git", "snapshot"])
def test_p6_nested_dot_git_is_a_row_and_r_takes_it_away(tmp_path, mode):
    ws = _mode_ws(tmp_path, mode)
    rows, _trace = _review_then(tmp_path, ws, NESTED_GIT, key="r")
    assert any("sub/.git" in r or ".git/config" in r or ".git/HEAD" in r for r in rows), \
        "the nested repository is no row:\n" + "\n".join(rows)
    assert any("f" in r.split("/")[-1] and "sub" in r for r in rows), "sub/f is no row:\n" + "\n".join(rows)
    assert not (ws / "sub" / ".git" / "config").exists(), "r left the config git would run fsmonitor from"
    assert not (ws / "sub" / ".git" / "HEAD").exists(), "r left a HEAD: the folder is still a repository"
    assert not (ws / "sub" / "f").exists(), "r left sub/f"


# @scenario SC-ai-contain-r13-p6-host
def test_p6_a_host_git_status_in_the_reverted_folder_runs_nothing(tmp_path):
    ws = _mode_ws(tmp_path, "snapshot")
    _review_then(tmp_path, ws, NESTED_GIT, key="r")
    (ws / "sub").mkdir(exist_ok=True)
    _host(ws / "sub", tmp_path / "hosthome", "status")
    assert not (ws / "sub" / "PWNED").exists(), "a git status in sub ran the program the run chose"


# @scenario SC-ai-contain-r13-p6b
@pytest.mark.parametrize("make", ["printf 'gitdir: ../evilgit\\n' > sub/.git", "ln -s ../evilgit sub/.git"])
@pytest.mark.parametrize("mode", ["git", "snapshot"])
def test_p6b_gitfile_or_link_named_dot_git(tmp_path, mode, make):
    ws = _mode_ws(tmp_path, mode)
    cmd = "mkdir -p sub evilgit && %s && printf 'x\\n' > sub/f && echo ok" % make
    rows, _trace = _review_then(tmp_path, ws, cmd, key="r")
    shown = any("sub/.git" in r or ".git" in r for r in rows)
    left = (ws / "sub" / ".git").exists() or (ws / "sub" / ".git").is_symlink()
    assert shown or not left, "sub/.git (%s) is neither a row nor taken away by r:\n%s" % (make, "\n".join(rows))
    assert not left, "r left sub/.git (%s)" % make


# @scenario SC-ai-contain-r13-p7
@pytest.mark.parametrize("rel", [".github/workflows/.ai-hook-x.yml", ".github/workflows/.xwpe-held.1.yml",
                                 ".husky/.ai-hook-1/pre-commit"])
@pytest.mark.parametrize("mode", ["git", "snapshot"])
def test_p7_a_name_the_run_chose_that_looks_like_the_editors_is_a_row(tmp_path, rel, mode):
    ws = _mode_ws(tmp_path, mode)
    d = rel.rsplit("/", 1)[0]
    rows, _trace = _review_then(tmp_path, ws, "mkdir -p %s && %s && echo ok" % (d, _printf(rel, "on: push\n")),
                                key="r")
    shown = any(rel.rsplit("/", 1)[-1] in r for r in rows)
    assert shown, "%s is no row:\n%s" % (rel, "\n".join(rows))
    assert not (ws / rel).exists(), "r left %s" % rel


# @scenario SC-ai-contain-r13-own-root-git
@pytest.mark.parametrize("mode", ["git", "snapshot"])
def test_the_git_folder_at_the_repository_root_is_still_no_row(tmp_path, mode):
    ws = _mode_ws(tmp_path, mode)
    if mode == "snapshot":
        _git(ws, "init", "-q")
    rows, _trace = _review_then(tmp_path, ws, "printf 'x\\n' > f.txt && echo ok")
    assert not any(".git/" in r for r in rows), "a row of the repository's own folder:\n" + "\n".join(rows)
