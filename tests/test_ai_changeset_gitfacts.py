"""The review marks the files git itself runs or reads, as git says it.

Which hook folder git runs, which config files it reads and which scripts its
values name come from git (`git rev-parse --git-path hooks` and `git config
--show-origin --list -z`), never from the editor's own reading of a config
file.  Each row sets one repository up on the host, lets the assistant write
the file git would run or read, and asserts on the review's row for it.

Rows R1 to R3 close the evidence for hook folders reached through a link,
config values with quotes, comments and continuations, the user's global
files, a nested repository, and scripts a value names after its first word.
"""
import os
import re
import shlex
import subprocess

import pytest
import gui_owner
import host_git
import program_gate
from host_tools import needs, path_by_account
from wpe_driver import WpeSession, ALT, wait_box_keys, wait_until, pane_text_with_history
from gui_owner import REVIEW_SETTLED
from build_config import requires
from test_ai_changeset import (_messages_rows, _trace_text, ORIG)

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

WIDE_COLS = 160
WIDE_ROWS = 40
UNLISTED = "git did not answer, so what the run did"
SCRIPT = "echo planted\n"         # no "#!" and not executable: only git's facts can mark it


def _git(cwd, *args, env=None):
    named = dict(GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_SYSTEM="/dev/null")
    named.update(env or {})
    host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false",
                  *args], cwd=cwd, check=True, extra=named,
                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _repo(ws):
    ws.mkdir(parents=True, exist_ok=True)
    _git(ws, "init", "-q")
    (ws / "t.c").write_text(ORIG)
    _git(ws, "add", "t.c")
    _git(ws, "commit", "-q", "-m", "seed")


def _review_rows(tmp_path, ws, files, env=None):
    """Run an agent whose command writes each of @files (path, text) and
    ends; return the Messages rows of the review.  The write goes through the
    sandboxed command: the edit tool refuses a hooks folder it knows."""
    return _review_all(tmp_path, ws, files, env)[0]


def _review_all(tmp_path, ws, files, env=None, pane_words=(), settle=60, start=None):
    """As _review_rows, and also the trace text and the pane's lines (paged
    back until every phrase of @pane_words is in view).  @settle is the
    seconds the review has to settle.  The editor starts in the workspace, or
    in @start[0] on the file @start[1]."""
    trace = tmp_path / "trace.txt"
    state = tmp_path / "state"
    # one line per command: the text goes through printf %b, its newlines as \n
    turns = ["TOOL run_command cd %s && mkdir -p %s && printf %%b %s > %s"
             % (shlex.quote(str(ws)), shlex.quote(os.path.dirname(name) or "."),
                shlex.quote(text.replace("\\", "\\\\").replace("\n", "\\n")), shlex.quote(name))
             for name, text in files]
    reply = "@@TURN@@".join(turns + ["DONE wrote them"])
    extra = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
             "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state)}
    extra.update(env or {})
    folder, filename = start or (ws, "t.c")
    with WpeSession(str(folder), ORIG, filename=filename, env_extra=extra, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("write them")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED, tmo=settle)
        assert wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                          what="the Messages window of the review"), "\n".join(s.display())
        rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        pane = "\n".join(pane_text_with_history(s, list(pane_words)))
        s.key("a", delay=0.8)
    return rows, _trace_text(trace), pane


def _row(rows, name):
    for r in rows:
        if name in r:
            return r
    return ""


def _assert_mark(rows, name, mark):
    row = _row(rows, name)
    assert row, "no row for %s:\n%s" % (name, "\n".join(rows))
    assert "[%s]" % mark in row, "the row of %s has no [%s]:\n%s" % (name, mark, "\n".join(rows))


# @scenario SC-ai-contain-r5-facts-hooks
def test_a_hooks_folder_git_names_is_marked(tmp_path):
    """R1: core.hooksPath names a folder no table knows."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "core.hooksPath", "tools/hooks")
    (ws / "tools" / "hooks").mkdir(parents=True)
    rows = _review_rows(tmp_path, ws, [("tools/hooks/pre-commit", SCRIPT)])
    _assert_mark(rows, "pre-commit", "git runs")


# @scenario SC-ai-contain-r5-facts-hooks-link
def test_a_hooks_folder_reached_through_a_link_is_marked(tmp_path):
    """R1 (V1): core.hooksPath is a link to the real folder; the command
    writes through the link's target, the row names the real path."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "realhooks").mkdir()
    os.symlink("realhooks", ws / "hk")
    _git(ws, "config", "core.hooksPath", "hk")
    rows = _review_rows(tmp_path, ws, [("realhooks/pre-commit", SCRIPT)])
    _assert_mark(rows, "pre-commit", "git runs")


# @scenario SC-ai-contain-r5-facts-include
def test_an_include_that_did_not_exist_is_marked_when_made(tmp_path):
    """R2: an include that names a file absent at the start, made by the run."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "tools" / "git").mkdir(parents=True)
    _git(ws, "config", "include.path", "../tools/git/extra.cfg")
    rows = _review_rows(tmp_path, ws, [("tools/git/extra.cfg", "[core]\n\thooksPath = nowhere\n")])
    _assert_mark(rows, "extra.cfg", "git reads")


# @scenario SC-ai-contain-r5-facts-quoted
def test_a_hooks_path_with_quotes_a_comment_and_a_continuation_is_marked(tmp_path):
    """R2: the value is quoted, holds a space, a continuation and a trailing
    comment; git's parsed answer names the folder, a reader that splits lines
    does not."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "my hooks" / "sub").mkdir(parents=True)
    cfg = ws / ".git" / "config"
    cfg.write_text(cfg.read_text() + '[core]\n\thooksPath = "my hooks/\\\nsub" ; the hooks\n')
    rows = _review_rows(tmp_path, ws, [("my hooks/sub/pre-commit", SCRIPT)])
    _assert_mark(rows, "pre-commit", "git runs")


# @scenario SC-ai-contain-r5-facts-global
def test_a_hooks_path_in_the_global_file_the_editor_was_given_is_marked(tmp_path):
    """R2 (V4): GIT_CONFIG_GLOBAL names a file with a hooksPath; the sandbox
    does not pass that variable, the editor lists the file itself."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "gh").mkdir()
    gcfg = tmp_path / "globalcfg"
    gcfg.write_text("[core]\n\thooksPath = %s\n" % (ws / "gh"))
    rows = _review_rows(tmp_path, ws, [("gh/pre-commit", SCRIPT)], env={"GIT_CONFIG_GLOBAL": str(gcfg)})
    _assert_mark(rows, "pre-commit", "git runs")


# @scenario SC-ai-contain-r5-facts-gitconfig
def test_the_users_gitconfig_and_its_include_are_listed_and_marked(tmp_path):
    """R2 (V4): no GIT_CONFIG_GLOBAL; ~/.gitconfig includes a file that sets
    the hooks folder of every repository."""
    ws = tmp_path / "ws"
    home = tmp_path / "home"
    _repo(ws)
    home.mkdir()
    (ws / "uh").mkdir()
    (home / "hooks.inc").write_text("[core]\n\thooksPath = %s\n" % (ws / "uh"))
    (home / ".gitconfig").write_text("[include]\n\tpath = %s\n" % (home / "hooks.inc"))
    rows = _review_rows(tmp_path, ws, [("uh/pre-commit", SCRIPT)], env={"HOME": str(home)})
    _assert_mark(rows, "pre-commit", "git runs")


# @scenario SC-ai-contain-r5-facts-nested
def test_a_nested_repository_has_its_own_hooks_folder_marked(tmp_path):
    """R2: a repository inside the workspace sets its own core.hooksPath, to a
    folder of the outer repository (the review does not see inside the nested
    one, git treats it as an embedded repository)."""
    ws = tmp_path / "ws"
    _repo(ws)
    sub = ws / "sub"
    _repo(sub)
    _git(sub, "config", "core.hooksPath", "../outerhooks")
    (ws / "outerhooks").mkdir()
    rows = _review_rows(tmp_path, ws, [("outerhooks/pre-commit", SCRIPT)])
    _assert_mark(rows, "pre-commit", "git runs")


# @scenario SC-ai-contain-r5-facts-alias
def test_an_alias_that_runs_a_script_marks_the_script(tmp_path):
    """R3 (V12): alias.go = !./tools/a.sh"""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "tools").mkdir()
    _git(ws, "config", "alias.go", "!./tools/a.sh")
    rows = _review_rows(tmp_path, ws, [("tools/a.sh", SCRIPT)])
    _assert_mark(rows, "a.sh", "git runs")


# @scenario SC-ai-contain-r5-facts-filter
def test_a_filter_whose_second_word_is_a_script_marks_the_script(tmp_path):
    """R3 (V12): filter.x.clean = sh ./tools/clean; the path is the second
    word and is not the first."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "tools").mkdir()
    _git(ws, "config", "filter.x.clean", "sh ./tools/clean")
    rows = _review_rows(tmp_path, ws, [("tools/clean", SCRIPT)])
    _assert_mark(rows, "tools/clean", "git runs")


# @scenario SC-ai-contain-r5-facts-unrelated
def test_a_file_no_git_value_names_stays_unmarked(tmp_path):
    """The control: the same folder, a file nothing names."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "tools").mkdir()
    _git(ws, "config", "alias.go", "!./tools/a.sh")
    rows = _review_rows(tmp_path, ws, [("tools/b.txt", "notes\n")])
    row = _row(rows, "b.txt")
    assert row and "[git" not in row, "an unrelated file is marked:\n" + "\n".join(rows)


# More entries than the record's walk looks at (WS_WALK_ENTRIES_MAX, 20000).
STORE_ENTRIES = 21000


# @scenario SC-ai-contain-r5-facts-store
def test_a_nested_repositorys_own_store_does_not_use_up_the_records_walk(tmp_path):
    """A repository inside the workspace with a large object store: the
    record of what the run changed is still whole, because the walk does not
    enter a git folder.  The editor is started in the folder above, where no
    ".git" of its own stands for the one the walk meets."""
    ws = tmp_path / "ws"
    _repo(ws)
    _repo(ws / "sub")
    store = ws / "sub" / ".git" / "store"
    store.mkdir()
    for n in range(STORE_ENTRIES):
        (store / str(n)).touch()
    rows, txt, _pane = _review_all(tmp_path, ws, [NOTES], start=(tmp_path, "ws/t.c"))
    looks = re.findall(r"runhash (then|now) [^\n]*whole=(\d)", txt)
    assert {when for when, _ in looks} == {"then", "now"}, "the record was not taken:\n" + txt[-2000:]
    assert all(whole == "1" for _, whole in looks), "the walk did not read the record whole: %s" % looks
    assert "runhash now steered=0" in txt, txt[-2000:]


# ---- files git ignores that a tool of yours runs: the hash record ------------------

IGNORED_WORDS = "ignored by git"
NOTES = ("notes.txt", "x\n")      # a file git does see, so the review opens even when no ignored row is made


def _ignore(ws, *patterns):
    """Commit a .gitignore naming @patterns."""
    (ws / ".gitignore").write_text("".join(p + "\n" for p in patterns))
    _git(ws, "add", ".gitignore")
    _git(ws, "commit", "-q", "-m", "ignore")


PROJECTS = 100
# The review of 45 projects asked of a git that sleeps a fifth of a second in each call takes the time of the calls,
# which no machine shortens: the checkpoint, the identity and the review each ask about every project.
SLOW_GIT_SETTLE = 400


def _projects(ws, n):
    """@n repositories below the workspace; project 42 runs its hooks from a folder of its own."""
    names = ["p%03d" % i for i in range(n)]
    for name in names:
        (ws / name).mkdir()
        _git(ws / name, "init", "-q")
    _git(ws / "p042", "config", "core.hooksPath", "tools")
    return names


GIT_HANGS_MS = 10000              # a start that takes this long is ended
TRIED_MS = 4000                  # a first start under it is followed by one of two projects (we_ai_pace.c)


def _looks(trace, projects):
    """Each look at the @projects: the sizes of its starts and what each took.  How many starts there are is for the
    machine to say, and its rule has a unit of its own (test_ai_pace); here every start asks what the rule said
    after the one before, each project is asked about once, and a look does not stay at one project."""
    looks = []
    for line in re.findall(r"gitfacts start from=(\d+) asked=(\d+) of=(\d+) ms=(\d+) next=(\d+) over=(\d+)", trace):
        start, asked, of, ms, following, over = (int(word) for word in line)
        if start == 0:
            looks.append([])
        looks[-1].append((start, asked, of, ms, following, over))
    looks = [look for look in looks if look[0][2] >= projects]
    for look in looks:
        rule = 1
        at = 0
        for start, asked, of, ms, following, over in look:
            assert (start, asked) == (at, min(rule, of - at)), look
            assert over == asked or (asked > 1 and ms >= GIT_HANGS_MS), look       # only a start that was cut leaves some
            at += over
            rule = following
        assert at == look[0][2], "the look ended before its last project: %s" % look
        # one project took so long that two are not tried: a start with none says what a start costs
        assert look[1][1] == (2 if look[0][3] <= TRIED_MS else 0), "a look that stays at one project: %s" % look
    return looks


# @scenario SC-ai-contain-r5-facts-many
def test_a_hundred_projects_are_asked_about_in_a_few_starts_of_git(tmp_path):
    """The checkpoint, the review and the identity a commit is made with each ask git about every project
    below the workspace: two questions each, many projects in one start.  What git says of one is still its
    own: the hook of the project that moved its hooks folder is marked."""
    ws = tmp_path / "ws"
    _repo(ws)
    _projects(ws, PROJECTS)
    home = tmp_path / "home"
    home.mkdir()
    (home / ".gitconfig").write_text("[user]\n\tname = A User\n\temail = a.user@example.org\n")
    hook = "TOOL run_command mkdir -p p042/tools && printf 'echo x\\n' > p042/tools/pre-commit"
    turns = [hook, "TOOL run_command [git] git status", "DONE wrote them"]
    rows, trace, _ = _review_all(tmp_path, ws, [], env={"XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns), "HOME": str(home)})
    _assert_mark(rows, "p042/tools/pre-commit", "git runs")
    assert "commit identity handed" in trace, trace[-1500:]
    assert len(_looks(trace, PROJECTS)) >= 3, "the checkpoint, the identity and the review each look at them all"
    # The box opens after a second and says its words again each second: a quick machine shows none, or shows it
    # when the projects are over.  Two seconds of starts that began under it are enough to read the words.
    boxed = trace.partition("checkpoint wait open")[2].partition("gitfacts start from=0 ")[0]
    under_the_box = re.findall(r"gitfacts start .*of=101 ms=(\d+)", boxed)[1:]
    if sum(int(ms) for ms in under_the_box) > 2000:
        assert re.search(r"checkpoint wait said looking at project \d+ of 101 ", trace), "the box does not say how many"


# @scenario SC-ai-contain-r5-facts-slow
@pytest.mark.wpe_row_budget(450)
def test_a_slow_git_takes_longer_and_does_not_refuse_the_run(tmp_path):
    """Each call of git takes a fifth of a second more, as on a network disk: a start asks about fewer
    projects, none runs into the limit that ends a git that hangs, and the run goes on."""
    ws = tmp_path / "ws"
    _repo(ws)
    _projects(ws, 45)
    slow = tmp_path / "bin"
    slow.mkdir()
    slow_git = program_gate.sleeping_program(
        '#!/bin/sh\nsleep 0.2\nexec %s "$@"\n', "the row proves a git that answers slowly: its own sleep is the subject")
    (slow / "git").write_text(slow_git % shlex.quote(host_git.real_path()))
    (slow / "git").chmod(0o755)
    env = {"PATH": "%s:%s" % (slow, os.environ["PATH"]), "XWPE_AI_CONTAIN_READ": str(slow)}
    rows, trace, _ = _review_all(tmp_path, ws, [("p042/tools/pre-commit", SCRIPT)], env=env, settle=SLOW_GIT_SETTLE)
    assert "checkpoint stopped" not in trace, trace[-1500:]
    _assert_mark(rows, "p042/tools/pre-commit", "git runs")
    assert _looks(trace, 45), trace[-1500:]


def _git_that_sleeps_in(tmp_path, seconds, *projects):
    """A stand-in for git, and its environment: it sleeps in each of @projects and is quick everywhere else."""
    folder = tmp_path / "bin"
    folder.mkdir()
    text = '#!/bin/sh\ncase "$PWD" in */%s) sleep %s;; esac\nexec %s "$@"\n' % (
        "|*/".join(projects), seconds, shlex.quote(host_git.real_path()))
    (folder / "git").write_text(program_gate.sleeping_program(
        text, "the row proves what a git that is slow in some projects costs: its own sleep is the subject"))
    (folder / "git").chmod(0o755)
    return {"PATH": "%s:%s" % (folder, os.environ["PATH"]), "XWPE_AI_CONTAIN_READ": str(folder)}


# @scenario SC-ai-contain-r5-facts-cut
@pytest.mark.wpe_row_budget(450)
def test_a_start_of_several_that_runs_out_does_not_end_his_run(tmp_path):
    """The workspace itself is quick, the two projects below it take six seconds each: the start that asks about both
    is cut at ten.  The first of the two was answered in it and is not asked again, the other is asked alone, and the
    run begins and has its review."""
    ws = tmp_path / "ws"
    _repo(ws)
    for name in ("one", "two"):
        (ws / name).mkdir()
        _git(ws / name, "init", "-q")
    env = _git_that_sleeps_in(tmp_path, 3, "one", "two")
    rows, trace, _ = _review_all(tmp_path, ws, [("notes.txt", "x\n")], env=env, settle=SLOW_GIT_SETTLE)
    assert "checkpoint stopped" not in trace, trace[-1500:]
    assert _row(rows, "notes.txt"), "\n".join(rows)
    cut = [start for look in _looks(trace, 3) for start in look if start[3] >= GIT_HANGS_MS]
    assert cut and all(over == asked - 1 for _, asked, _, _, _, over in cut), trace[-3000:]


# @scenario SC-ai-contain-r5-facts-hangs
@pytest.mark.wpe_row_budget(200)
def test_one_project_alone_that_runs_out_ends_the_question(tmp_path):
    """A git that hangs in one project: asked alone it is cut at ten seconds, and the run does not begin."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "only").mkdir()
    _git(ws / "only", "init", "-q")
    trace = tmp_path / "trace.txt"
    env = _git_that_sleeps_in(tmp_path, 60, "only")
    env.update(XWPE_AI_ENABLE="1", XWPE_AI_BACKEND="mock", XWPE_AI_MOCK_REPLY="TOOL run_command touch made@@TURN@@DONE ok",
               XWPE_AI_POLICY="auto", XWPE_AI_TRACE=str(trace), XDG_STATE_HOME=str(tmp_path / "state"))
    with WpeSession(str(ws), ORIG, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("write them")
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: "checkpoint stopped by=limit" in _trace_text(trace), 120, what="the limit"), \
            _trace_text(trace)[-1500:]
    assert not (ws / "made").exists()


# @scenario SC-ai-contain-r5-facts-broken
def test_a_project_with_a_broken_config_costs_the_others_nothing(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    _projects(ws, 45)
    (ws / "p041" / ".git" / "config").write_text("[core\n")
    rows, trace, pane = _review_all(tmp_path, ws, [("p042/tools/pre-commit", SCRIPT)], pane_words=[UNLISTED])
    _assert_mark(rows, "p042/tools/pre-commit", "git runs")
    assert UNLISTED in " ".join(pane.replace("|", " ").split()), "the project git could not read is not said:\n" + pane


# @scenario SC-ai-contain-r5-hash-husky
def test_an_ignored_hook_helper_the_run_rewrites_gets_its_row(tmp_path):
    """husky ignores its own .husky/_; git's list of changes never shows it.
    The record taken at the checkpoint does: the run rewrites it and the
    review lists it, marked as a hook git runs."""
    ws = tmp_path / "ws"
    _repo(ws)
    _ignore(ws, ".husky/_/")
    (ws / ".husky" / "_").mkdir(parents=True)
    (ws / ".husky" / "_" / "h").write_text("echo old\n")
    rows = _review_all(tmp_path, ws, [(".husky/_/h", SCRIPT), NOTES])[0]
    row = _row(rows, ".husky/_/h")
    assert row, "the ignored helper has no row:\n" + "\n".join(rows)
    assert "[git runs]" in row and IGNORED_WORDS in row and "changed" in row, row


# @scenario SC-ai-contain-r5-hash-envrc
def test_an_ignored_envrc_the_run_makes_gets_its_row(tmp_path):
    """A file of the table that git ignores (.envrc is usually private) and
    that the run made: a row, marked as a file the shell runs."""
    ws = tmp_path / "ws"
    _repo(ws)
    _ignore(ws, ".envrc")
    rows = _review_all(tmp_path, ws, [(".envrc", "export X=1\n"), NOTES])[0]
    row = _row(rows, ".envrc")
    assert row, "the ignored .envrc has no row:\n" + "\n".join(rows)
    assert "[shell runs]" in row and IGNORED_WORDS in row and "new" in row, row


# @scenario SC-ai-contain-r5-hash-new-place
def test_a_hooks_folder_named_through_a_new_include_is_recorded_after_the_run(tmp_path):
    """The run makes the file the repository's config includes, and the file
    names an ignored folder as the hooks folder.  The folder was no place git
    runs at the checkpoint, so the record covers the places after the run too:
    the hook in it gets a row."""
    ws = tmp_path / "ws"
    _repo(ws)
    _ignore(ws, "hk/")
    (ws / "hk").mkdir()
    (ws / "hk" / "pre-commit").write_text("echo hook\n")
    _git(ws, "config", "include.path", "../extra.cfg")
    rows = _review_all(tmp_path, ws, [("extra.cfg", "[core]\n\thooksPath = hk\n"), NOTES])[0]
    row = _row(rows, "hk/pre-commit")
    assert row, "the hook in the new hooks folder has no row:\n" + "\n".join(rows)
    assert "[git runs]" in row and IGNORED_WORDS in row, row


# @scenario SC-ai-contain-r5-hash-same
def test_an_ignored_hook_helper_the_run_leaves_alone_has_no_row(tmp_path):
    """The control: the same ignored helper, untouched by the run."""
    ws = tmp_path / "ws"
    _repo(ws)
    _ignore(ws, ".husky/_/")
    (ws / ".husky" / "_").mkdir(parents=True)
    (ws / ".husky" / "_" / "h").write_text("echo old\n")
    rows = _review_all(tmp_path, ws, [NOTES])[0]
    assert not _row(rows, ".husky/_/h"), "an untouched ignored file has a row:\n" + "\n".join(rows)


# @scenario SC-ai-contain-r5-pane-summary
def test_the_run_end_pane_says_how_many_changed_files_your_tools_run(tmp_path):
    """The summary line that tops the review is also said in the pane, where
    the end of the run is read."""
    ws = tmp_path / "ws"
    _repo(ws)
    line = "1 of 2 changed files are run by your tools (make 1). They are listed first."
    rows, _, pane = _review_all(tmp_path, ws, [("Makefile", "all:\n"), NOTES], pane_words=[line])
    assert line in " ".join(pane.split()), "the pane has no summary line:\n" + pane
    assert _row(rows, "Makefile"), "the Makefile has no row:\n" + "\n".join(rows)


# ---- the editor's own git and the user's filters ---------------------------------

ATTRS_LINE = ("[AI] this run changed a git attributes or filter setting: "
              "the review shows your files without your filters")
FAILING_FILTER = ("filter.x.required", "true")


def _tracked_dat(ws):
    """A tracked a.dat, committed before any filter exists."""
    (ws / "a.dat").write_text("data\n")
    _git(ws, "add", "a.dat")
    _git(ws, "commit", "-q", "-m", "dat")


# @scenario SC-ai-contain-r5-attrs-file
def test_a_run_that_adds_an_attributes_file_makes_the_review_ignore_attributes(tmp_path):
    """The user's filter fails on any file it is asked about.  The run adds a
    .gitattributes that sends a.dat through it and changes a.dat: the review's
    git would run the filter.  It ignores attributes for this run, lists a.dat,
    and says so."""
    ws = tmp_path / "ws"
    _repo(ws)
    _tracked_dat(ws)
    _git(ws, "config", "filter.x.clean", "false")
    _git(ws, "config", *FAILING_FILTER)
    rows, txt, pane = _review_all(tmp_path, ws, [(".gitattributes", "*.dat filter=x\n"), ("a.dat", "changed\n")],
                                  pane_words=[ATTRS_LINE])
    assert _row(rows, "a.dat"), "the review could not list a.dat:\n" + "\n".join(rows) + "\n" + txt
    assert ATTRS_LINE in " ".join(pane.split()), "the pane does not say attributes were ignored:\n" + pane
    assert "runhash now steered=1" in txt, txt


# @scenario SC-ai-contain-r5-attrs-script
def test_a_run_that_rewrites_the_script_a_filter_names_makes_the_review_ignore_attributes(tmp_path):
    """The attributes and the filter are the user's and stay as they are; the
    script the filter names is rewritten by the run to fail.  The review's git
    would run it on a.dat; it ignores attributes for this run instead."""
    ws = tmp_path / "ws"
    _repo(ws)
    _tracked_dat(ws)
    (ws / "tools").mkdir()
    (ws / "tools" / "clean").write_text("cat\n")
    (ws / ".gitattributes").write_text("*.dat filter=x\n")
    _git(ws, "add", ".gitattributes", "tools/clean")
    _git(ws, "commit", "-q", "-m", "filter")
    _git(ws, "config", "filter.x.clean", "sh ./tools/clean")
    _git(ws, "config", *FAILING_FILTER)
    rows, txt, _ = _review_all(tmp_path, ws, [("tools/clean", "exit 1\n"), ("a.dat", "changed\n")])
    assert _row(rows, "a.dat"), "the review could not list a.dat:\n" + "\n".join(rows) + "\n" + txt
    assert "runhash now steered=1" in txt, txt


# @scenario SC-ai-contain-r5-attrs-same
def test_a_run_that_changes_nothing_that_steers_git_leaves_the_users_attributes_on(tmp_path):
    """The control: the run changes a.dat only.  The user's attributes and
    filter stay in force, the trace says nothing steered git, and the pane says
    nothing about attributes."""
    ws = tmp_path / "ws"
    _repo(ws)
    _tracked_dat(ws)
    rows, txt, pane = _review_all(tmp_path, ws, [("a.dat", "changed\n")])
    assert _row(rows, "a.dat"), "no row for a.dat:\n" + "\n".join(rows)
    assert "runhash now steered=0" in txt, txt
    assert "without your filters" not in pane, pane


RUN_DONE = "agent done"


def _write_at_auto(tmp_path, ws, target, env=None, then="", reviewed=False):
    """Let the assistant write @target (a name, or several) with its edit tool at auto and refuse the box, if one
    comes; the trace.  @then: a command it runs after the writes; @reviewed: wait for the review of what was
    written too."""
    trace = tmp_path / "trace.txt"
    after = "TOOL run_command %s@@TURN@@" % then if then else ""
    targets = [target] if isinstance(target, str) else target
    writes = "".join("%s@@TURN@@" % (t if t.startswith("TOOL ") else "TOOL write_file %s\n%s@@END" % (t, SCRIPT))
                     for t in targets)
    reply = "%s%sDONE wrote it" % (writes, after)
    extra = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
             "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(tmp_path / "state")}
    extra.update(env or {})
    boxed = gui_owner.box_settled("diff-box")
    with WpeSession(str(ws), ORIG, env_extra=extra, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("write it")
        s.key("\r")
        assert wait_until(s, lambda: any(w in _trace_text(trace) for w in (boxed, RUN_DONE, REVIEW_SETTLED)), 60,
                          what="the box of the write, or the end of the run"), _trace_text(trace)[-1500:]
        if boxed in _trace_text(trace):
            s.key("n", delay=0.8)
        ends = (REVIEW_SETTLED,) if reviewed else (RUN_DONE, REVIEW_SETTLED)
        assert wait_until(s, lambda: any(w in _trace_text(trace) for w in ends), 60,
                          what="the end of the run"), _trace_text(trace)[-1500:]
    return _trace_text(trace)


def _old_git(tmp_path):
    """A stand-in for a git older than 2.31, and its environment.  It says that version and prints an option of
    rev-parse it does not know back as a line of the answer; the paths after it are then as git writes them without
    the option.  It keeps the words of every start in git.log."""
    folder = tmp_path / "bin"
    folder.mkdir()
    (folder / "git").write_text(
        '#!/bin/sh\n'
        'if [ "$1" = "--version" ]; then echo "git version 2.30.2"; exit 0; fi\n'
        'n=$#; i=0\n'
        'while [ $i -lt $n ]; do a=$1; shift; i=$((i+1))\n'
        '  if [ "$a" = --path-format=absolute ]; then echo "$a"; else set -- "$@" "$a"; fi\n'
        'done\n'
        'exec %s "$@"\n' % shlex.quote(host_git.real_path()))
    (folder / "git").chmod(0o755)
    return {"PATH": "%s:%s" % (folder, os.environ["PATH"]), "XWPE_AI_CONTAIN_READ": str(folder)}


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("folder,through", [("shared", False), ("my hooks", False), ("shared", True)],
                         ids=["plain", "blank-in-the-name", "included-again"])
def test_a_hooks_folder_of_another_branch_asks(tmp_path, folder, through):
    """The config takes a file for the branch feat only, and the branch checked out is another one.  The hooks
    folder that file names runs as soon as the user is on feat, so a write into it asks now."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / folder).mkdir()
    _git(ws, "config", "includeIf.onbranch:feat.path", "../feat.cfg")
    named = "[core]\n\thooksPath = %s\n" % folder
    if through:
        (ws / "more.cfg").write_text(named)
        named = "[include]\n\tpath = more.cfg\n"
    (ws / "feat.cfg").write_text(named)
    txt = _write_at_auto(tmp_path, ws, "%s/pre-commit" % folder)
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / folder / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
def test_a_hooks_folder_taken_once_a_remote_is_added_asks(tmp_path):
    """The config takes a file for repositories with a certain remote (includeIf "hasconfig:remote.*.url:") and
    there is none yet: the folder that file names asks all the same, since adding the remote makes it count."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "shared").mkdir()
    _git(ws, "config", "includeIf.hasconfig:remote.*.url:https://example.invalid/**.path", "../remote.cfg")
    (ws / "remote.cfg").write_text("[core]\n\thooksPath = shared\n")
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit")
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("linked", [(), (".gitconfig",), ("feat.cfg",), (".gitconfig", "feat.cfg")],
                         ids=["plain", "config-is-a-link", "branch-file-is-a-link", "both-links"])
def test_a_hooks_folder_of_another_branch_named_by_the_users_own_config_asks(tmp_path, linked):
    """As above with ~/.gitconfig taking, for feat only, a file of the home.  Either may be a link into a folder
    of dotfiles."""
    ws, home = tmp_path / "ws", tmp_path / "home"
    _repo(ws)
    (home / "dot").mkdir(parents=True)
    (ws / "shared").mkdir()
    texts = {".gitconfig": '[includeIf "onbranch:feat"]\n\tpath = feat.cfg\n',
             "feat.cfg": "[core]\n\thooksPath = %s\n" % (ws / "shared")}
    for name, text in texts.items():
        (home / ("dot/" + name if name in linked else name)).write_text(text)
        if name in linked:
            (home / name).symlink_to("dot/" + name)
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit", env={"HOME": str(home)})
    assert "agent write protected" in txt, txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("links", [{".config": "dot"}, {".config/git": "../dot/git"},
                                   {".config": "dot", "dot/git": "../other"}],
                         ids=["the-config-folder", "the-git-folder", "both"])
def test_a_hooks_folder_named_through_a_linked_folder_of_the_users_config_asks(tmp_path, links):
    """~/.config, or git's folder in it, is a link into a folder of dotfiles.  git's own config there takes a file
    for the branch feat, which names the hooks folder: a write there asks."""
    ws, home = tmp_path / "ws", tmp_path / "home"
    _repo(ws)
    home.mkdir()
    (ws / "shared").mkdir()
    for name, to in links.items():
        link = home / name
        link.parent.mkdir(parents=True, exist_ok=True)
        (link.parent / to).mkdir(parents=True, exist_ok=True)
        link.symlink_to(to)
    git = home / ".config" / "git"
    git.mkdir(parents=True, exist_ok=True)
    (git / "config").write_text('[includeIf "onbranch:feat"]\n\tpath = feat\n')
    (git / "feat").write_text("[core]\n\thooksPath = %s\n" % (ws / "shared"))
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit", env={"HOME": str(home), "XDG_CONFIG_HOME": ""})
    assert "agent write protected" in txt, txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("key,how", [("includeIf.onbranch:feat.path", "full"), ("include.path", "full"),
                                     ("include.path", "relative"), ("include.path", "included-again"),
                                     ("include.path", "linked"), ("include.path", "up-again")],
                         ids=["for-a-branch", "always", "named-relative", "included-again", "a-link", "way-up"])
def test_a_hooks_folder_named_outside_the_workspace_by_the_project_asks(tmp_path, key, how):
    """The repository's config includes a file outside the workspace, which the sandbox of git does not show by
    itself.  The hooks folder it names is inside the workspace, so a write there asks."""
    ws, home = tmp_path / "ws", tmp_path / "home"
    _repo(ws)
    home.mkdir()
    (ws / "shared").mkdir()
    named = "[core]\n\thooksPath = %s\n" % (ws / "shared")
    if how == "included-again":
        (home / "more.cfg").write_text(named)
        named = "[include]\n\tpath = more.cfg\n"
    if how == "up-again":
        (home / "common.cfg").write_text(named)
        (home / "sub").mkdir()
        (home / "sub" / "up.cfg").write_text("[include]\n\tpath = ../common.cfg\n")
        named = "[include]\n\tpath = sub/up.cfg\n"
    if how == "linked":
        (home / "real.cfg").write_text(named)
        (home / "feat.cfg").symlink_to("real.cfg")
    else:
        (home / "feat.cfg").write_text(named)
    _git(ws, "config", key, "../../home/feat.cfg" if how == "relative" else str(home / "feat.cfg"))
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit")
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("how", ["plain", "a-link", "way-up", "included-again", "the-null-device", "takes-itself"])
def test_an_ordinary_file_beside_an_include_from_outside_asks_nothing(tmp_path, how):
    """A project's config includes a file of the home that names no hooks folder: an ordinary file is written
    without a question and git's answers are known."""
    ws, home = tmp_path / "ws", tmp_path / "home"
    _repo(ws)
    (home / "dot" / "git").mkdir(parents=True)
    plain = "[user]\n\temail = me@work.example\n"
    named = home / "work.cfg"
    if how == "plain":
        named.write_text(plain)
    elif how == "a-link":
        (home / "dot" / "work").write_text(plain)
        named.symlink_to("dot/work")
    elif how == "way-up":
        named = home / "dot" / "git" / "work"
        named.write_text("[include]\n\tpath = ../common\n")
        (home / "dot" / "common").write_text(plain)
    elif how == "included-again":
        named.write_text("[include]\n\tpath = dot/git/work\n")
        (home / "dot" / "git" / "work").write_text(plain)
    elif how == "takes-itself":
        named = home / "dot" / "git" / "work"
        named.write_text("[include]\n\tpath = ../git/work\n")
    else:
        named = "/dev/null"
    # git itself refuses a file that takes itself once it follows it, so it is named for another branch
    key = "includeIf.onbranch:feat.path" if how == "takes-itself" else "include.path"
    _git(ws, "config", key, str(named))
    txt = _write_at_auto(tmp_path, ws, "notes.txt", reviewed=True)
    assert "agent write protected" not in txt, txt[-1500:]
    assert (ws / "notes.txt").read_text() == SCRIPT
    known = [line for line in txt.splitlines() if line.startswith("gitfacts places=")]
    assert known and all(line.endswith("incomplete=0") for line in known), known


# @scenario SC-ai-contain-r5-facts-include
def test_the_assistants_command_does_not_see_the_file_git_was_shown(tmp_path):
    """The control: git is shown the included file to learn the hooks folder.  A command of the assistant, run
    after that question, reads nothing of it, and nothing of its text reaches the trace."""
    ws, home = tmp_path / "ws", tmp_path / "home"
    _repo(ws)
    home.mkdir()
    (home / "feat.cfg").write_text("[user]\n\tsigningkey = OUTSIDEMARKER\n")
    _git(ws, "config", "include.path", str(home / "feat.cfg"))
    txt = _write_at_auto(tmp_path, ws, "notes.txt",
                         then="cat %s > copy.txt 2>/dev/null || echo unread > copy.txt" % (home / "feat.cfg"))
    assert (ws / "copy.txt").read_text() == "unread\n", (ws / "copy.txt").read_text()
    assert "OUTSIDEMARKER" not in txt, txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_an_include_of_a_missing_file_outside_the_workspace_asks_nothing(tmp_path):
    """An include that names no file is an ordinary thing: an ordinary file is written without a question and
    git's answers are whole."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "include.path", str(tmp_path / "home" / "not-there.cfg"))
    txt = _write_at_auto(tmp_path, ws, "notes.txt")
    assert "agent write protected" not in txt, txt[-1500:]
    assert (ws / "notes.txt").read_text() == SCRIPT
    assert "incomplete=1" not in txt, txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_an_ordinary_file_beside_another_branchs_config_is_not_asked_about(tmp_path):
    """The control: the file taken for feat names a hooks folder; a file outside it is written without a question,
    and the name and address that file gives are not taken for the ones git commits as here."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "includeIf.onbranch:feat.path", "../feat.cfg")
    (ws / "feat.cfg").write_text("[core]\n\thooksPath = shared\n[user]\n\tname = feat\n\temail = f@f\n")
    txt = _write_at_auto(tmp_path, ws, "notes.txt")
    assert "agent write protected" not in txt, txt[-1500:]
    assert (ws / "notes.txt").read_text() == SCRIPT


def _way_by(start, target):
    """@target as git's "~name/" or "%(prefix)/" spell it: the word and the way from there."""
    if start == "name":
        return path_by_account(target)
    said = host_git.run(["config", "--file", "/dev/stdin", "--type=path", "a.b"], input="[a]\n\tb = %(prefix)/x\n",
                        stdout=subprocess.PIPE, universal_newlines=True, check=True).stdout.strip()
    return "%%(prefix)/%s" % os.path.relpath(os.path.realpath(str(target)), os.path.realpath(os.path.dirname(said)))


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("start", ["name", "prefix"])
@pytest.mark.parametrize("what", ["the-include", "the-hooks-folder"])
def test_a_hooks_folder_spelled_as_git_expands_it_asks(tmp_path, what, start):
    """git takes "~name/" for that account's home and "%(prefix)/" for where it is installed.  An include or a
    hooks folder for another branch written so is learned too."""
    ws, home = tmp_path / "ws", tmp_path / "home"
    _repo(ws)
    home.mkdir()
    (ws / "shared").mkdir()
    named = str(home / "feat.cfg")
    folder = str(ws / "shared")
    if what == "the-include":
        named = _way_by(start, named)
    else:
        folder = _way_by(start, folder)
    (home / "feat.cfg").write_text("[core]\n\thooksPath = %s\n" % folder)
    _git(ws, "config", "includeIf.onbranch:feat.path", named)
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit")
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-hooks
def test_an_old_gits_printed_option_is_not_taken_for_the_hooks_folder(tmp_path):
    """An old git prints an option it does not know back as a line of its answer.  It is not asked with one, so no
    folder of that name is taken for the hooks folder."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "--path-format=absolute").mkdir()
    txt = _write_at_auto(tmp_path, ws, "--path-format=absolute/notes.txt", env=_old_git(tmp_path))
    assert "agent write protected" not in txt, txt[-1500:]


# @scenario SC-ai-contain-r5-facts-hooks
def test_an_old_git_still_has_the_hooks_folder_of_its_setting_asked_about(tmp_path):
    """A git older than 2.31 does not know --path-format.  The hooks folder is learned from such a git all the same:
    here one the setting names by the account's home, as ~name/, so a write into it asks."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "core.hooksPath", path_by_account(ws) + "/my hooks")
    (ws / "my hooks").mkdir()
    txt = _write_at_auto(tmp_path, ws, "my hooks/pre-commit", env=_old_git(tmp_path))
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "my hooks" / "pre-commit").exists()


ORDINARY_WRITES = ["n0.txt", "n1.txt", "n2.txt"]
NOBODY = "xwpe-nobody"              # no account of this name: only a stand-in of git knows its home


def _git_saying(tmp_path, word, does):
    """A stand-in git that runs the shell words @does for a question holding @word, and its environment."""
    folder = tmp_path / "bin"
    folder.mkdir(exist_ok=True)
    (folder / "git").write_text('#!/bin/sh\ncase "$*" in *%s*) %s;; esac\nexec %s "$@"\n'
                                % (word, does, shlex.quote(host_git.real_path())))
    (folder / "git").chmod(0o755)
    return {"PATH": "%s:%s" % (folder, os.environ["PATH"]), "XWPE_AI_CONTAIN_READ": str(folder)}


def _ordinary_writes(tmp_path, key, value, env):
    """Three ordinary files written in a repository with @key set to @value: the trace, and no question."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", key, value)
    txt = _write_at_auto(tmp_path, ws, ORDINARY_WRITES, env=env)
    assert "agent write protected" not in txt, txt[-1500:]
    assert all((ws / name).exists() for name in ORDINARY_WRITES), txt[-1500:]
    return txt


# @scenario SC-ai-contain-r5-facts-include
def test_the_home_of_a_name_is_asked_of_git(tmp_path):
    """The editor does not look a "~name" up itself, which could hold it for as long as the user database takes:
    git says whose home it is, and the hooks folder named there is asked about."""
    ws, their = tmp_path / "ws", tmp_path / "their"
    _repo(ws)
    their.mkdir()
    (ws / "shared").mkdir()
    (their / "feat.cfg").write_text("[core]\n\thooksPath = %s\n" % (ws / "shared"))
    _git(ws, "config", "includeIf.onbranch:feat.path", "~%s/feat.cfg" % NOBODY)
    env = _git_saying(tmp_path, "xwpe.home", "echo %s; exit 0" % shlex.quote(str(their)))
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit", env=env)
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
def test_a_name_is_asked_about_only_where_it_is_a_path_and_once(tmp_path):
    """A "~name" inside an alias's words costs no start of git.  One in an include that has a home is asked about
    once, however many files are written."""
    starts = {}
    for case, key, value in (("plain", "alias.x", "!true"), ("alias", "alias.x", "~%s/bin/x" % NOBODY),
                             ("include", "includeIf.onbranch:feat.path", "~%s/none.cfg" % NOBODY)):
        where = tmp_path / case
        where.mkdir()
        env = _git_saying(where, "xwpe.home", "echo %s; exit 0" % shlex.quote(str(where)))
        txt = _ordinary_writes(where, key, value, env)
        starts[case] = len(re.findall(r"tool start n=\d+ family=(?:write-facts|checkpoint)-wait", txt))
    assert starts["alias"] == starts["plain"], starts
    # one start for the name, two more because the file it names is new to the answer; none at a later write
    assert starts["include"] == starts["plain"] + 3, starts


def _writing(name):
    return "TOOL write_file %s\n%s@@END" % (name, SCRIPT)


def _two_tasks(tmp_path, ws, env, second, between):
    """A task that writes n0.txt, its file kept, @between, and a task that writes @second (a name, or several).  A
    box that comes for a write of the second is refused.  Return: the trace of each task."""
    trace = tmp_path / "trace.txt"
    targets = [second] if isinstance(second, str) else second
    reply = "@@TURN@@".join([_writing("n0.txt"), "DONE one"] + [_writing(t) for t in targets] + ["DONE two"])
    env = dict(env, XWPE_AI_ENABLE="1", XWPE_AI_BACKEND="mock", XWPE_AI_MOCK_REPLY=reply, XWPE_AI_POLICY="auto",
               XWPE_AI_TRACE=str(trace), XDG_STATE_HOME=str(tmp_path / "state"))
    boxed = gui_owner.box_settled("diff-box")
    with WpeSession(str(ws), ORIG, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        for k in (ALT.AI, "g", "write it", "\r"):
            s.key(k)
        assert wait_until(s, lambda: REVIEW_SETTLED in _trace_text(trace), 60, what="the first task"), \
            _trace_text(trace)[-1500:]
        assert boxed not in _trace_text(trace), _trace_text(trace)[-1500:]
        for k in (ALT.AI, "o", "a"):                           # the review of the first task's file: keep it
            s.key(k, delay=0.8)
        assert wait_until(s, lambda: "changeset keep all" in _trace_text(trace), 30, what="the review's answer"), \
            _trace_text(trace)[-1500:]
        first = _trace_text(trace)
        between()
        for k in (ALT.AI, "g", "once more", "\r"):
            s.key(k)
        refused = 0
        while True:
            assert wait_until(s, lambda: _trace_text(trace).count(boxed) > refused
                              or RUN_DONE in _trace_text(trace)[len(first):]
                              or _trace_text(trace).count(REVIEW_SETTLED) > 1, 60, what="the second task"), \
                _trace_text(trace)[-1500:]
            if _trace_text(trace).count(boxed) <= refused:
                break
            refused += 1
            s.key("n", delay=0.8)
    return first, _trace_text(trace)[len(first):]


def _hooks_behind_a_name(tmp_path, how):
    """A repository that takes, for another branch, a hooks folder ws/shared behind a "~name": in the include's own
    path, or in the core.hooksPath of the included file.  git has no home for the name until the file @back is
    there.  Return: the workspace, the environment, @back."""
    ws, their = tmp_path / "ws", tmp_path / "their"
    _repo(ws)
    their.mkdir()
    (ws / "shared").mkdir()
    if how == "hooks-path":
        (ws / "feat.cfg").write_text("[core]\n\thooksPath = ~%s/shared\n" % NOBODY)
        included, home = "../feat.cfg", ws
    else:
        (their / "feat.cfg").write_text("[core]\n\thooksPath = %s\n" % (ws / "shared"))
        included, home = "~%s/feat.cfg" % NOBODY, their
    _git(ws, "config", "includeIf.onbranch:feat.path", included)
    back = ws / "database-back"                             # the sandbox of git shows the workspace
    env = _git_saying(tmp_path, "xwpe.home",
                      "[ -e %s ] || exit 128; echo %s; exit 0" % (shlex.quote(str(back)), shlex.quote(str(home))))
    return ws, env, back


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("how", ["include", "hooks-path"])
def test_a_name_git_had_no_home_for_is_asked_about_again_in_the_next_task(tmp_path, how):
    """The user database is away during one task, so git has no home for a name.  It is back for the next task,
    with no config changed: the hooks folder behind it is asked about."""
    ws, env, back = _hooks_behind_a_name(tmp_path, how)
    first, then = _two_tasks(tmp_path, ws, env, "shared/pre-commit", lambda: back.write_text(""))
    assert gui_owner.box_settled("diff-box") not in first, first[-1500:]
    assert "agent write protected" in then, then[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
def test_a_name_whose_home_comes_back_during_a_task_is_asked_about_at_the_next_write(tmp_path):
    """The user database comes back between two writes of one task: the second, into the hooks folder behind the
    name, asks."""
    ws, env, back = _hooks_behind_a_name(tmp_path, "include")
    txt = _write_at_auto(tmp_path, ws, ["n0.txt", "TOOL run_command touch %s" % back.name, "shared/pre-commit"],
                         env=env)
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-hooks
def test_a_config_broken_between_two_tasks_still_protects_its_hooks_folder(tmp_path):
    """A sub-project names the hooks folder and, for another branch, a file behind a name git has no home for.  Its
    config breaks before the next task: the answer git gave before still stands, and a write there asks."""
    ws = tmp_path / "ws"
    _repo(ws)
    _repo(ws / "p")
    (ws / "shared").mkdir()
    _git(ws / "p", "config", "core.hooksPath", str(ws / "shared"))
    _git(ws / "p", "config", "includeIf.onbranch:feat.path", "~%s/feat.cfg" % NOBODY)
    config = ws / "p" / ".git" / "config"
    env = _git_saying(tmp_path, "xwpe.home", "exit 128")
    then = _two_tasks(tmp_path, ws, env, "shared/pre-commit",
                      lambda: config.write_text(config.read_text() + "[broken\n"))[1]
    assert "agent write protected" in then, then[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
def test_a_new_task_does_not_ask_git_again_where_no_name_lacks_a_home(tmp_path):
    """The names git has no home for are asked about again at a new task; the other answers are kept."""
    ws = tmp_path / "ws"
    _repo(ws)
    first, then = _two_tasks(tmp_path, ws, {}, "n1.txt", lambda: None)
    asked = [len(re.findall(r"tool start n=\d+ family=write-facts-wait", part)) for part in (first, then)]
    assert asked[0] > 0 and asked[1] == 0, asked


def _starts_of_git(part):
    return len(re.findall(r"tool start n=\d+ family=(?:write-facts|checkpoint)-wait", part))


# @scenario SC-ai-contain-r5-facts-include
def test_a_name_with_a_home_costs_one_start_at_a_new_task(tmp_path):
    """Its home is asked for anew, once; where it is the same, nothing else is asked again."""
    then = {}
    for case, value in (("plain", "!true"), ("named", "~%s/none.cfg" % NOBODY)):
        where = tmp_path / case
        where.mkdir()
        ws = where / "ws"
        _repo(ws)
        _git(ws, "config", "alias.x" if case == "plain" else "includeIf.onbranch:feat.path", value)
        env = _git_saying(where, "xwpe.home", "echo %s; exit 0" % shlex.quote(str(where)))
        then[case] = _starts_of_git(_two_tasks(where, ws, env, "n1.txt", lambda: None)[1])
    assert then["named"] == then["plain"] + 1, then


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("answer", ["another-home", "no-home"])
def test_the_hooks_folder_follows_a_home_that_moves_between_tasks(tmp_path, answer):
    """git gives one home for a name in a task and another in the next: the hooks folders of both ask.  "No home"
    in the next task, a user database that is away, takes no folder's protection away."""
    ws = tmp_path / "ws"
    _repo(ws)
    for i in "12":
        (ws / ("shared" + i)).mkdir()
        (tmp_path / ("home" + i)).mkdir()
        (tmp_path / ("home" + i) / "feat.cfg").write_text("[core]\n\thooksPath = %s\n" % (ws / ("shared" + i)))
    _git(ws, "config", "includeIf.onbranch:feat.path", "~%s/feat.cfg" % NOBODY)
    moved = ws / "moved"
    later = "echo %s; exit 0" % shlex.quote(str(tmp_path / "home2")) if answer == "another-home" else "exit 128"
    env = _git_saying(tmp_path, "xwpe.home", "[ -e %s ] || { echo %s; exit 0; }; %s"
                      % (shlex.quote(str(moved)), shlex.quote(str(tmp_path / "home1")), later))
    hooks = ["shared2/pre-commit", "shared1/pre-commit"] if answer == "another-home" else ["shared1/pre-commit"]
    then = _two_tasks(tmp_path, ws, env, hooks, lambda: moved.write_text(""))[1]
    assert not [name for name in hooks if (ws / name).exists()], then[-1500:]


# @scenario SC-ai-contain-r5-facts-hooks
def test_a_broken_config_asked_again_for_a_name_leaves_ordinary_writes_alone(tmp_path):
    """A name's home comes back between two tasks and the sub-project that names it has a broken config by then:
    git's last answer is held, so an ordinary file is written and the hooks folder asks."""
    ws, their = tmp_path / "ws", tmp_path / "their"
    _repo(ws)
    _repo(ws / "p")
    their.mkdir()
    (ws / "shared").mkdir()
    _git(ws / "p", "config", "core.hooksPath", str(ws / "shared"))
    _git(ws / "p", "config", "includeIf.onbranch:feat.path", "~%s/feat.cfg" % NOBODY)
    config, back = ws / "p" / ".git" / "config", ws / "database-back"
    env = _git_saying(tmp_path, "xwpe.home",
                      "[ -e %s ] || exit 128; echo %s; exit 0" % (shlex.quote(str(back)), shlex.quote(str(their))))

    def between():
        back.write_text("")
        config.write_text(config.read_text() + "[broken\n")

    then = _two_tasks(tmp_path, ws, env, ["n1.txt", "shared/pre-commit"], between)[1]
    assert (ws / "n1.txt").exists() and not (ws / "shared" / "pre-commit").exists(), then[-1500:]


def _refusing_each_box(tmp_path, ws, env, turns, at_first_wait=None):
    """A task of @turns at auto, every box refused.  @at_first_wait: a key sent when git's box first shows.
    Return: the trace and the pane's text, scrolled back to the line that says why git was not asked."""
    trace = tmp_path / "trace.txt"
    env = dict(env, XWPE_AI_ENABLE="1", XWPE_AI_BACKEND="mock", XWPE_AI_MOCK_REPLY="@@TURN@@".join(turns + ["DONE"]),
               XWPE_AI_POLICY="auto", XWPE_AI_TRACE=str(trace), XDG_STATE_HOME=str(tmp_path / "state"))
    boxed = gui_owner.box_settled("diff-box")
    with WpeSession(str(ws), ORIG, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        for k in (ALT.AI, "g", "write it", "\r"):
            s.key(k)
        if at_first_wait:
            assert wait_until(s, lambda: (ws / "hangs").exists()
                              and any("checking what git" in row for row in s.display(drain=0)), 90,
                              what="git's box"), _trace_text(trace)[-1500:]
            s.key(at_first_wait, delay=0.8)
        refused = 0
        while True:
            assert wait_until(s, lambda: _trace_text(trace).count(boxed) > refused
                              or RUN_DONE in _trace_text(trace) or REVIEW_SETTLED in _trace_text(trace), 90,
                              what="a box, or the end"), _trace_text(trace)[-1500:]
            if _trace_text(trace).count(boxed) <= refused:
                break
            refused += 1
            s.key("n", delay=0.8)
        pane = "\n".join(pane_text_with_history(s, ["ran out of time", "was stopped"]))
    return _trace_text(trace), pane


def _tasks(tmp_path, ws, env, tasks, between=None):
    """Run @tasks (each a list of turns) at auto in one editor, keeping what each wrote and refusing every box.
    @between maps a task's index to a call made before it.  Return: the trace and the pane's text, scrolled back to
    the line that says why git was not asked."""
    trace = tmp_path / "trace.txt"
    reply = "@@TURN@@".join("@@TURN@@".join(turns + ["DONE t"]) for turns in tasks)
    env = dict(env, XWPE_AI_ENABLE="1", XWPE_AI_BACKEND="mock", XWPE_AI_MOCK_REPLY=reply, XWPE_AI_POLICY="auto",
               XWPE_AI_TRACE=str(trace), XDG_STATE_HOME=str(tmp_path / "state"))
    boxed = gui_owner.box_settled("diff-box")
    refused = 0
    with WpeSession(str(ws), ORIG, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        for number in range(len(tasks)):
            (between or {}).get(number, lambda: None)()
            had, done = len(_trace_text(trace)), _trace_text(trace).count(RUN_DONE)
            for k in (ALT.AI, "g", "go", "\r"):
                s.key(k)

            def over():
                now = _trace_text(trace)
                return now.count(RUN_DONE) > done or REVIEW_SETTLED in now[had:]

            while True:
                assert wait_until(s, lambda: _trace_text(trace).count(boxed) > refused or over(), 90,
                                  what="a box, or the end"), _trace_text(trace)[-1500:]
                if _trace_text(trace).count(boxed) <= refused:
                    break
                refused += 1
                s.key("n", delay=0.8)
            if number + 1 < len(tasks) and wait_until(s, lambda: REVIEW_SETTLED in _trace_text(trace)[had:], 30,
                                                      what="the review"):
                kept = _trace_text(trace).count("changeset keep all")
                for k in (ALT.AI, "o", "a"):
                    s.key(k, delay=0.8)
                assert wait_until(s, lambda: _trace_text(trace).count("changeset keep all") > kept, 30,
                                  what="the review's answer"), _trace_text(trace)[-1500:]
        pane = "\n".join(pane_text_with_history(s, ["ran out of time", "git gave no answer",
                                                    "git did not answer, so what the run did"]))
    return _trace_text(trace), pane


def _homes_from_a_file(tmp_path, first):
    """A stand-in git whose answer about any name is the word in ws/answer: home1 or home2 (two folders in the
    workspace), none, fails, killed, hangs or slow.  Return: the workspace, the environment, the answer file."""
    ws = tmp_path / "ws"
    _repo(ws)
    answer = ws / "answer"
    answer.write_text(first + "\n")
    for i in "12":
        (ws / ("home" + i) / "hooks").mkdir(parents=True)
        (ws / ("home" + i) / "feat.cfg").write_text("[core]\n\thooksPath = %s\n" % (ws / ("shared" + i)))
        (ws / ("shared" + i)).mkdir()
    does = program_gate.sleeping_program(
        'case "$(cat %s)" in home1) echo %s; exit 0;; home2) echo %s; exit 0;; none) exit 128;; fails) exit 3;; '
        'killed) kill -9 $$;; hangs) sleep 1000;; slow) sleep 3; exit 128;; esac',
        "the row proves what a user database that is slow, or never answers, costs")
    env = _git_saying(tmp_path, "xwpe.home", does % (shlex.quote(str(answer)), shlex.quote(str(ws / "home1")),
                                                     shlex.quote(str(ws / "home2"))))
    return ws, env, answer


def _taking_a_file_of(ws, name=NOBODY):
    _git(ws, "config", "includeIf.onbranch:%s.path" % name, "~%s/feat.cfg" % name)


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("failure", ["fails", "killed"])
def test_a_name_git_gives_no_answer_about_leaves_the_writes_asking(tmp_path, failure):
    """git answers in one task and fails about the same name in the next: the home may have moved, so the writes of
    that task ask and the pane says why."""
    ws, env, answer = _homes_from_a_file(tmp_path, "home1")
    _taking_a_file_of(ws)
    txt, pane = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], [_writing("shared2/pre-commit")]],
                       {1: lambda: answer.write_text(failure + "\n")})
    assert (ws / "n0.txt").exists() and not (ws / "shared2" / "pre-commit").exists(), txt[-1500:]
    assert "git gave no answer" in pane, pane[-600:]


# @scenario SC-ai-contain-r5-facts-include
def test_a_name_git_never_answered_about_is_said_once(tmp_path):
    """git fails about the name from the first question: the writes ask, and the pane says why, once."""
    ws, env, _ = _homes_from_a_file(tmp_path, "fails")
    _taking_a_file_of(ws)
    txt, pane = _tasks(tmp_path, ws, env, [[_writing("n0.txt"), _writing("n1.txt")]])
    assert not (ws / "n0.txt").exists() and not (ws / "n1.txt").exists(), txt[-1500:]
    assert pane.count("git gave no answer") == 1, pane[-900:]


# @scenario SC-ai-contain-r5-facts-include
def test_names_too_slow_for_the_checkpoint_are_not_told_as_an_unreadable_file(tmp_path):
    """The names take longer than the limit while the checkpoint is taken: the review says git did not answer."""
    ws, env, _ = _homes_from_a_file(tmp_path, "slow")
    for i in range(6):
        _taking_a_file_of(ws, "%s%d" % (NOBODY, i))
    txt, pane = _tasks(tmp_path, ws, env, [["TOOL run_command echo x > n0.txt"], []])
    assert "git did not answer, so what the run did" in pane, pane[-900:] + txt[-900:]
    assert "a folder or a file could not be read" not in pane, pane[-900:]


# @scenario SC-ai-contain-r5-facts-include
def test_a_home_that_comes_after_no_such_user_is_asked_about_at_the_next_write(tmp_path):
    """git had a home, then says there is no such user, then gives another one, within a task: asked about."""
    ws, env, answer = _homes_from_a_file(tmp_path, "home1")
    _taking_a_file_of(ws)
    second = [_writing("n1.txt"), "TOOL run_command echo home2 > answer", _writing("shared2/pre-commit")]
    txt = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], second], {1: lambda: answer.write_text("none\n")})[0]
    assert (ws / "n1.txt").exists() and not (ws / "shared2" / "pre-commit").exists(), txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_a_name_with_no_home_at_one_task_is_asked_about_at_the_next(tmp_path):
    """There is no such user in one task and there is in the next, nothing else changed: the folder behind it asks."""
    ws, env, answer = _homes_from_a_file(tmp_path, "none")
    _taking_a_file_of(ws)
    txt = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], [_writing("shared2/pre-commit")]],
                 {1: lambda: answer.write_text("home2\n")})[0]
    assert (ws / "n0.txt").exists() and not (ws / "shared2" / "pre-commit").exists(), txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_a_name_taken_out_of_the_config_is_not_asked_about_again(tmp_path):
    """git had no home for a name and the user takes it out of the config: a user database that then hangs costs the
    next task nothing."""
    ws, env, answer = _homes_from_a_file(tmp_path, "none")
    _taking_a_file_of(ws)

    def taken_out():
        _git(ws, "config", "--unset", "includeIf.onbranch:%s.path" % NOBODY)
        answer.write_text("hangs\n")

    txt = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], [_writing("n1.txt"), _writing("n2.txt")]], {1: taken_out})[0]
    assert (ws / "n1.txt").exists() and (ws / "n2.txt").exists(), txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_no_such_user_in_later_tasks_does_not_take_a_known_home_away(tmp_path):
    """The user database is away for two tasks after git gave a home: its hooks folder still asks in the second."""
    ws, env, answer = _homes_from_a_file(tmp_path, "home1")
    _taking_a_file_of(ws)
    txt = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], [_writing("n1.txt")], [_writing("shared1/pre-commit")]],
                 {1: lambda: answer.write_text("none\n")})[0]
    assert not (ws / "shared1" / "pre-commit").exists(), txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_the_old_home_is_guarded_only_until_the_next_task(tmp_path):
    """A home moves.  In the task after the one that saw it, once git is asked again, the old folder is ordinary."""
    ws, env, answer = _homes_from_a_file(tmp_path, "home1")
    _taking_a_file_of(ws)
    txt = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], [_writing("n1.txt")], [_writing("shared1/pre-commit")]],
                 {1: lambda: answer.write_text("home2\n"), 2: lambda: _git(ws, "config", "x.y", "z")})[0]
    assert (ws / "shared1" / "pre-commit").exists(), txt[-1500:]


# @scenario SC-ai-contain-r5-facts-hooks
def test_a_hooks_path_under_a_home_that_moves_is_guarded_at_both(tmp_path):
    """core.hooksPath itself is "~name/...", for another branch: after a move the old folder and the new one ask."""
    ws, env, answer = _homes_from_a_file(tmp_path, "home1")
    (ws / "feat.cfg").write_text("[core]\n\thooksPath = ~%s/hooks\n" % NOBODY)
    _git(ws, "config", "includeIf.onbranch:feat.path", "../feat.cfg")
    second = [_writing("home2/hooks/pre-commit"), _writing("home1/hooks/pre-commit")]
    txt = _tasks(tmp_path, ws, env, [[_writing("n0.txt")], second], {1: lambda: answer.write_text("home2\n")})[0]
    assert not (ws / "home2" / "hooks" / "pre-commit").exists(), txt[-1500:]
    assert not (ws / "home1" / "hooks" / "pre-commit").exists(), txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_a_user_database_that_turns_slow_during_a_task_is_said_to_be_late(tmp_path):
    """Names git had no home for are asked again at each write; when that now takes longer than the limit, the write
    asks and the pane says the question ran out of time."""
    ws, env, answer = _homes_from_a_file(tmp_path, "none")
    for i in range(6):
        _taking_a_file_of(ws, "%s%d" % (NOBODY, i))
    turns = [_writing("n0.txt"), "TOOL run_command echo slow > answer", _writing("n1.txt")]
    txt, pane = _tasks(tmp_path, ws, env, [turns])
    assert (ws / "n0.txt").exists() and not (ws / "n1.txt").exists(), txt[-1500:]
    assert "ran out of time" in pane, pane[-600:]


# @scenario SC-ai-contain-r5-facts-include
def test_the_limit_of_the_names_is_each_questions_own(tmp_path):
    """Three names take git 3 s each: every question, the write's and the checkpoint's, in this task and in the next,
    has the whole limit for them, so none of four writes asks and the checkpoint knows what steers git."""
    ws, env, _ = _homes_from_a_file(tmp_path, "slow")
    for i in range(3):
        _taking_a_file_of(ws, "%s%d" % (NOBODY, i))
    names = ["n0.txt", "n1.txt", "n2.txt", "n3.txt"]
    txt = _tasks(tmp_path, ws, env, [[_writing(n) for n in names[:3]], [_writing(names[3])]])[0]
    assert all((ws / n).exists() for n in names), txt[-1500:]
    assert "what steers git is not whole" not in txt, txt[-1500:]


# @scenario SC-ai-contain-r5-facts-include
def test_a_slow_user_database_costs_one_limit_for_all_the_names(tmp_path):
    """Each name takes git seconds: the question ends at its limit, not the limit once for each name, the writes
    ask and the pane says why."""
    ws, env, _ = _homes_from_a_file(tmp_path, "slow")
    for i in range(10):
        _taking_a_file_of(ws, "%s%d" % (NOBODY, i))
    txt, pane = _tasks(tmp_path, ws, env, [[_writing("n0.txt"), _writing("n1.txt")]])
    assert not (ws / "n0.txt").exists() and not (ws / "n1.txt").exists(), txt[-1500:]
    assert "ran out of time" in pane, pane[-600:]


# @scenario SC-ai-contain-r5-facts-include
def test_esc_while_git_looks_a_name_up_leaves_the_writes_of_the_task_asking(tmp_path):
    """The user database hangs after the first write.  Esc in git's box: that write asks, and so does the next."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "includeIf.onbranch:feat.path", "~%s/feat.cfg" % NOBODY)
    hangs = program_gate.sleeping_program("[ -e %s ] && sleep 1000; exit 128",
                                          "the row proves Esc on a user database that never answers")
    env = _git_saying(tmp_path, "xwpe.home", hangs % shlex.quote(str(ws / "hangs")))
    turns = [_writing("n0.txt"), "TOOL run_command touch hangs", _writing("n1.txt"), _writing("n2.txt")]
    txt, pane = _refusing_each_box(tmp_path, ws, env, turns, at_first_wait="\x1b")
    assert (ws / "n0.txt").exists(), txt[-1500:]
    assert not (ws / "n1.txt").exists() and not (ws / "n2.txt").exists(), txt[-1500:]
    assert "was stopped" in pane, pane[-600:]


# @scenario SC-ai-contain-r5-facts-include
def test_more_names_than_are_asked_about_leave_the_writes_asking(tmp_path):
    """git is asked about 32 names in a session.  The hooks folder behind a further one is not known, so a write
    there asks."""
    ws, their = tmp_path / "ws", tmp_path / "their"
    _repo(ws)
    their.mkdir()
    (ws / "shared").mkdir()
    (their / "feat.cfg").write_text("[core]\n\thooksPath = %s\n" % (ws / "shared"))
    for i, name in enumerate(["%s%d" % (NOBODY, i) for i in range(32)] + ["xwpe-last"]):
        _git(ws, "config", "includeIf.onbranch:feat%d.path" % i, "~%s/feat.cfg" % name)
    env = _git_saying(tmp_path, "xwpe.home", 'case "$*" in *xwpe-last*) echo %s; exit 0;; esac; exit 128'
                      % shlex.quote(str(their)))
    txt = _write_at_auto(tmp_path, ws, "shared/pre-commit", env=env)
    assert "agent write protected" in txt, txt[-1500:]
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-contain-r5-facts-include
@pytest.mark.parametrize("status", [128, 129], ids=["refused", "not-a-word-it-knows"])
def test_a_git_that_will_not_say_where_it_is_installed_asks_nothing_more(tmp_path, status):
    """A git that refuses the question about "%(prefix)/" has no such place: ordinary files are written without a
    question."""
    env = _git_saying(tmp_path, "xwpe.prefix", "exit %d" % status)
    _ordinary_writes(tmp_path, "includeIf.onbranch:feat.path", "%(prefix)/none.cfg", env)
