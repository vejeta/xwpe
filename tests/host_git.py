"""The one place a row starts the user's git on the host.

A row makes a repository, a commit, a config key, or asks git what a commit
holds.  After a commit git starts its own upkeep as a process of its own,
detached from the call, and a row never waits for it: it ends later as an
entry nobody collects, one per commit, in the worker that ran the row.  This
file makes git do that upkeep inside the call that caused it, so nothing of
the row's git is still running, or waiting to be collected, when the call
returns.  The work is the same, so no row's meaning changes.

What it does and does not touch:

- It puts two settings on git's command line, in front of the row's own
  words.  It never writes a repository's config or a home.  A row that
  gives env= has its `GIT_CONFIG_*` names, its home and its repository reach
  git as the row made them; one that does not gets environment() (the
  owner's tool environment, never a copy of the machine's).  A row that
  gives one of the two keys itself wins (git takes the last).
- The command line is the only place that holds against every home: a
  global file that asks for detached upkeep, and a row's own config table,
  both lose to it.
- The editor's git is not this git.  A stand-in on the editor's PATH hands
  the editor's words to the real git with `real_path()` and runs it as the
  editor asked.

What the settings show: `config --list`, `config --list --show-origin`,
`var -l` and an unscoped `config --get` of the two keys report them, with the
origin `command line:`.  `config --local`, `--global`, `--file F`, an
`includeIf`, `clone` and every write read the same with and without them.  A
row that must list the whole config uses a scoped form or `real_path()`.

Standard library only, so a tool that runs without pytest can import it.
"""
import os
import shutil
import subprocess

PROGRAM = "git"
# The first key is git 2.47 and later (`maintenance run --auto`), the second
# every git (`gc --auto`); a git that does not know a key ignores it.
STAY_IN_CALL = ("maintenance.autoDetach=false", "gc.autoDetach=false")
# Who the row's own commits are by.
IDENTITY = ("-c", "user.name=t", "-c", "user.email=t@t")


def _settings():
    """The `-c key=value` words of STAY_IN_CALL, in order."""
    words = []
    for setting in STAY_IN_CALL:
        words.extend(("-c", setting))
    return words


def argv(words):
    """The command line of the user's git for words, for a launcher that
    starts it itself: a row gets a git that finishes its upkeep before it
    returns."""
    return [PROGRAM] + _settings() + list(words)


# The git commands that write a commit, and so need an author, a committer and a decision about signing.
MAKES_COMMITS = ("commit", "merge", "cherry-pick", "revert", "rebase", "am", "pull", "stash")
# The words of the command line that take a value of their own before the command's name.
_VALUE_OPTIONS = ("-C", "-c", "--git-dir", "--work-tree", "--namespace", "--exec-path")
IDENTITY_NAMES = ("GIT_AUTHOR_NAME", "GIT_AUTHOR_EMAIL", "GIT_COMMITTER_NAME", "GIT_COMMITTER_EMAIL")
HOME_VARIABLE = "HOME"
CONFIG_GLOBAL = "GIT_CONFIG_GLOBAL"
SIGNING_KEY = "commit.gpgsign="


class MachineIdentity(AssertionError):
    """A row's commit would take its author, its committer or its signing from the machine it runs on."""


def _command_of(words):
    """The git command @words run: the first word that is not an option or an option's value, or None."""
    i = 0
    while i < len(words):
        word = str(words[i])
        if word in _VALUE_OPTIONS:
            i += 2
        elif word.startswith("-"):
            i += 1
        else:
            return word
    return None


def _line_settings(words):
    """The `key=value` words the row put on the command line with -c."""
    return [str(words[i + 1]) for i in range(len(words) - 1) if str(words[i]) == "-c"]


def _folder_of(words, how):
    """The folder the command runs in: the last -C, else the row's cwd, else None."""
    folder = how.get("cwd")
    for i in range(len(words) - 1):
        if str(words[i]) == "-C":
            folder = str(words[i + 1])
    return folder


def _repository_names_user(folder):
    """Does the repository at @folder carry its own [user] name and email (the row's own config)?"""
    if not folder:
        return False
    try:
        with open(str(folder) + "/.git/config", encoding="utf-8", errors="replace") as fh:
            text = fh.read()
    except OSError:
        return False
    block = text.partition("[user]")[2].partition("[")[0]
    return "name" in block and "email" in block


def _identity_is_the_rows(words, how):
    """The author and the committer come from the command line, the row's environment or its repository."""
    keys = _line_settings(words)
    if any(k.startswith("user.name=") for k in keys) and any(k.startswith("user.email=") for k in keys):
        return True
    env = how.get("env")
    if env is not None and all(env.get(name) for name in IDENTITY_NAMES):
        return True
    return _repository_names_user(_folder_of(words, how))


def _signing_is_the_rows(words, how):
    """Whether to sign is said on the command line, or the row's environment reads no global file of the machine."""
    if any(k.startswith(SIGNING_KEY) for k in _line_settings(words)):
        return True
    env = how.get("env")
    if env is None:
        return False                       # the whole environment of the machine, its global file included
    if env.get(CONFIG_GLOBAL):
        return True
    return bool(env.get(HOME_VARIABLE)) and env.get(HOME_VARIABLE) != os.environ.get(HOME_VARIABLE, "")


def check_row_commit(words, how):
    """Refuse a commit whose author, committer or signing would come from the machine's own configuration.

    A machine with an account name, a host name and a signing key in its global git config makes a row's
    commit work and sign; the runner has none of them, and the same row fails there.  A row names all of
    it: `-c user.name=... -c user.email=...` (IDENTITY), the four GIT_AUTHOR_* and GIT_COMMITTER_* names in
    its env, or a [user] in its repository's own config; and `-c commit.gpgsign=false`, or an env of its
    own (a home that is not the machine's, or GIT_CONFIG_GLOBAL)."""
    command = _command_of(words)
    if command not in MAKES_COMMITS:
        return
    if not _identity_is_the_rows(words, how):
        raise MachineIdentity("git %s: no author or committer of the row's own (host_git.IDENTITY, the four "
                              "GIT_*_NAME/EMAIL names, or the repository's [user])" % command)
    if not _signing_is_the_rows(words, how):
        raise MachineIdentity("git %s: signing is left to the machine's config (add -c commit.gpgsign=false "
                              "or give the row an env with its own home)" % command)


# What git is given besides the owner's tool environment: no settings of the
# machine's system folder, no prompt, no pager, and the row's own author and
# committer.
ROW_ENVIRONMENT = {
    "GIT_CONFIG_NOSYSTEM": "1", "GIT_TERMINAL_PROMPT": "0",
    "GIT_PAGER": "cat", "PAGER": "cat",
    "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
    "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
}
# The home of a row that names none, under the owner's tool folder (which the
# owner removes with the run).
HOME_FOLDER = "git-home"
# The most a row's git takes when the row gives no deadline.
DEFAULT_TIMEOUT_S = 120


def environment(home=None, extra=None):
    """The environment of a row's git: the owner's tool environment with
    ROW_ENVIRONMENT and the row's additions in words, and HOME the folder
    given, or one made under the owner's tool folder.  Never a copy of the
    machine's environment, so none of the user's git settings reach a row;
    a row that relies on a setting says it in extra."""
    import gui_owner
    if home is None:
        home = os.path.join(gui_owner.current().tool_home(), HOME_FOLDER)
        os.makedirs(home, exist_ok=True)
    return gui_owner.tool_env(home=str(home),
                              extra_env=dict(ROW_ENVIRONMENT, **(extra or {})))


def run(words, home=None, extra=None, **how):
    """subprocess.run of argv(words).  A row that gives env= keeps it and
    gets back the CompletedProcess it always got; one that does not gets
    environment(home, extra) and a deadline.  A command that writes a commit
    must take its identity and its signing from the one or the other, never
    from the machine (check_row_commit)."""
    if "env" not in how:
        how["env"] = environment(home, extra)
    check_row_commit(words, how)
    how.setdefault("timeout", DEFAULT_TIMEOUT_S)
    line = argv(words)
    line[0] = _program_for(how["env"])
    return subprocess.run(line, **how)


def _program_for(env):
    """What to start for git in the environment @env: the bare name where its
    PATH finds one, else where the machine's git is (the row's PATH has no
    /usr/local/bin or /usr/pkg/bin, where the BSDs install it)."""
    path = (os.environ if env is None else env).get("PATH")
    if shutil.which(PROGRAM, path=path):
        return PROGRAM
    return real_path() or PROGRAM


def name_its_user(folder):
    """Give the repository at @folder a user of its own, for a row whose editor commits in it.

    The editor's git gets no identity from the row's command line.  Where the account has a full name and the
    host a name with a dot, git makes one up and the commit works; elsewhere (a CI runner) it says "Author
    identity unknown", no hook runs and nothing is committed."""
    for setting in IDENTITY[1::2]:
        name, _, value = setting.partition("=")
        run(["config", name, value], cwd=folder, check=True)


def real_path():
    """Where the machine's git is, or None: for a stand-in that hands the
    editor's words to the real git, and for a probe that asks whether git is
    there."""
    return shutil.which(PROGRAM)
