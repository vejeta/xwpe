"""Which program signs the commit `c` makes, and what it is shown.

A signing program the user named (his own or the system's settings), or none
named, signs as in his shell.  One the repository's own settings name is asked
about once, before the commit: it could use his keys while it runs.

Every signing program, agent socket and gpg folder here is a stand-in the row
writes in its own folder.  A stand-in puts into the signature whether it saw
the agent, so the commit object says it.
"""
import socket

import pytest
from host_tools import needs
from wpe_driver import (WpeSession, ALT, expect_trace, wait_question_readable, wait_trace,
                        pane_text_with_history, wait_screen)
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _repo
from test_ai_contain_round13 import _head
from test_ai_contain_d185_commit import (RUN_EDIT, COMMIT_ENDS, _env, _open_review, _press_c,
                                         _end_of_commit, _out, _review_again)

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ASKED = "changeset signing asked"
QUESTION_HEAD = "names its own program to sign commits"
REFUSED_SAID = "not committed: you did not let this repository's program sign"
STOPPED_SAID = "commit stopped, nothing was committed"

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

    def commit(self, answer=None, more=None):
        """Run the edit, press c, give @answer to the question if it comes; what the row asserts on."""
        env = {"HOME": str(self.home), "SSH_AUTH_SOCK": self.agent_path}
        env.update(more or {})
        env, trace = _env(self.tmp_path, RUN_EDIT, env)
        before = _head(self.ws, self.tmp_path)
        out = {}
        with WpeSession(str(self.ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
            _open_review(s, trace)
            _press_c(s)
            assert wait_trace(s, trace, ASKED, 30) or wait_trace(s, trace, COMMIT_ENDS, 30), _trace_text(trace)[-800:]
            if ASKED in _trace_text(trace):
                wait_question_readable(s, trace)
                out["box"] = " ".join(" ".join(s.display(drain=0)).split())
                assert answer, "a question came that the row does not expect:\n" + out["box"]
                s.key(answer, delay=0.8)
            _end_of_commit(s, trace)
            out["pane"] = " ".join(pane_text_with_history(s, [REFUSED_SAID])) if answer == "\x1b" else ""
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
