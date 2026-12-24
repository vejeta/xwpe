"""Who a commit the assistant makes is made as: the identity of the user's own git in that repository.

The sandbox's home is empty, so git has no name and address of its own there: it guesses from the
account, or refuses.  Git work (a command marked [git]) now gets the name and address the user's git
would use in the repository, as settings of git.  What the user exported as GIT_AUTHOR_* and
GIT_COMMITTER_* (not empty) wins over them, and so does what the command itself says with -c.  Nothing
else gets them: not a plain command, and no trace, pane text or file of the editor holds them.
"""
import os
import subprocess

import host_git
from build_config import requires
from contain_support import GIT_MARK, home_outside_emptied, run_commands
from gui_owner import REVIEW_SETTLED
from host_tools import needs
from test_ai_contain_git_escapes import _clean_env, _git, _host, _repo
from wpe_driver import pane_text_with_history, wait_box_keys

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
