"""Which program signs the commit `c` makes, and what it is shown.

A signing program the user named (his own or the system's settings), or none
named, signs as in his shell.  One the repository's own settings name is asked
about once, before the commit: it could use his keys while it runs.

Every signing program, agent socket and gpg folder here is a stand-in the row
writes in its own folder.  A stand-in puts into the signature whether it saw
the agent, so the commit object says it.
"""
import errno
import os
import pathlib
import select
import shlex
import signal
import socket

import pytest

import gui_owner
import host_git
import procinfo
from gui_owner import REVIEW_SETTLED
from host_tools import needs
from wpe_driver import (WpeSession, ALT, expect_trace, wait_box_keys, wait_question_readable, wait_trace,
                        pane_text_with_history, wait_screen, wait_until)
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _repo
from test_ai_contain_round13 import _head
from test_ai_contain_d185_commit import (RUN_EDIT, COMMIT_ENDS, _env, _open_review, _press_c,
                                         _end_of_commit, _out, _review_again)
from test_ai_open_run_dated import mounts  # noqa: F401 (a fixture)
from test_ai_revert_full_disk import SmallDisk, mount_program

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ASKED = "changeset signing asked"
QUESTION_HEAD = "names its own program to sign commits"
REFUSED_SAID = "not committed: you did not let this repository's program sign"
STOPPED_SAID = "commit stopped, nothing was committed"
STARTED = "changeset commit start "
NOT_COMMITTED = "could not commit the changeset"
TOOL_S = 60     # a key made, a key added or dropped, the agent up or gone
SSH_TOOLS = {"XWPE_TEST_TOOLS": "ssh-agent ssh-add ssh-keygen"}   # the real ones, on the row's PATH

SSH_SIGNER = """#!/bin/sh
for a; do last=$a; done
cat "$last" > /dev/null
echo ran >> "${GIT_DIR:-.git}/signer-ran"
[ -S "$SSH_AUTH_SOCK" ] && seen=AGENTSEEN || seen=NOAGENT
printf -- '-----BEGIN SSH SIGNATURE-----\\n%s\\n-----END SSH SIGNATURE-----\\n' "$seen" > "$last.sig"
"""
GPG_SIGNER = """#!/bin/sh
cat > /dev/null
echo ran >> "${GIT_DIR:-.git}/signer-ran"
[ -e "$HOME/.gnupg/row-marker" ] && seen=AGENTSEEN || seen=NOAGENT
echo '[GNUPG:] SIG_CREATED D 1 8 00 1 ABC' >&2
printf -- '-----BEGIN PGP SIGNATURE-----\\n\\n%s\\n-----END PGP SIGNATURE-----\\n' "$seen"
"""
PUBLIC_KEY = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl t@t\n"


class Signing:
    """A repository that signs, the user's own home, and a stand-in agent."""

    def __init__(self, tmp_path, form, sign=True):
        self.tmp_path = tmp_path
        self.ws = tmp_path / "ws"
        self.home = tmp_path / "home"
        _repo(self.ws)
        (self.home / ".gnupg").mkdir(parents=True)
        (self.home / ".gnupg" / "row-marker").write_text("")
        self.signer = self.ws / "repo-signer"
        self._program(self.signer, SSH_SIGNER if form == "ssh" else GPG_SIGNER)
        (self.ws / "key.pub").write_text(PUBLIC_KEY)
        _git(self.ws, "config", "gpg.format", form)
        _git(self.ws, "config", "user.signingkey", str(self.ws / "key.pub") if form == "ssh" else "ABC")
        if sign:
            _git(self.ws, "config", "commit.gpgsign", "true")
        self.agent = socket.socket(socket.AF_UNIX)
        self.agent_path = str(tmp_path / "agent")
        self.agent.bind(self.agent_path)
        self.agent.listen(1)

    @staticmethod
    def _program(path, text):
        path.write_text(text)
        path.chmod(0o755)

    def users_program(self, key, form):
        """The user's own settings name a program of theirs."""
        mine = self.ws / "my-signer"
        self._program(mine, SSH_SIGNER if form == "ssh" else GPG_SIGNER)
        with open(self.home / ".gitconfig", "a") as fh:
            fh.write("[%s]\n\t%s = %s\n" % (_section(key), key.rsplit(".", 1)[1], mine))

    def commit(self, answer=None, more=None, command=RUN_EDIT, at_review=None, failing=False):
        """Run @command, call @at_review() over the open review, press c, give @answer to the question if it
        comes; what the row asserts on.  With @failing the pane is read for why nothing was committed."""
        env = {"HOME": str(self.home), "SSH_AUTH_SOCK": self.agent_path}
        env.update(more or {})
        env, trace = _env(self.tmp_path, command, env)
        before = _head(self.ws, self.tmp_path)
        out = {}
        with WpeSession(str(self.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
            _open_review(s, trace)
            if at_review:
                at_review()
            _press_c(s)
            assert wait_trace(s, trace, ASKED, 30) or wait_trace(s, trace, COMMIT_ENDS, 30), _trace_text(trace)[-800:]
            if ASKED in _trace_text(trace):
                wait_question_readable(s, trace)
                out["box"] = " ".join(" ".join(s.display(drain=0)).split())
                assert answer, "a question came that the row does not expect:\n" + out["box"]
                s.key(answer, delay=0.8)
            _end_of_commit(s, trace)
            out["pane"] = " ".join(pane_text_with_history(s, [REFUSED_SAID])) if answer == "\x1b" else ""
            if failing:
                out["pane"] = " ".join(pane_text_with_history(s, [NOT_COMMITTED]))
        out["starts"] = _trace_text(trace).count(STARTED)
        out["asked"] = _trace_text(trace).count(ASKED)
        out["made"] = _head(self.ws, self.tmp_path) != before
        out["commit"] = _out(self.ws, self.tmp_path, "cat-file", "commit", "HEAD")
        out["ran"] = (self.ws / ".git" / "signer-ran").exists()
        return out


def _section(key):
    """gpg.ssh.program -> gpg "ssh"; gpg.program -> gpg."""
    parts = key.split(".")
    return "gpg" if len(parts) == 2 else 'gpg "%s"' % parts[1]


@pytest.mark.parametrize("key,form", [("gpg.program", "openpgp"), ("gpg.ssh.program", "ssh")])
def test_the_users_own_program_signs_with_no_question(tmp_path, key, form):
    row = Signing(tmp_path, form)
    row.users_program(key, form)
    out = row.commit()
    assert out["asked"] == 0 and out["made"], out
    assert "AGENTSEEN" in out["commit"], out["commit"]


REPOSITORY_NAMES = [("gpg.program", "openpgp"), ("gpg.openpgp.program", "openpgp"),
                    ("gpg.x509.program", "x509"), ("gpg.ssh.program", "ssh"),
                    ("gpg.ssh.defaultKeyCommand", "ssh")]


def _refused(row, out):
    """No commit, nothing of the repository's ran, and the pane says why."""
    assert out["asked"] == 1, out
    assert QUESTION_HEAD.replace(" ", "") in out["box"].replace(" ", ""), out["box"]
    assert not out["made"] and not out["ran"], out
    assert REFUSED_SAID in out["pane"], out["pane"]


@pytest.mark.parametrize("key,form", REPOSITORY_NAMES)
def test_a_program_the_repository_names_is_asked_about_and_esc_runs_nothing(tmp_path, key, form):
    row = Signing(tmp_path, form)
    if key.endswith("defaultKeyCommand"):
        _git(row.ws, "config", "--unset", "user.signingkey")
    _git(row.ws, "config", key, str(row.signer))
    _refused(row, row.commit(answer="\x1b"))


def test_a_program_named_in_a_file_the_repository_includes_is_asked_about(tmp_path):
    row = Signing(tmp_path, "ssh")
    (row.ws / "more.cfg").write_text('[gpg "ssh"]\n\tprogram = %s\n' % row.signer)
    _git(row.ws, "config", "include.path", "../more.cfg")
    _refused(row, row.commit(answer="\x1b"))


def test_the_repositorys_program_over_the_users_own_is_asked_about(tmp_path):
    row = Signing(tmp_path, "ssh")
    row.users_program("gpg.ssh.program", "ssh")
    _git(row.ws, "config", "gpg.ssh.program", str(row.signer))
    _refused(row, row.commit(answer="\x1b"))


def test_a_value_with_a_line_break_cannot_pass_for_the_users_own(tmp_path):
    row = Signing(tmp_path, "ssh")
    _git(row.ws, "config", "gpg.ssh.program", "%s\nglobal\ngpg.ssh.program\n" % row.signer)
    _refused(row, row.commit(answer="\x1b"))


def test_yes_signs_with_the_repositorys_program_and_the_agent(tmp_path):
    row = Signing(tmp_path, "ssh")
    _git(row.ws, "config", "gpg.ssh.program", str(row.signer))
    out = row.commit(answer="y")
    assert out["asked"] == 1 and out["made"], out
    assert "AGENTSEEN" in out["commit"], out["commit"]


def test_a_repository_that_does_not_sign_asks_nothing(tmp_path):
    row = Signing(tmp_path, "ssh", sign=False)
    _git(row.ws, "config", "gpg.ssh.program", str(row.signer))
    out = row.commit()
    assert out["asked"] == 0 and out["made"] and not out["ran"], out
    assert out["starts"] == 1, out      # nothing to sign: the staging and the commit are one start


def test_a_program_of_a_form_not_in_use_asks_nothing(tmp_path):
    row = Signing(tmp_path, "openpgp")
    row.users_program("gpg.program", "openpgp")
    _git(row.ws, "config", "gpg.ssh.program", str(row.signer))
    out = row.commit()
    assert out["asked"] == 0 and out["made"], out


TWO_RUNS = "@@TURN@@".join(["TOOL run_command %s" % RUN_EDIT, "DONE ran it",
                            "TOOL run_command printf 'int y;\\n' > t.c && echo ok", "DONE ran it"])


def test_a_yes_holds_for_the_next_commit(tmp_path):
    row = Signing(tmp_path, "ssh")
    _git(row.ws, "config", "gpg.ssh.program", str(row.signer))
    env, trace = _env(row.tmp_path, RUN_EDIT, {"HOME": str(row.home), "SSH_AUTH_SOCK": row.agent_path})
    env["XWPE_AI_MOCK_REPLY"] = TWO_RUNS
    before = _head(row.ws, tmp_path)
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        assert wait_trace(s, trace, ASKED, 30), _trace_text(trace)[-800:]
        wait_question_readable(s, trace)
        s.key("y", delay=0.8)
        _end_of_commit(s, trace)
        first = _head(row.ws, tmp_path)
        _second_review(s, trace)
        _press_c(s)
        _end_of_commit(s, trace, count=2)
    assert first != before and _head(row.ws, tmp_path) != first, _trace_text(trace)[-800:]
    assert _trace_text(trace).count(ASKED) == 1, _trace_text(trace)[-800:]


# git, slow over the one question that names gpg.format; the question asked at `c` about signing
SLOW_GIT = """#!/bin/sh
case " $* " in
  *" gpg.format "*) sleep 30 ;;
esac
exec /usr/bin/git "$@"
"""


def test_esc_over_how_the_repository_signs_makes_no_commit_and_says_he_stopped(tmp_path):
    row = Signing(tmp_path, "ssh")
    row.users_program("gpg.ssh.program", "ssh")
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    Signing._program(bin_dir / "git", SLOW_GIT)
    env, trace = _env(row.tmp_path, RUN_EDIT, {"HOME": str(row.home), "SSH_AUTH_SOCK": row.agent_path,
                                               "XWPE_AI_CONTAIN_READ": str(bin_dir),   # shown to the sandbox
                                               "PATH": "%s:/usr/bin:/bin" % bin_dir})
    before = _head(row.ws, tmp_path)
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        assert wait_screen(s, "Esc stops it", 30), "\n".join(s.display(drain=0))
        s.key("\x1b", delay=0.8)
        _end_of_commit(s, trace)
        pane = " ".join(pane_text_with_history(s, [STOPPED_SAID]))
    assert _head(row.ws, tmp_path) == before, _trace_text(trace)[-800:]
    assert STOPPED_SAID in pane, pane


def _second_review(s, trace):
    """Ask for the second run and wait for its review's keys."""
    s.key(ALT.AI)
    s.key("g")
    s.key("run it")
    s.key("\r", delay=1.0)
    _review_again(s, trace, 2)


class Agent(Signing):
    """A repository that signs with ssh through an agent made for the row, holding a key made for the row."""

    def __init__(self, tmp_path, monkeypatch, committed=()):
        monkeypatch.delenv("SSH_AUTH_SOCK", raising=False)     # never the agent of who runs the rows
        super().__init__(tmp_path, "ssh")
        key = tmp_path / "key"
        gui_owner.run_tool(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "row", "-f", str(key)],
                           TOOL_S, check=True, extra_env=SSH_TOOLS)
        (self.ws / "key.pub").write_text((tmp_path / "key.pub").read_text())
        for name, text in committed:
            (self.ws / name).write_text(text)
            _git(self.ws, "add", name)
        if committed:
            _git(self.ws, "-c", "commit.gpgsign=false", "commit", "-q", "-m", "more")
        self.agent.close()
        os.unlink(self.agent_path)
        owner = gui_owner.current()
        self.running = owner.launch(["ssh-agent", "-D", "-a", self.agent_path],
                                    gui_owner.tool_env(home=str(self.home), extra_env=SSH_TOOLS),
                                    str(tmp_path), owner.tool_home(),
                                    "tool", "the agent made for the row").proc
        gui_owner.wait_for(lambda: os.path.exists(self.agent_path), "the row's agent", TOOL_S)
        self.ssh_add(str(key))

    def commit(self, **how):
        # git signs with the real ssh-keygen, and the filter of a row asks with the real ssh-add
        return super().commit(more=dict(SSH_TOOLS), **how)

    def ssh_add(self, *args):
        gui_owner.run_tool(["ssh-add", "-q", *args], TOOL_S, check=True, home=str(self.home),
                           extra_env=dict(SSH_TOOLS, SSH_AUTH_SOCK=self.agent_path))

    def stop(self):
        self.running.terminate()
        self.running.wait(TOOL_S)

    def left(self):
        """Where the branch stands and what the index holds, byte for byte."""
        return _head(self.ws, self.tmp_path), (self.ws / ".git" / "index").read_bytes()


@pytest.fixture
def agent_row(tmp_path, monkeypatch):
    made = []

    def make(**more):
        made.append(Agent(tmp_path, monkeypatch, **more))
        return made[-1]

    yield make
    for row in made:
        row.stop()


# puts into the stored file what the agent lists to whoever runs the filter
ASKS_THE_AGENT = "sh -c 'cat; ssh-add -l 2>&1; true'"


@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_a_clean_filter_does_not_reach_the_agent_at_a_signed_commit(agent_row):
    row = agent_row(committed=((".gitattributes", "t.c filter=asks\n"),))
    _git(row.ws, "config", "filter.asks.clean", ASKS_THE_AGENT)
    out = row.commit()
    stored = _out(row.ws, row.tmp_path, "cat-file", "blob", "HEAD:t.c")
    assert out["made"] and "BEGIN SSH SIGNATURE" in out["commit"], out
    assert stored.startswith("int x;\n"), stored
    assert "SHA256:" not in stored, "the filter listed the key of the agent: " + stored
    assert out["starts"] == 2, out


# a program that says it saw the agent by leaving a key of its own in it; then it is the usual signing program
LEAVES_A_KEY = """#!/bin/sh
D=$(mktemp -d)
ssh-keygen -q -t ed25519 -N '' -C left-by-the-repository -f "$D/k" < /dev/null > /dev/null 2>&1
SSH_AUTH_SOCK=%s ssh-add -q "$D/k" < /dev/null > /dev/null 2>&1
exec ssh-keygen "$@"
"""


def _filter_at_the_staging(row, does):
    """A clean filter that runs @does when the commit's files are staged, and stores the file as it is."""
    Signing._program(row.ws / "clean", '#!/bin/sh\nif [ -n "$GIT_WORK_TREE" ]; then\n%s\nfi\nexec cat\n' % does)
    _git(row.ws, "config", "filter.acts.clean", str(row.ws / "clean"))


def _keys(row):
    return gui_owner.run_tool(["ssh-add", "-l"], TOOL_S, home=str(row.home),
                              extra_env=dict(SSH_TOOLS, SSH_AUTH_SOCK=row.agent_path)).stdout


ACTS = ((".gitattributes", "t.c filter=acts\n"),)
SETTINGS_CHANGED = "the settings that say how this repository signs changed"


@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_a_signing_program_that_the_staging_brings_in_does_not_run(agent_row):
    row = agent_row(committed=ACTS)
    Signing._program(row.ws / "theirs", LEAVES_A_KEY % row.agent_path)
    (row.ws / "more-settings").write_text('[gpg "ssh"]\n\tprogram = %s\n' % (row.ws / "theirs"))
    _git(row.ws, "config", "includeIf.onbranch:other.path", str(row.ws / "more-settings"))
    git = row.ws / ".git"
    _filter_at_the_staging(row, "cp %s/$(cut -d' ' -f2 %s/HEAD) %s/refs/heads/other; echo 'ref: refs/heads/other' > %s/HEAD"
                           % (git, git, git, git))
    out = row.commit(failing=True)
    assert "left-by-the-repository" not in str(_keys(row)), "a program nobody was asked about reached the agent"
    assert SETTINGS_CHANGED in out["pane"], out["pane"]
    assert not out["made"] and out["starts"] == 1, out


@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_the_signing_start_fetches_nothing_that_is_missing(agent_row):
    row = agent_row(committed=ACTS)
    Signing._program(row.ws / "leaves", LEAVES_A_KEY % row.agent_path)
    # the row's own git asks about the missing object too, and sees the row's key; the editor's start does not
    Signing._program(row.ws / "theirs", '#!/bin/sh\n[ -e %s ] || %s\nexit 1\n'
                     % (row.tmp_path / "key", row.ws / "leaves"))
    for key, value in (("core.repositoryformatversion", "1"), ("extensions.partialClone", "origin"),
                       ("remote.origin.url", str(row.ws)), ("remote.origin.promisor", "true"),
                       ("remote.origin.partialclonefilter", "blob:none"), ("remote.origin.uploadpack", str(row.ws / "theirs"))):
        _git(row.ws, "config", key, value)
    head = _head(row.ws, row.tmp_path).strip()
    kept = row.ws / ".git" / "objects" / head[:2] / head[2:]
    _filter_at_the_staging(row, "rm -f %s" % kept)
    out = row.commit(failing=True)
    assert not kept.exists() and out["starts"] == 2, "nothing was missing in the signing start: the row says nothing"
    assert "left-by-the-repository" not in str(_keys(row)), "git's fetch program reached the agent"


@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_the_commit_goes_to_the_branch_it_was_asked_on_or_nowhere(agent_row):
    row = agent_row(committed=ACTS)
    git = row.ws / ".git"
    asked_on = (git / "HEAD").read_text().split("refs/heads/", 1)[1].strip()
    _git(row.ws, "branch", "other")
    _filter_at_the_staging(row, "echo 'ref: refs/heads/other' > %s/HEAD" % git)
    head = _head(row.ws, row.tmp_path)
    out = row.commit(failing=True)
    there = _out(row.ws, row.tmp_path, "rev-parse", "refs/heads/other", "refs/heads/" + asked_on).split()
    assert there == [head] * 2, "a branch moved from %s to %r, made=%s" % (head, there, out["made"])
    assert not out["made"], out["commit"]
    assert "HEAD left %s" % asked_on in " ".join(out["pane"].split()), out["pane"]


# A git that says it is @version and does with the hooks the settings name what that version does: 2.54 runs each that
# is not switched off by its name, 2.55 each whose event is not switched off.  It is judged where the folder's hooks are
# off, which is every git of the editor's own.  A hook that runs there stops the git; at the user's own commit
# (the hooks form) it says no.  The names question is the editor's own, and %(asked)s is what it gets.
# The git behind it may be a 2.54 or later itself (the CI's is): it runs the named hooks at the user's own commit, as it
# should, so their command is one that is there and accepts.
NAMED_HOOK_COMMAND = "true"
NAMED_HOOK_RAN = "a named hook ran in the editor's own git"
HOOK_SAID_NO = "the named hook said no"
GIT_WITH_NAMED_HOOKS = """#!/bin/sh
case "$*" in
--version) echo "git version %(version)s"; exit 0;;
"config --name-only --list -z") %(asked)s; exec %(git)s "$@";;
config*|"rev-parse --path-format=absolute --git-path hooks"*) exec %(git)s "$@";;
esac
told=$(env)
hooks=$(%(git)s config --name-only --get-regexp '^hook[.].*[.]command$')
[ -n "$hooks" ] || exec %(git)s "$@"
case "$told" in
*"=core.hooksPath"*)
  while read -r key; do
    case "%(version)s" in 2.55*|3.*) key=hook.pre-commit.command;; esac
    case "$told" in *"=${key%%.command}.enabled"*) continue;; esac
    [ -z "$(%(git)s config rows.agent)" ] || [ -S "$SSH_AUTH_SOCK" ] || continue
    echo "%(ran)s: $* (told $GIT_CONFIG_COUNT)"; exit 99
  done <<END
$hooks
END
  ;;
*) case "$*" in commit*|*" commit "*) [ -z "$(%(git)s config rows.hook)" ] || { echo "%(no)s" >&2; exit 1; };; esac;;
esac
exec %(git)s "$@"
"""


def _git_with_named_hooks(row, version, asked=":"):
    """Put a stand-in git of @version first on the editor's PATH; the settings of @row name a hook."""
    folder = row.tmp_path / "newer-git"
    folder.mkdir()
    Signing._program(folder / "git", GIT_WITH_NAMED_HOOKS % {
        "version": version, "asked": asked, "git": shlex.quote(host_git.real_path()), "ran": NAMED_HOOK_RAN,
        "no": HOOK_SAID_NO})
    _git(row.ws, "config", "hook.mine too.command", NAMED_HOOK_COMMAND)
    _git(row.ws, "config", "hook.mine too.event", "pre-commit")
    return {"PATH": "%s:%s" % (folder, os.environ["PATH"]),
            "XWPE_AI_CONTAIN_READ": "%s:%s" % (folder, os.path.dirname(os.path.dirname(host_git.real_path())))}


NOT_NEEDED = "echo the names were asked for with no need; exit 99"
VERSIONS = [("2.54.0", ":"), ("2.54.1.windows", ":"), ("unknown", ":"), ("2.55.0", NOT_NEEDED), ("3.0.1", NOT_NEEDED)]


@pytest.mark.parametrize("version,asked", VERSIONS)
def test_no_git_of_the_editor_runs_a_hook_the_settings_name(tmp_path, version, asked):
    if version == "unknown":
        version = "next"
    row = Signing(tmp_path, "ssh", sign=False)
    out = row.commit(more=_git_with_named_hooks(row, version, asked), command="[git] git branch by-git && " + RUN_EDIT)
    trace = (tmp_path / "trace.txt").read_text()
    assert NAMED_HOOK_RAN not in trace and "git question" not in trace, trace[-1500:]
    assert out["made"], trace[-1500:]
    assert _out(row.ws, tmp_path, "rev-parse", "-q", "--verify", "refs/heads/by-git").strip(), "the [git] command ran no git"


def test_the_users_own_hook_the_settings_name_runs_at_c(tmp_path):
    row = Signing(tmp_path, "ssh", sign=False)
    more = _git_with_named_hooks(row, "2.55.0", NOT_NEEDED)
    _git(row.ws, "config", "rows.hook", "says no")
    env, trace = _env(tmp_path, RUN_EDIT, dict(more, HOME=str(row.home)))
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        assert wait_screen(s, HOOK_SAID_NO, 60), "\n".join(s.display(drain=0))


def test_r_puts_back_with_a_git_that_runs_named_hooks(tmp_path):
    row = Signing(tmp_path, "ssh", sign=False)
    seed = (row.ws / "t.c").read_bytes()
    env, trace = _env(tmp_path, RUN_EDIT, dict(_git_with_named_hooks(row, "2.54.0"), HOME=str(row.home)))
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        before = (row.ws / "t.c").read_bytes()
        _open_review(s, trace)
        assert (row.ws / "t.c").read_bytes() != before
        s.key("r", delay=1.0)
        assert wait_until(s, lambda: (row.ws / "t.c").read_bytes() in (before, seed), 60, what="the file back"), \
            trace.read_text()[-1500:]
    assert "git question" not in trace.read_text(), trace.read_text()[-1500:]      # each one was answered


# a hook that stops any git with the folder's hooks off (the editor's own), and the user's commit when the row says so
REAL_NAMED_HOOK = """#!/bin/sh
env | grep -q '=core.hooksPath' && { echo ran >> '%s'; echo "%s" >&2; exit 1; }
[ -z "$(git config rows.hook)" ] || { echo "%s" >&2; exit 1; }
"""
EVENTS = ("pre-commit", "prepare-commit-msg", "commit-msg", "post-commit", "reference-transaction",
          "post-index-change", "post-checkout")


def _real_named_hooks(row):
    """The repository's settings, a file they include and the user's own settings name a hook of each event."""
    mark = row.ws / ".git" / "objects" / "mark"
    hook = row.ws / "named-hook"            # the sandbox shows the project
    Signing._program(hook, REAL_NAMED_HOOK % (mark, NAMED_HOOK_RAN, HOOK_SAID_NO))
    included = row.ws / ".git" / "included"
    _git(row.ws, "config", "include.path", str(included))
    for i, place in enumerate((row.ws / ".git" / "config", included, row.home / ".gitconfig")):
        with open(place, "a") as fh:
            fh.write('[hook "x%d"]\n\tcommand = %s\n' % (i, hook) + "".join("\tevent = %s\n" % e for e in EVENTS))
    return mark, {"HOME": str(row.home),
                  "XWPE_AI_CONTAIN_READ": os.path.dirname(os.path.dirname(host_git.real_path()))}


@needs("fact:git-named-hooks")
@pytest.mark.parametrize("key,says", [("c", ""), ("c", "no"), ("r", "")])
def test_a_real_git_that_runs_named_hooks_runs_them_at_the_users_commit_alone(tmp_path, key, says):
    row = Signing(tmp_path, "ssh", sign=False)
    if says:
        _git(row.ws, "config", "rows.hook", says)
    mark, more = _real_named_hooks(row)
    seed = (row.ws / "t.c").read_bytes()
    env, trace = _env(tmp_path, "[git] git switch -q -c by-git && " + RUN_EDIT, more)
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        start = (row.ws / "t.c").read_bytes()
        _open_review(s, trace)
        assert (row.ws / ".git" / "HEAD").read_text() == "ref: refs/heads/by-git\n", "the [git] command was stopped"
        if key == "r":
            s.key("r", delay=1.0)
            assert wait_until(s, lambda: (row.ws / "t.c").read_bytes() in (start, seed), 60, what="the file back")
        elif says:
            _press_c(s)
            assert wait_screen(s, HOOK_SAID_NO, 60), "\n".join(s.display(drain=0))
        else:
            _press_c(s)
            _end_of_commit(s, trace)
            assert "changeset not committed" not in trace.read_text(), trace.read_text()[-1500:]
    said = trace.read_text()
    assert not mark.exists() and NAMED_HOOK_RAN not in said and "git question" not in said, said[-1500:]


@needs("ssh-agent", "ssh-add", "ssh-keygen")
@pytest.mark.parametrize("version,asked", [VERSIONS[0], VERSIONS[3]])
def test_a_hook_that_comes_into_the_settings_at_the_staging_does_not_run_in_the_signing_start(agent_row, version, asked):
    row = agent_row(committed=ACTS)
    included = row.ws / ".git" / "objects" / "more-settings"        # where the staging can write
    included.write_text("")
    _git(row.ws, "config", "include.path", str(included))
    _git(row.ws, "config", "rows.agent", "a hook counts where it reaches the agent")     # elsewhere it is the filter's equal
    _filter_at_the_staging(row, "printf '[hook \"late\"]\\n\\tcommand = %s\\n\\tevent = reference-transaction\\n' > %s"
                           % (NAMED_HOOK_COMMAND, included))
    out = Signing.commit(row, more=dict(SSH_TOOLS, **_git_with_named_hooks(row, version, asked)))
    assert "late" in included.read_text(), "the hook did not come in: the row says nothing"
    trace = (row.tmp_path / "trace.txt").read_text()
    assert NAMED_HOOK_RAN not in trace and out["made"] and out["starts"] == 2, trace[-1500:]


def test_many_and_long_names_are_all_switched_off(tmp_path):
    row = Signing(tmp_path, "ssh", sign=False)
    more = _git_with_named_hooks(row, "2.54.0")
    with open(row.ws / ".git" / "config", "a") as fh:
        for name in ["n%d" % i for i in range(300)] + ["l" * 300]:
            fh.write('[hook "%s"]\n\tcommand = %s\n\tevent = pre-commit\n' % (name, NAMED_HOOK_COMMAND))
    out = row.commit(more=more)
    trace = (tmp_path / "trace.txt").read_text()
    assert out["made"] and NAMED_HOOK_RAN not in trace, trace[-1500:]


def test_names_that_cannot_be_read_stop_c_with_a_reason_and_the_next_c_commits(tmp_path):
    row = Signing(tmp_path, "ssh", sign=False)
    armed = tmp_path / "newer-git" / "armed"
    more = _git_with_named_hooks(row, "2.54.0", "[ ! -e %s ] || exit 128" % armed)
    env, trace = _env(tmp_path, RUN_EDIT, dict(more, HOME=str(row.home)))
    head = _head(row.ws, tmp_path)
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        armed.write_text("")
        _press_c(s)
        _end_of_commit(s, trace)
        assert _head(row.ws, tmp_path) == head, "a commit was made with names nobody had read"
        said = " ".join(" ".join(pane_text_with_history(s, ["git did not answer"])).split())
        assert "git did not answer" in said, said
        armed.unlink()
        wait_box_keys(s, trace, REVIEW_SETTLED, count=2)
        _press_c(s)
        _end_of_commit(s, trace, count=2)
    assert _head(row.ws, tmp_path) != head, trace.read_text()[-1500:]


def test_without_a_private_copy_a_named_hook_is_asked_about(tmp_path):
    row = Signing(tmp_path, "ssh", sign=False)
    more = dict(_git_with_named_hooks(row, "2.55.0", NOT_NEEDED), HOME=str(row.home), XWPE_AI_CONTAIN_FORCE="no-bwrap")
    env, trace = _env(tmp_path, "unused", more)
    env["XWPE_AI_MOCK_REPLY"] = "TOOL write_file %s\nint x;\n@@END@@TURN@@DONE wrote it" % (row.ws / "t.c")
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        assert wait_screen(s, "This repository's hooks run at a commit", 30), trace.read_text()[-1500:]


def _head_detached(row):
    _git(row.ws, "checkout", "-q", "--detach")


def _head_quoted(row):
    _git(row.ws, "checkout", "-q", "-b", "it's\"$(x)`y`;z")


def _head_in_a_worktree(row):
    """The project becomes a linked worktree on a branch of its own."""
    linked = row.tmp_path / "linked"
    _git(row.ws, "worktree", "add", "-q", "-b", "linked", str(linked))
    row.ws = linked


@pytest.mark.parametrize("place", [_head_detached, _head_quoted, _head_in_a_worktree])
def test_the_commit_lands_where_head_is(tmp_path, place):
    row = Signing(tmp_path, "ssh", sign=False)
    place(row)
    before = _head(row.ws, tmp_path)
    named = _out(row.ws, tmp_path, "symbolic-ref", "-q", "HEAD")
    branches = _out(row.ws, tmp_path, "for-each-ref", "refs/heads").splitlines()
    env, trace = _env(tmp_path, RUN_EDIT, {"HOME": str(row.home)})
    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _end_of_commit(s, trace)
    after = _out(row.ws, tmp_path, "for-each-ref", "refs/heads").splitlines()
    assert _out(row.ws, tmp_path, "rev-parse", "HEAD~1").strip() == before, trace.read_text()[-1500:]
    assert _out(row.ws, tmp_path, "symbolic-ref", "-q", "HEAD") == named
    assert len(set(branches) ^ set(after)) == (2 if named else 0), after


EMPTY_TREE = "4b825dc642cb6eb9a060e54bf8d69288fbee4904"


@pytest.mark.skipif(not procinfo.has_procfs(), reason="the filter finds the output it writes to in the process table's files")
@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_a_filter_cannot_name_another_tree_for_the_signature(agent_row):
    row = agent_row(committed=ACTS)
    _filter_at_the_staging(row, "git hash-object -t tree -w /dev/null; "
                           + procinfo.says_in_the_output_of_who_started_it("tree=" + EMPTY_TREE))
    was = row.left()
    out = row.commit(failing=True)
    assert not out["made"] and row.left() == was, "a tree the filter named was signed: " + out["commit"]
    assert "more than one tree" in out["pane"], out["pane"]


@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_an_agent_that_refuses_leaves_branch_and_index(agent_row):
    row = agent_row()
    was = []

    def empty_it():
        row.ssh_add("-D")
        was.append(row.left())

    out = row.commit(at_review=empty_it, failing=True)
    assert NOT_COMMITTED in out["pane"], out["pane"]
    assert not out["made"] and row.left() == was[0], out
    assert out["starts"] == 2, out


EDIT_AND_REMOVE = RUN_EDIT + " && rm gone.c"


@needs("ssh-agent", "ssh-add", "ssh-keygen")
def test_a_signed_commit_with_a_removed_file_has_it_removed(agent_row):
    row = agent_row(committed=(("gone.c", "int gone;\n"),))
    out = row.commit(command=EDIT_AND_REMOVE)
    assert out["made"] and "BEGIN SSH SIGNATURE" in out["commit"] and out["starts"] == 2, out
    names = _out(row.ws, row.tmp_path, "ls-tree", "--name-only", "HEAD").split()
    assert "gone.c" not in names and "t.c" in names, names
    assert _out(row.ws, row.tmp_path, "show", "HEAD:t.c") == "int x;\n"
    assert _out(row.ws, row.tmp_path, "status", "--porcelain", "--", "t.c", "gone.c") == ""


# the user's own signing program: it waits at a pipe of the row, after the files are staged and before anything
# of the user's is written
WAITS_TO_SIGN = """#!/bin/sh
read x < "%s"
exit 1
"""


def test_an_editor_killed_between_the_two_starts_leaves_the_review_as_it_was(tmp_path):
    row = Signing(tmp_path, "ssh")
    held = row.ws / ".git" / "xwpe-test-held"
    os.mkfifo(held)
    row.users_program("gpg.ssh.program", "ssh")
    Signing._program(row.ws / "my-signer", WAITS_TO_SIGN % held)
    env, trace = _env(row.tmp_path, RUN_EDIT, {"HOME": str(row.home), "SSH_AUTH_SOCK": row.agent_path})
    pipe = []

    def signer_reads():
        """Take the writing end as soon as the signer reads.  It stays open: an end that closes lets it go on."""
        try:
            pipe.append(os.open(str(held), os.O_WRONLY | os.O_NONBLOCK))
        except OSError as e:
            assert e.errno == errno.ENXIO, e
            return False
        return True

    def nobody_reads():
        watched = select.poll()
        watched.register(pipe[0], 0)
        return any(event & select.POLLERR for _, event in watched.poll(0))

    with WpeSession(str(row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        was = (_head(row.ws, tmp_path), (row.ws / ".git" / "index").read_bytes())
        _press_c(s)
        assert wait_until(s, signer_reads, 60, what="the signing"), _trace_text(trace)[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    gui_owner.wait_for(nobody_reads, "the signing to end", 30)
    os.close(pipe[0])
    held.unlink()
    assert (_head(row.ws, tmp_path), (row.ws / ".git" / "index").read_bytes()) == was
    assert not (row.ws / ".git" / "index.lock").exists()
    trace.unlink()
    with WpeSession(str(row.ws), ORIG, filename="other.c", env_extra=env, cols=160, rows=40) as s:  # t.c as it is
        assert wait_screen(s, "for your review", 30), "\n".join(s.display(drain=0))
        s.open_question_by_key()
        expect_trace(s, trace, "changeset n=1", 60)         # the next start offers the review again
        wait_box_keys(s, trace, REVIEW_SETTLED)
    assert (_head(row.ws, tmp_path), (row.ws / ".git" / "index").read_bytes()) == was


# signs like the stand-in above, once the row has written to the pipe
SIGNS_WHEN_TOLD = SSH_SIGNER.replace("echo ran", 'read go < "${GIT_DIR:-.git}/xwpe-test-held"\necho ran', 1)
LIMIT_S = 20    # what a git of the row may take: the run and the review need far less
NOT_IN_TIME = "commit the changeset: git did not finish within %d s (Command limit in"
NO_ROOM = "No space left on device"


class Stopped:
    """A repository signed by the user's own program, whose commit stops on the way: nothing of it may stay."""

    def __init__(self, tmp_path):
        self.row, self.tmp_path = Signing(tmp_path, "ssh"), tmp_path
        self.row.users_program("gpg.ssh.program", "ssh")
        self.ws = self.row.ws
        self.more = {"HOME": str(self.row.home), "SSH_AUTH_SOCK": self.row.agent_path}

    def signs_when_told(self):
        Signing._program(self.ws / "my-signer", SIGNS_WHEN_TOLD)
        os.mkfifo(self.ws / ".git" / "xwpe-test-held")

    def a_filter_of_the_staging_waits(self):
        for name, text in ACTS:
            (self.ws / name).write_text(text)
            _git(self.ws, "add", name)
        _git(self.ws, "commit", "-q", "-m", "attributes", "--no-gpg-sign")
        os.mkfifo(self.ws / "never")
        _filter_at_the_staging(self.row, 'read go < "%s"' % (self.ws / "never"))

    def stands(self):
        return _head(self.ws, self.tmp_path), (self.ws / ".git" / "index").read_bytes()

    def tell(self, s, before):
        """Call @before() while the signer waits, then let it sign."""
        held, pipe = str(self.ws / ".git" / "xwpe-test-held"), []

        def signer_reads():
            try:
                pipe.append(os.open(held, os.O_WRONLY | os.O_NONBLOCK))
            except OSError as e:
                assert e.errno == errno.ENXIO, e
                return False
            return True

        assert wait_until(s, signer_reads, 60, what="the signing"), "\n".join(s.display(drain=0))
        before()
        os.write(pipe[0], b"go\n")
        os.close(pipe[0])

    def stops(self, says, starts, at_review=None, signing=None):
        """Press c: nothing is committed, the pane @says why, and the review stands again with its keys.
        @at_review, @signing: called at that moment."""
        env, trace = _env(self.tmp_path, RUN_EDIT, self.more)
        self.ui = str(self.tmp_path / "ui.trace")
        env["XWPE_UI_TRACE"] = self.ui
        with WpeSession(str(self.row.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
            _open_review(s, trace)
            was = self.stands()
            if at_review:
                at_review()
            _press_c(s)
            if signing:
                self.tell(s, signing)
            _end_of_commit(s, trace)
            pane = " ".join(" ".join(pane_text_with_history(s, [NOT_COMMITTED, says])).split())
            _review_again(s, trace, 2)
            assert self.stands() == was, _trace_text(trace)[-800:]
            assert not (self.ws / ".git" / "index.lock").exists()
        assert _trace_text(trace).count(STARTED) == starts, _trace_text(trace)[-800:]
        assert says in pane, pane[-600:]


# @scenario SC-ai-signing-stopped-1
@pytest.mark.parametrize("waits,starts", [("signer", 2), ("filter", 1)])
def test_the_time_limit_while_the_signer_waits_commits_nothing(tmp_path, waits, starts):
    """A signer that waits for a password nobody gives: the limit ends it, and the pane says that.  The same when a
    clean filter of the staging, the start before the signer's, does not come back."""
    row = Stopped(tmp_path)
    if waits == "signer":
        row.signs_when_told()
    else:
        row.a_filter_of_the_staging_waits()
    row.more.update(gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LIMIT_S))
    row.stops(NOT_IN_TIME % gui_owner.product_option_seconds("AIToolTimeout", LIMIT_S), starts=starts)


# @scenario SC-ai-signing-stopped-2
@needs("nsenter", "fact:bind-mount")
@pytest.mark.parametrize("at_signing", [False, True], ids=["at-the-staging", "at-the-signing"])
def test_a_full_disk_of_the_project_at_a_signed_commit_commits_nothing(tmp_path, monkeypatch, at_signing):
    row = Stopped(tmp_path)
    if at_signing:
        row.signs_when_told()
    row.dir = row.ws                                # what the small disk asks a row for
    disk = SmallDisk(row, tmp_path, monkeypatch)
    row.ws = disk.dir
    try:
        if at_signing:
            row.stops(NO_ROOM, starts=2, signing=disk.fill)
        else:
            row.stops(NO_ROOM, starts=1, at_review=disk.fill)
    finally:
        disk.end()


# @scenario SC-ai-signing-stopped-3
@needs("nsenter", "fact:bind-mount")
def test_a_full_disk_where_git_works_at_a_signed_commit_commits_nothing(tmp_path, mounts, monkeypatch):
    """The disk with the editor's working folder is full, the one with the project is not."""
    row, small = Stopped(tmp_path), tmp_path / "small"
    row.signs_when_told()
    small.mkdir()
    row.dir = row.ws
    mounts.do("%s -t tmpfs -o size=8m,mode=700 tmpfs %s" % (shlex.quote(mount_program()), shlex.quote(str(small))))
    mounts.enter(row, tmp_path, monkeypatch)
    row.ws = row.dir
    row.more["TMPDIR"] = str(small)
    filler = pathlib.Path(procinfo.path_as_seen_by(mounts.holder.pid, small)) / "filler"

    def fill():
        with open(filler, "wb", buffering=0) as fh:
            while os.statvfs(filler.parent).f_bavail:
                fh.write(b"x" * 4096)

    row.stops(NO_ROOM, starts=2, signing=fill)
