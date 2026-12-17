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
  words.  It never reads or writes the environment, a repository's config or
  a home: the row's `GIT_CONFIG_*` names, its home and its repository reach
  git as the row made them, and a row that gives one of the two keys itself
  wins (git takes the last).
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


def run(words, **how):
    """subprocess.run of argv(words); how is passed on unchanged (env, cwd,
    check, stdout, timeout), so a row keeps its own environment and gets back
    the CompletedProcess it always got."""
    return subprocess.run(argv(words), **how)


def real_path():
    """Where the machine's git is, or None: for a stand-in that hands the
    editor's words to the real git, and for a probe that asks whether git is
    there."""
    return shutil.which(PROGRAM)
