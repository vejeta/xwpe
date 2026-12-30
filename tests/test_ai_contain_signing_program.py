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
                        pane_text_with_history)
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _repo
from test_ai_contain_round13 import _head
from test_ai_contain_d185_commit import (RUN_EDIT, COMMIT_ENDS, _env, _open_review, _press_c,
                                         _end_of_commit, _out)

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ASKED = "changeset signing asked"
QUESTION_HEAD = "names its own program to sign commits"
REFUSED_SAID = "not committed: you did not let this repository's program sign"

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
            out["pane"] = pane_text_with_history(s, [REFUSED_SAID]) if answer == "\x1b" else []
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
