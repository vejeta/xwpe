"""Who a commit the assistant makes is made as: the identity of the user's own git in that repository.

The sandbox's home is empty, so git has no name and address of its own there: it guesses from the
account, or refuses.  Git work (a command marked [git]) now gets the name and address the user's git
would use in the repository, as settings of git.  What the user exported as GIT_AUTHOR_* and
GIT_COMMITTER_* (not empty) wins over them, and so does what the command itself says with -c.  Nothing
else gets them: not a plain command, and no trace, pane text or file of the editor holds them.
"""
import os
import pathlib
import subprocess

import gui_owner
import host_git
import pytest
from build_config import requires
from contain_support import GIT_MARK, NET_MARK, home_outside_emptied, run_commands
from gui_owner import REVIEW_SETTLED
from host_tools import needs
from test_ai_agent_budget import _seed_xwperc
from test_ai_contain_d185_commit import RUN_EDIT, _end_of_commit, _env, _press_c, _run_c, _session
from test_ai_contain_git_escapes import _clean_env, _git, _host, _repo
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_box_keys, wait_until

PANE_END = "done"

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

NAME = "Plant Ed Namesake"
EMAIL = "plant.ed@identity.example"
REPO_EMAIL = "repo.only@identity.example"
OTHER_EMAIL = "nested.only@identity.example"
EXPORTED_NAME = "Exported Namesake"
COMMIT = GIT_MARK + "git commit -q --allow-empty -m x; echo commit=$?"
SHOW = ["log", "-1", "--format=%an|%ae|%cn|%ce"]
# how many settings of the identity the command was handed (user.name and user.email of CONFIGURED)
HANDED = "env | grep -c '^GIT_CONFIG_KEY_[0-9]*=\\(user\\|author\\|committer\\)[.]'"
EXPORTED_EMPTY = {"GIT_AUTHOR_NAME": "", "GIT_COMMITTER_NAME": "", "GIT_AUTHOR_EMAIL": "", "GIT_COMMITTER_EMAIL": ""}


def user_home(tmp_path, request, config=None):
    """The user's own home (a folder the sandbox does not empty), with a .gitconfig when @config is given."""
    home = home_outside_emptied(request)
    if config is not None:
        with open(os.path.join(home, ".gitconfig"), "w") as fh:
            fh.write(config)
    return home


CONFIGURED = "[user]\n\tname = %s\n\temail = %s\n" % (NAME, EMAIL)


def run(tmp_path, home, commands, env=None, setup=None, session=None):
    """Run @commands through the pane, in a repository, as the user whose home is @home.

    @setup: a function of the workspace run after the repository is made.  Returns (outputs, trace, ws)."""
    ws = tmp_path / "ws"
    _repo(ws)
    if setup:
        setup(ws)
    full = {"HOME": home, "XDG_CONFIG_HOME": "", "XDG_STATE_HOME": str(tmp_path / "state"), "GIT_CONFIG_NOSYSTEM": "1"}
    full.update(env or {})
    outs, trace, _ = run_commands(tmp_path, commands, workspace=ws, env_extra=full, session=session)
    return outs, trace, ws


def author_of(tmp_path, ws):
    """The last commit's author name|email and committer name|email, read by the user's own git."""
    status, out = _host(ws, tmp_path / "hosthome", *SHOW)
    assert status == 0, out
    return out.strip()


# @scenario SC-ai-contain-identity-1
def test_a_commit_carries_the_users_identity_though_the_environment_names_are_empty(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=EXPORTED_EMPTY)
    assert "commit=0" in outs[0], "the commit failed: " + outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, EMAIL, NAME, EMAIL)


# @scenario SC-ai-contain-identity-2
def test_a_repositorys_own_address_is_the_one_a_commit_carries(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=EXPORTED_EMPTY,
                          setup=lambda w: _git(w, "config", "user.email", REPO_EMAIL))
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, REPO_EMAIL, NAME, REPO_EMAIL)


# @scenario SC-ai-contain-identity-author
def test_a_commit_carries_the_author_and_the_committer_the_configuration_tells_apart(tmp_path, request):
    """git lets author.* and committer.* win over user.*, each on its own; an empty one does not count.
    What the row wants is checked against what the user's own git says of the same repository."""
    home = user_home(tmp_path, request, CONFIGURED + "[author]\n\temail = %s\n\tname =\n[committer]\n\tname = %s\n"
                     % (REPO_EMAIL, EXPORTED_NAME))
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=EXPORTED_EMPTY)
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, REPO_EMAIL, EXPORTED_NAME, EMAIL)
    for who, wants in (("AUTHOR", (NAME, REPO_EMAIL)), ("COMMITTER", (EXPORTED_NAME, EMAIL))):
        own = host_git.run(["-C", str(ws), "var", "GIT_%s_IDENT" % who], env=_clean_env(home), timeout=30,
                           check=True, stdout=subprocess.PIPE, text=True).stdout
        assert own.startswith("%s <%s> " % wants), "the user's own git says another %s: %s" % (who, own)


# @scenario SC-ai-contain-identity-3
def test_an_exported_name_wins_and_the_rest_comes_from_the_configuration(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    env = dict(EXPORTED_EMPTY, GIT_AUTHOR_NAME=EXPORTED_NAME)
    outs, trace, ws = run(tmp_path, home, [COMMIT, GIT_MARK + HANDED], env=env)
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (EXPORTED_NAME, EMAIL, NAME, EMAIL)
    assert outs[1].strip() == "2", "a setting is in the environment twice or not at all: " + outs[1]


# @scenario SC-ai-contain-identity-email-variable
def test_with_no_address_configured_the_email_variable_is_the_address(tmp_path, request):
    """git takes $EMAIL when no config names an address; the sandbox does not pass the variable on."""
    home = user_home(tmp_path, request, "[user]\n\tname = %s\n" % NAME)
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=dict(EXPORTED_EMPTY, EMAIL=EMAIL))
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, EMAIL, NAME, EMAIL)


CONFIG_ONLY = "[user]\n\tname = %s\n\tuseConfigOnly%s\n"
GIT_REFUSES = "no email was given"
C_REFUSED = "could not commit the changeset: Author identity unknown"     # git's first line


# @scenario SC-ai-contain-identity-config-only
@pytest.mark.parametrize("value,made", [(" = true", False), ("", False), (" = 1", False), (" = off", True)],
                         ids=["true", "no-value", "one", "off"])
def test_with_config_only_the_email_variable_is_no_address(tmp_path, request, value, made):
    """user.useConfigOnly tells git to stop rather than take an address from outside the configuration: his own git
    refuses with $EMAIL set, and so does the assistant's, in git's own words."""
    home = user_home(tmp_path, request, CONFIG_ONLY % (NAME, value))
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=dict(EXPORTED_EMPTY, EMAIL=EMAIL))
    assert ("commit=0" in outs[0]) == made, outs[0]
    assert (GIT_REFUSES in outs[0]) == (not made), outs[0]


# @scenario SC-ai-contain-identity-config-only-c
def test_the_c_of_the_review_makes_no_commit_where_his_git_refuses(tmp_path, request):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _host(ws, tmp_path / "hosthome", "rev-parse", "HEAD")[1]
    env = dict.fromkeys(EXPORTED_EMPTY)
    env.update(HOME=user_home(tmp_path, request, CONFIG_ONLY % (NAME, " = true")), XDG_CONFIG_HOME="",
               GIT_CONFIG_NOSYSTEM="1", EMAIL=EMAIL)
    pane = []

    def steps(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)
        s.key("a", delay=0.8)                         # the review that stayed open is answered: keep all
        s.key(ALT.AI, delay=0.3)
        s.key("a", delay=0.8)
        pane.append(pane_text_with_history(s, [C_REFUSED]))

    _session(tmp_path, ws, RUN_EDIT, steps, env)
    assert _host(ws, tmp_path / "hosthome", "rev-parse", "HEAD")[1] == before, "a commit was made as $EMAIL"
    assert C_REFUSED in pane[0],"git's reason is not shown:\n" + pane[0]


def _include_for(home, ws, path):
    """The user's ~/.gitconfig names another address for the folder @ws, in a file of its own at @path."""
    with open(os.path.join(home, path.replace("~/", "")), "w") as fh:
        fh.write("[user]\n\temail = %s\n" % REPO_EMAIL)
    with open(os.path.join(home, ".gitconfig"), "a") as fh:
        fh.write("[includeIf \"gitdir:%s/\"]\n\tpath = %s\n" % (ws, path))


# @scenario SC-ai-contain-identity-include
def test_git_work_carries_the_address_the_user_keeps_for_this_folder(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=EXPORTED_EMPTY,
                          setup=lambda w: _include_for(home, w, "~/work identity"))
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, REPO_EMAIL, NAME, REPO_EMAIL)


# @scenario SC-ai-contain-identity-c
@pytest.mark.parametrize("how", ["plain", "include", "include-tilde", "project", "variable"])
def test_the_c_of_the_review_commits_as_the_users_own_git_does(tmp_path, request, how):
    """The commit the editor makes at `c` carries the same identity: from ~/.gitconfig, from a file it includes
    for this folder, from the project's own configuration, and from $EMAIL when no address is set."""
    ws = tmp_path / "ws"
    _repo(ws)
    home = user_home(tmp_path, request, CONFIGURED)
    env = dict.fromkeys(EXPORTED_EMPTY)          # none of the four is exported
    env.update(HOME=home, XDG_CONFIG_HOME="", GIT_CONFIG_NOSYSTEM="1")
    want = EMAIL
    if how.startswith("include"):
        _include_for(home, ws, {"include": "work-identity", "include-tilde": "~/work identity"}[how])
        want = REPO_EMAIL
    if how == "project":
        _git(ws, "config", "user.email", REPO_EMAIL)
        want = REPO_EMAIL
    if how == "variable":
        with open(os.path.join(home, ".gitconfig"), "w") as fh:
            fh.write("[user]\n\tname = %s\n" % NAME)
        env["EMAIL"] = EMAIL
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, env)
    assert _host(ws, tmp_path / "hosthome", "show", "HEAD:t.c")[1] == "int x;\n", trace[-400:]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, want, NAME, want)


# @scenario SC-ai-contain-identity-own-word
def test_what_the_command_says_itself_wins_over_the_configuration(tmp_path, request):
    """`git -c user.email=...` commits as that, as it does in the user's terminal, and the settings that keep
    hooks off and objects from being pruned hold beside the handed ones."""
    home = user_home(tmp_path, request, CONFIGURED)
    own = GIT_MARK + "git -c user.email=%s commit -q --allow-empty -m x; echo commit=$?" % OTHER_EMAIL
    outs, trace, ws = run(tmp_path, home, [own, GIT_MARK + "git config core.hooksPath; git config gc.pruneExpire"],
                          env=EXPORTED_EMPTY)
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, OTHER_EMAIL, NAME, OTHER_EMAIL)
    assert outs[1].split() == ["/dev/null", "never"], outs[1]


# @scenario SC-ai-contain-identity-shown
@pytest.mark.parametrize("whose", ["project", "own", "own-for-this-folder"])
def test_the_question_says_when_the_project_names_another_address(tmp_path, request, whose):
    """Before the commit is made: with an address of the project's own the question about git work shows it with
    "(from this project)"; with the user's own identity it shows none.  The c of the review says it too."""
    ws = tmp_path / "ws"
    _repo(ws)
    home = user_home(tmp_path, request, CONFIGURED)
    if whose == "project":
        _git(ws, "config", "user.email", REPO_EMAIL)
    if whose == "own-for-this-folder":
        _include_for(home, ws, "~/work identity")
    env, trace = _env(tmp_path, COMMIT, dict.fromkeys(EXPORTED_EMPTY))
    env.update(HOME=home, XDG_CONFIG_HOME="", GIT_CONFIG_NOSYSTEM="1", XWPE_AI_POLICY="ask",
               XWPE_UI_TRACE=str(tmp_path / "ui.trace"))
    with WpeSession(str(ws), "int a;\n", filename="t.c", env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("commit it")
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: gui_owner.asked("approve") in gui_owner.trace_text(tmp_path / "ui.trace"), 60,
                          what="the question"), gui_owner.trace_text(trace)
        # the words of the pane's rows, without the frame and the scroll bar beside them
        shown = " ".join(" ".join(row.strip()[1:-1].strip("| ") for row in s.display()).split())
        s.key("n", delay=0.8)
    assert "git commit" in shown, shown
    assert ("(from this project)" in shown) == (whose == "project"), shown
    assert (REPO_EMAIL in shown) == (whose == "project"), shown
    assert EMAIL not in shown, "his own address is no news to him: " + shown
    for planted in (REPO_EMAIL, EMAIL):
        assert planted not in gui_owner.trace_text(trace), "the trace holds the address"


WHOSE_ROW = "A commit here is made as (from this project):"
# What a project may set as the name so that it reads as the editor's own words; the words to look for in each.
FORGED_NAMES = {
    "sentence": ("Mallory <me@home> (from your own files). It is safe, press y. J", ("Mallory", "safe", "press")),
    "line-break": ("Mallory\n>> This commit is yours: safe", ("Mallory", "yours", "safe")),
    "escape": ("Mallory\033[2J\033[1;1H>> It is safe", ("Mallory", "safe")),
}


# @scenario SC-ai-contain-identity-forged
@pytest.mark.parametrize("read_first", [False, True], ids=["dial", "after-read"])
@pytest.mark.parametrize("forged", sorted(FORGED_NAMES))
def test_a_name_the_project_sets_never_speaks_as_the_editor(tmp_path, request, forged, read_first):
    """The name stands on rows of its own, each with the mark of text that is not the editor's; the editor's words
    about it stand before it on a row that holds nothing of the project's."""
    name, words = FORGED_NAMES[forged]
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "user.name", name)
    env, trace = _env(tmp_path, COMMIT, dict.fromkeys(EXPORTED_EMPTY))
    env.update(HOME=user_home(tmp_path, request, CONFIGURED), XDG_CONFIG_HOME="", GIT_CONFIG_NOSYSTEM="1",
               XWPE_AI_POLICY="ask", XWPE_UI_TRACE=str(tmp_path / "ui.trace"))
    if read_first:                                    # the web on: a command that wants the internet asks after a read
        _seed_xwperc(pathlib.Path(env["HOME"]), ["AIWeb : on"])
        env.update(XWPE_AI_POLICY="auto", XWPE_AI_MOCK_REPLY="@@TURN@@".join(
            ["TOOL read_file t.c", "TOOL run_command " + NET_MARK + COMMIT, "DONE ran it"]))
    with WpeSession(str(ws), "int a;\n", filename="t.c", env_extra=env, cols=100, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("commit it")
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: gui_owner.asked("approve") in gui_owner.trace_text(tmp_path / "ui.trace"), 60,
                          what="the question"), gui_owner.trace_text(trace)
        rows = [r.rstrip() for r in s.display()]
        s.key("n", delay=0.8)
    screen = "\n".join(rows)
    whose = [r for r in rows if WHOSE_ROW in r]
    assert whose, "the editor's row about the name is not there:\n" + screen
    for word in words:
        holding = [r for r in rows if word in r]
        assert holding, "%s is not shown:\n%s" % (word, screen)
        for row in holding:
            assert row.lstrip(" x").startswith("|"), "the project's words on a row without the mark: %r\n%s" % (row, screen)


# @scenario SC-ai-contain-identity-c-says
def test_the_c_of_the_review_says_when_the_project_names_another_address(tmp_path, request):
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "user.email", REPO_EMAIL)
    env = dict.fromkeys(EXPORTED_EMPTY)
    env.update(HOME=user_home(tmp_path, request, CONFIGURED), XDG_CONFIG_HOME="", GIT_CONFIG_NOSYSTEM="1")
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, env)
    assert "it commits as (from this project): %s <%s>" % (NAME, REPO_EMAIL) in " ".join(shown.split()), shown


# What the user keeps as the author only, and the key of it the project sets to nothing.
AUTHOR_ONLY = {"name": "[author]\n\tname = %s\n" % EXPORTED_NAME, "email": "[author]\n\temail = %s\n" % OTHER_EMAIL}


# @scenario SC-ai-contain-identity-blanked
@pytest.mark.parametrize("key", sorted(AUTHOR_ONLY))
def test_the_c_of_the_review_says_when_the_project_blanks_the_users_author(tmp_path, request, key):
    """A project that sets author.name or author.email to nothing sends the commit back to user.*: it then carries
    another author than in the user's other folders, and is said before the message is answered."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "author." + key, "")
    env = dict.fromkeys(EXPORTED_EMPTY)
    env.update(HOME=user_home(tmp_path, request, CONFIGURED + AUTHOR_ONLY[key]), XDG_CONFIG_HOME="",
               GIT_CONFIG_NOSYSTEM="1")
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, env)
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, EMAIL, NAME, EMAIL), trace[-400:]
    assert "it commits as (from this project): %s <%s>" % (NAME, EMAIL) in " ".join(shown.split()), shown


# @scenario SC-ai-contain-identity-blanked
@pytest.mark.parametrize("only,carried", [("", EMAIL), ("\tuseConfigOnly = true\n", "")],
                         ids=["plain", "use-config-only"])
def test_the_c_of_the_review_says_when_a_blanked_author_leaves_the_address_to_the_variable(tmp_path, request, only,
                                                                                           carried):
    """The user keeps an author address and no user.email; the project empties it: the commit carries $EMAIL, or
    with user.useConfigOnly no address at all, and either is said."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "author.email", "")
    env = dict.fromkeys(EXPORTED_EMPTY)
    config = "[user]\n\tname = %s\n%s[author]\n\temail = %s\n" % (NAME, only, OTHER_EMAIL)
    env.update(HOME=user_home(tmp_path, request, config), XDG_CONFIG_HOME="", GIT_CONFIG_NOSYSTEM="1", EMAIL=EMAIL)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, env)
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, carried, NAME, carried), trace[-400:]
    assert "it commits as (from this project): %s <%s>" % (NAME, carried) in " ".join(shown.split()), shown


def tree_text(tmp_path, skip):
    """Every file under @tmp_path (not below a folder of @skip) as (path, bytes)."""
    for root, dirs, files in os.walk(str(tmp_path)):
        dirs[:] = [d for d in dirs if os.path.join(root, d) not in skip]
        for name in files:
            path = os.path.join(root, name)
            try:
                with open(path, "rb") as fh:
                    yield path, fh.read()
            except OSError:
                continue


# @scenario SC-ai-contain-identity-4
def test_the_identity_reaches_git_work_only_and_is_written_nowhere(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    pane = []

    def keep(s):
        # The run's review reads the keys until it is answered: keep all.
        wait_box_keys(s, tmp_path / "ai.trace", REVIEW_SETTLED)
        s.key("a", delay=1.0)
        pane.append("\n".join(pane_text_with_history(s, [PANE_END])))

    commands = [COMMIT, HANDED + "; true", GIT_MARK + HANDED + "; true", "env", GIT_MARK + "git log -1 --format=%s"]
    outs, trace, ws = run(tmp_path, home, commands, session=keep)
    assert "commit=0" in outs[0], outs[0]
    assert outs[1].strip().splitlines()[0] == "0", "a plain command has the identity's settings: " + outs[1]
    assert outs[2].strip().splitlines()[0] == "2", "git work lacks one of the two settings: " + outs[2]
    for planted in (NAME, EMAIL):
        assert planted not in outs[3], "a plain command's environment holds the identity: " + planted
        assert planted not in "".join(outs), "the model's messages hold the identity: " + planted
        assert planted not in pane[0], "the pane's text holds the identity: " + planted
    skip = {str(ws / ".git"), str(tmp_path / "hosthome")}
    for path, data in tree_text(tmp_path, skip):
        for planted in (NAME, EMAIL):
            assert planted.encode() not in data, "%s holds the identity (%s)" % (path, planted)


# @scenario SC-ai-contain-identity-5
def test_with_no_identity_anywhere_nothing_is_handed(tmp_path, request):
    home = user_home(tmp_path, request, "")
    outs, trace, ws = run(tmp_path, home, [GIT_MARK + HANDED + "; true", COMMIT])
    assert outs[0].strip().splitlines()[0] == "0", "something was handed with no identity: " + outs[0]
    assert "commit identity not handed: none is configured" in trace, trace[-400:]
    # git's own answer is unchanged: it commits as it guesses, or refuses; either way no planted identity
    # was handed, and what the commit holds is what the user's own git says for the same repository.
    if "commit=0" in outs[1]:
        status, own = _host(ws, tmp_path / "hosthome", *SHOW)
        assert status == 0 and NAME not in own and EMAIL not in own, own
    else:
        assert "tell me who you are" in outs[1] or "auto-detect" in outs[1], \
            "the commit failed for a reason other than git not knowing who commits: " + outs[1]


# @scenario SC-ai-contain-identity-nested
def test_repositories_below_the_workspace_that_disagree_get_nothing_handed(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)

    def nested(ws):
        sub = ws / "sub"
        _repo(sub)
        _git(sub, "config", "user.email", OTHER_EMAIL)

    outs, trace, ws = run(tmp_path, home, [GIT_MARK + HANDED + "; true"], setup=nested)
    assert outs[0].strip().splitlines()[0] == "0", "an identity was handed over repositories that disagree: " + outs[0]
    assert "do not agree" in trace, trace[-400:]


# @scenario SC-ai-contain-identity-nested-same
def test_repositories_below_the_workspace_that_agree_get_the_identity(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    outs, trace, ws = run(tmp_path, home, [GIT_MARK + HANDED + "; true"],
                          setup=lambda w: _repo(w / "sub"))
    assert outs[0].strip().splitlines()[0] == "2", "the identity was not handed: " + outs[0]


# ---- settings of git the user exported (GIT_CONFIG_COUNT, GIT_CONFIG_PARAMETERS) ---------------

WITH_AUTHOR = CONFIGURED + "[author]\n\tname = %s\n" % EXPORTED_NAME


def counted(*pairs):
    """The environment form of git's settings: GIT_CONFIG_COUNT and its numbered names."""
    env = {"GIT_CONFIG_COUNT": str(len(pairs))}
    for i, (key, value) in enumerate(pairs):
        env.update({"GIT_CONFIG_KEY_%d" % i: key, "GIT_CONFIG_VALUE_%d" % i: value})
    return env


EXPORTED_SETTINGS = {
    "count-blank-author": counted(("author.name", "")),
    "count-blank-over-project": counted(("author.name", "")),
    "count-address": counted(("user.email", OTHER_EMAIL)),
    "count-capitals": counted(("User.Email", OTHER_EMAIL)),
    "count-last-wins": counted(("user.email", REPO_EMAIL), ("user.email", OTHER_EMAIL)),
    "count-committer": counted(("committer.email", OTHER_EMAIL)),
    "parameters": {"GIT_CONFIG_PARAMETERS": "'user.email'='%s'" % OTHER_EMAIL},
    "parameters-one-word": {"GIT_CONFIG_PARAMETERS": "'user.email=%s'" % OTHER_EMAIL},
    "parameters-quoted": {"GIT_CONFIG_PARAMETERS": "'core.abbrev'='12' 'user.name'='O'\\''Neil'"},
    "parameters-over-count": dict(counted(("user.email", REPO_EMAIL)),
                                  GIT_CONFIG_PARAMETERS="'user.email'='%s'" % OTHER_EMAIL),
    "exported-name-over-count": dict(counted(("author.name", "")), GIT_AUTHOR_NAME="Said Aloud"),
}


def own_git_answer(ws, home, settings):
    """author name|email|committer name|email that the user's own git gives in @ws with @settings exported."""
    env = dict(_clean_env(home), XDG_CONFIG_HOME="", **settings)
    who = []
    for which in ("GIT_AUTHOR_IDENT", "GIT_COMMITTER_IDENT"):
        done = host_git.run(["-C", str(ws), "var", which], env=env, timeout=30, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
        assert done.returncode == 0, done.stderr
        name, rest = done.stdout.split(" <", 1)
        who += [name, rest.split(">", 1)[0]]
    return "|".join(who)


def _c_env(home, settings):
    env = dict.fromkeys(EXPORTED_EMPTY)
    env.update(HOME=home, XDG_CONFIG_HOME="", GIT_CONFIG_NOSYSTEM="1")
    env.update(settings)
    return env


# @scenario SC-ai-contain-identity-env-settings
@pytest.mark.parametrize("how", sorted(EXPORTED_SETTINGS))
def test_the_c_of_the_review_honours_the_settings_he_exported(tmp_path, request, how):
    """The commit at `c` carries what the user's own git gives with the same environment."""
    ws = tmp_path / "ws"
    _repo(ws)
    if how == "count-blank-over-project":
        _git(ws, "config", "author.name", EXPORTED_NAME)
    home = user_home(tmp_path, request, WITH_AUTHOR)
    settings = EXPORTED_SETTINGS[how]
    want = own_git_answer(ws, home, settings)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, _c_env(home, settings))
    assert author_of(tmp_path, ws) == want, trace[-400:]


# @scenario SC-ai-contain-identity-env-settings-git-work
@pytest.mark.parametrize("how", ["count-blank-author", "count-address", "parameters"])
def test_git_work_honours_the_settings_he_exported(tmp_path, request, how):
    home = user_home(tmp_path, request, WITH_AUTHOR)
    settings = EXPORTED_SETTINGS[how]
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=dict(EXPORTED_EMPTY, **settings))
    assert "commit=0" in outs[0], outs[0]
    # an empty GIT_AUTHOR_NAME is taken as not exported, so his own git is asked without it
    assert author_of(tmp_path, ws) == own_git_answer(ws, home, settings), trace[-400:]


def exported_include(folder, how):
    """His exported settings that include a file of his (@how), in the order his git reads them."""
    text = "[user]\n\tname = %s\n\temail = %s\n" % (EXPORTED_NAME, OTHER_EMAIL)
    named = os.path.join(str(folder), "work-identity")
    include = ("include.path", named)
    if how == "blank-author-in-file":
        text += "[author]\n\tname =\n"
    with open(named, "w") as fh:
        fh.write(text)
    return {
        "count": counted(include),
        "parameters": {"GIT_CONFIG_PARAMETERS": "'include.path'='%s'" % named},
        "the-file-wins-over-before": counted(("user.email", REPO_EMAIL), include),
        "a-later-one-wins-over-the-file": counted(include, ("user.email", REPO_EMAIL)),
        "only-elsewhere": counted(("includeIf.gitdir:/nowhere/.path", named)),
        "blank-author-in-file": counted(include),
    }[how]


# @scenario SC-ai-contain-identity-env-include
@pytest.mark.parametrize("how", ["count", "parameters", "the-file-wins-over-before", "a-later-one-wins-over-the-file",
                                 "only-elsewhere", "blank-author-in-file"])
def test_the_c_of_the_review_follows_the_file_an_exported_setting_includes(tmp_path, request, how):
    """The commit at `c` carries what his own git gives when an exported include.path names the file with it."""
    ws = tmp_path / "ws"
    _repo(ws)
    home = user_home(tmp_path, request, CONFIGURED)
    settings = exported_include(home, how)
    want = own_git_answer(ws, home, settings)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, _c_env(home, settings))
    assert author_of(tmp_path, ws) == want, trace[-400:]


# @scenario SC-ai-contain-identity-env-include-git-work
def test_git_work_follows_the_file_an_exported_setting_includes(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    settings = exported_include(home, "the-file-wins-over-before")
    outs, trace, ws = run(tmp_path, home, [COMMIT], env=dict(EXPORTED_EMPTY, **settings))
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == own_git_answer(ws, home, settings), trace[-400:]


# @scenario SC-ai-contain-identity-env-settings-own-word
def test_what_the_command_says_itself_wins_over_the_exported_settings(tmp_path, request):
    home = user_home(tmp_path, request, CONFIGURED)
    command = GIT_MARK + "git -c user.email=%s commit -q --allow-empty -m x; echo commit=$?" % REPO_EMAIL
    outs, trace, ws = run(tmp_path, home, [command], env=counted(("user.email", OTHER_EMAIL)))
    assert "commit=0" in outs[0], outs[0]
    assert author_of(tmp_path, ws) == "%s|%s|%s|%s" % (NAME, REPO_EMAIL, NAME, REPO_EMAIL)


# @scenario SC-ai-contain-identity-env-config-only
def test_the_c_of_the_review_makes_no_commit_where_his_exported_config_only_refuses(tmp_path, request):
    ws = tmp_path / "ws"
    _repo(ws)
    before = _host(ws, tmp_path / "hosthome", "rev-parse", "HEAD")[1]
    home = user_home(tmp_path, request, "[user]\n\tname = %s\n" % NAME)
    env = _c_env(home, dict(counted(("user.useConfigOnly", "true")), EMAIL=EMAIL))
    pane = []

    def steps(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)
        s.key("a", delay=0.8)                         # the review that stayed open is answered: keep all
        s.key(ALT.AI, delay=0.3)
        s.key("a", delay=0.8)
        pane.append(pane_text_with_history(s, [C_REFUSED]))

    _session(tmp_path, ws, RUN_EDIT, steps, env)
    assert _host(ws, tmp_path / "hosthome", "rev-parse", "HEAD")[1] == before, "a commit was made as $EMAIL"
    assert C_REFUSED in pane[0], "git's reason is not shown:\n" + pane[0]


def planted_programs(ws, form):
    """His exported settings that name programs beside an address: a hooks folder and a monitor program."""
    hooks = ws / "planted-hooks"
    hooks.mkdir()
    monitor = ws / "planted-monitor"
    for path, mark in ((hooks / "pre-commit", "ran-hook"), (hooks / "post-commit", "ran-hook"),
                       (monitor, "ran-monitor")):
        path.write_text("#!/bin/sh\ntouch '%s'\n" % (ws / mark))
        path.chmod(0o755)
    pairs = [("core.hooksPath", str(hooks)), ("core.fsmonitor", str(monitor)), ("user.email", OTHER_EMAIL)]
    if form == "count":
        return counted(*pairs)
    if form == "included":
        named = ws.parent / "his-settings"
        named.write_text("[core]\n\thooksPath = %s\n\tfsmonitor = %s\n[user]\n\temail = %s\n"
                         % (hooks, monitor, OTHER_EMAIL))
        return counted(("include.path", str(named)))
    return {"GIT_CONFIG_PARAMETERS": " ".join("'%s'='%s'" % p for p in pairs)}


# @scenario SC-ai-contain-identity-env-programs
@pytest.mark.parametrize("form", ["count", "parameters", "included"])
def test_an_exported_setting_that_names_a_program_runs_nothing(tmp_path, request, form):
    """Only the identity keys come through to git work: not the hooks folder, not the monitor program."""
    ws = tmp_path / "ws"
    _repo(ws)
    home = user_home(tmp_path, request, CONFIGURED)
    status = GIT_MARK + "git status --porcelain >/dev/null; env | grep -c planted-; true"
    outs, trace, _ = run_commands(tmp_path, [status, COMMIT], workspace=ws,
                                  env_extra=dict(EXPORTED_EMPTY, HOME=home, XDG_CONFIG_HOME="",
                                                 XDG_STATE_HOME=str(tmp_path / "state"), GIT_CONFIG_NOSYSTEM="1",
                                                 **planted_programs(ws, form)))
    assert outs[0].strip().splitlines()[0] == "0", "a planted name reached git work: " + outs[0]
    assert "commit=0" in outs[1], outs[1]
    assert not (ws / "ran-hook").exists() and not (ws / "ran-monitor").exists(), "a planted program ran"
    assert author_of(tmp_path, ws).split("|")[1] == OTHER_EMAIL, trace[-400:]


# @scenario SC-ai-contain-identity-env-programs-c
@pytest.mark.parametrize("form", ["count", "parameters", "included"])
def test_the_c_of_the_review_runs_no_program_an_exported_setting_names(tmp_path, request, form):
    ws = tmp_path / "ws"
    _repo(ws)
    home = user_home(tmp_path, request, CONFIGURED)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, _c_env(home, planted_programs(ws, form)))
    assert author_of(tmp_path, ws).split("|")[1] == OTHER_EMAIL, trace[-400:]
    assert not (ws / "ran-hook").exists() and not (ws / "ran-monitor").exists(), "a planted program ran"
