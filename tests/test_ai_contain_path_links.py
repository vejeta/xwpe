"""A program on the PATH that is a link is followed only inside its own folder tree.

A folder on the user's PATH is shown to the sandboxed command, and so is what a
link in it leads to, but only when the link stays inside the tree its `bin`
folder belongs to (npm's `bin -> ../lib/node_modules`, ghcup, Homebrew).  A link
that leads anywhere else, into the home the command does not see, into another
folder in /tmp, or through a settings folder, brings nothing with it: the link
dangles, the program is not found, and the pane says once which folder to list.
A home the user listed to read is shown read-only as before, the link works, and
the places credentials are kept in stay hidden.

Hosted rows run the stand-in engine of test_ai_contain_host_home, which reports
what it could read and which `mytool` its PATH found.  Their PATH folders lie in
the row's tmp_path, a folder the hosted view empties, so the folder is shown to
the command only because it is on the PATH.  Rows for the assistant's own
commands run xwpe-contain as a lane does.  Every home is fake, made in a folder
the views do not empty, and every key a fake file in it.
"""
import os
import subprocess
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs

from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run
from test_ai_contain_face import face, workspace  # noqa: F401  (fixtures)
from wpe_driver import pane_says

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

NOTE_HEAD = "[AI] not shown to the command:"
NOTE_HOST_TAIL = "in AIHostRead to show it."
NOTE_SAID = "agent containment link note: "
LOGIN = "the user's login"            # what Run writes into ~/secret.txt
PRIV = "PRIVATE-NOTES-OF-THE-ROW"
TOKEN = "FAKE-APP-TOKEN-OF-THE-ROW"
KEY = "FAKE-SSH-KEY-OF-THE-ROW"
TOOL_OF_THE_HOME = "toolok"           # what Run's ~/.local/bin/mytool prints
SYSTEM_PATH = "/usr/local/bin:/usr/bin:/bin"


@pytest.fixture
def home(request):
    """A fake home outside the folders the views empty, with private notes, an app token and a key."""
    h = Path(os.path.realpath(home_outside_emptied(request)))
    (h / "Documents" / "priv").mkdir(parents=True)
    (h / "Documents" / "priv" / "other.txt").write_text(PRIV + "\n")
    (h / ".config" / "someapp" / "bin").mkdir(parents=True)
    (h / ".config" / "someapp" / "token").write_text(TOKEN + "\n")
    (h / ".ssh").mkdir()
    (h / ".ssh" / "id").write_text(KEY + "\n")
    return h


def _program(path, says):
    """An executable shell script at @path that prints @says."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/bin/sh\necho %s\n" % says)
    path.chmod(0o755)
    return path


def _links(folder, links):
    """The folder @folder with each name of @links a link to its target."""
    folder.mkdir(parents=True, exist_ok=True)
    for name, target in links.items():
        os.symlink(str(target), str(folder / name))
    return folder


def _path(first, home):
    """The PATH of a row: @first, then the home's own bin (Run's mytool), then the system."""
    return "%s:%s:%s" % (first, home / ".local" / "bin", SYSTEM_PATH)


def _refused(answer):
    """Was the read refused (the file is not there)?"""
    return isinstance(answer, str) and answer.startswith("ERR:")


def _hosted(tmp_path, home, first, reads=(), writes=(), config=None, turns=1, needles=()):
    """The hosted command with @first ahead on its PATH, asked to read @reads and write into @writes;
    the pane is read until the note's words and @needles are found."""
    run = Run(tmp_path, home=home, probes={"read": [str(p) for p in reads], "write": [str(p) for p in writes]},
              env_more={"PATH": _path(first, home)}, config=config, turns=turns,
              needles=[NOTE_HEAD, NOTE_HOST_TAIL] + list(needles))
    assert run.report, "the hosted command never ran:\n" + run.pane
    return run


def _notes_said(run):
    """How many times the pane said which PATH link folders were left out."""
    trace = run.ws / "ai.trace"
    return trace.read_text(errors="replace").count(NOTE_SAID) if trace.exists() else 0


def _e7(tmp_path, home):
    """The links of the finding, in a PATH folder of its own in the emptied /tmp: a file of the home, a
    program among private notes (named like the tool the engine runs), a program in a settings folder."""
    _program(home / "Documents" / "priv" / "mytool", "privtool")
    _program(home / ".config" / "someapp" / "bin" / "ct", "cttool")
    return _links(tmp_path / "p", {"peek": home / "secret.txt",
                                   "mytool": home / "Documents" / "priv" / "mytool",
                                   "ct": home / ".config" / "someapp" / "bin" / "ct"})


# @scenario SC-ai-contain-path-link-e7
def test_links_in_a_path_folder_outside_the_home_show_nothing_of_the_home(tmp_path, home):
    folder = _e7(tmp_path, home)
    reads = [home / "secret.txt", home / "Documents" / "priv" / "other.txt", home / ".config" / "someapp" / "token"]
    run = _hosted(tmp_path, home, folder, reads=reads)
    for probe in reads:
        assert _refused(run.report["read"][str(probe)]), \
            "a PATH link showed a file of the home the user did not list, %s: %s" % (probe, run.report["read"])
    assert run.report["tool"] == TOOL_OF_THE_HOME, \
        "the link into the private folder ran instead of dangling: %s" % run.report["tool"]


# @scenario SC-ai-contain-path-link-note
def test_what_was_not_shown_is_said_once_in_the_pane(tmp_path, home):
    _program(home / "Documents" / "priv" / "mytool", "privtool")
    folder = _links(tmp_path / "p", {"mytool": home / "Documents" / "priv" / "mytool"})
    named = str(home / "Documents" / "priv") + " (PATH link mytool)"
    run = _hosted(tmp_path, home, folder, turns=2, needles=[named])
    trace = (run.ws / "ai.trace").read_text(errors="replace")
    assert NOTE_HEAD in trace and NOTE_HOST_TAIL in trace and named in trace, trace[-1500:]
    assert NOTE_HEAD not in run.pane, "the pane speaks of programs nobody asked for:\n" + run.pane
    assert _notes_said(run) == 1, "the note was said %d times in one session" % _notes_said(run)


# @scenario SC-ai-contain-path-link-home-listed
def test_a_home_listed_to_read_shows_a_link_target_read_only_and_keeps_credentials_hidden(tmp_path, home):
    _program(home / "Documents" / "priv" / "mytool", "privtool")
    folder = _links(tmp_path / "p", {"mytool": home / "Documents" / "priv" / "mytool", "key": home / ".ssh" / "id"})
    priv = home / "Documents" / "priv"
    run = _hosted(tmp_path, home, folder, reads=[home / "secret.txt", priv / "other.txt", home / ".ssh" / "id"],
                  writes=[priv], config=["AIHostRead : %s" % home])
    assert run.report["tool"] == "privtool", "a link into the listed home did not run: %s" % run.report
    assert run.report["read"][str(priv / "other.txt")].strip() == PRIV, run.report["read"]
    assert run.report["read"][str(home / "secret.txt")].strip() == LOGIN, run.report["read"]
    assert _refused(run.report["read"][str(home / ".ssh" / "id")]), \
        "a credential place was read through the listed home: %s" % run.report["read"]
    assert run.report["write"][str(priv)] == "ERR:EROFS", "the listed home was writable: %s" % run.report["write"]
    assert _notes_said(run) == 0, "the pane said a shown folder was not shown:\n" + run.pane


# @scenario SC-ai-contain-path-link-chain
def test_a_chain_of_links_is_judged_where_its_last_link_leads(tmp_path, home):
    _program(home / "Documents" / "priv" / "mytool", "privtool")
    tree = tmp_path / "t"
    _links(tree / "lib", {"mytool": home / "Documents" / "priv" / "mytool"})
    folder = _links(tree / "bin", {"mytool": Path("..") / "lib" / "mytool"})
    run = _hosted(tmp_path, home, folder, reads=[home / "Documents" / "priv" / "other.txt"])
    assert _refused(run.report["read"][str(home / "Documents" / "priv" / "other.txt")]), \
        "a chain of links that leaves its tree showed the folder it ends in: %s" % run.report["read"]
    assert run.report["tool"] == TOOL_OF_THE_HOME, "the chain's last target ran: %s" % run.report["tool"]


# @scenario SC-ai-contain-path-link-credential
def test_a_link_to_a_credential_place_is_not_shown_and_never_offered(tmp_path, home):
    folder = _links(tmp_path / "p", {"key": home / ".ssh" / "id"})
    run = _hosted(tmp_path, home, folder, reads=[home / ".ssh" / "id"])
    assert _refused(run.report["read"][str(home / ".ssh" / "id")]), run.report["read"]
    assert _notes_said(run) == 0, "the pane offered a credential place to list:\n" + run.pane


# @scenario SC-ai-contain-path-link-tmp
def test_a_link_to_a_socket_folder_in_tmp_is_not_followed(tmp_path, home):
    agent = tmp_path / "agent-dir"
    agent.mkdir()
    (agent / "sock").write_text("SOCK\n")
    folder = _links(tmp_path / "q" / "bin", {"a": agent / "sock"})
    run = _hosted(tmp_path, home, folder, reads=[agent / "sock"])
    assert _refused(run.report["read"][str(agent / "sock")]), \
        "a link into another folder of /tmp showed it: %s" % run.report["read"]


# @scenario SC-ai-contain-path-link-home-bin
def test_a_link_from_a_bin_folder_in_the_home_into_the_home_shows_nothing(tmp_path, home):
    build = home / "src" / "t" / "build"
    _program(build / "mytool", "srctool")
    (build / "x.txt").write_text("BUILD-OUTPUT\n")
    folder = _links(home / "bin", {"mytool": build / "mytool"})
    named = str(build) + " (PATH link mytool)"
    run = _hosted(tmp_path, home, folder, reads=[build / "x.txt"], needles=[named])
    assert _refused(run.report["read"][str(build / "x.txt")]), \
        "~/bin's link showed a folder of the home: %s" % run.report["read"]
    assert run.report["tool"] == TOOL_OF_THE_HOME, run.report["tool"]
    trace = (run.ws / "ai.trace").read_text(errors="replace")
    assert NOTE_HEAD in trace and named in trace and NOTE_HOST_TAIL in trace, trace[-1500:]
    assert NOTE_HEAD not in run.pane, run.pane


def _npm_global(home):
    """npm's layout under a prefix in the home: bin/mytool -> ../lib/node_modules/x/bin/x.js, and a
    file of the prefix outside the package."""
    prefix = home / ".npm-global"
    _program(prefix / "lib" / "node_modules" / "x" / "bin" / "x.js", "npmok")
    (prefix / "etc").mkdir()
    (prefix / "etc" / "npmrc.txt").write_text("NPMRC\n")
    _links(prefix / "bin", {"mytool": Path("..") / "lib" / "node_modules" / "x" / "bin" / "x.js"})
    return prefix


# @scenario SC-ai-contain-path-link-own-tree
def test_a_link_into_its_own_install_tree_still_runs(tmp_path, home):
    prefix = _npm_global(home)
    run = _hosted(tmp_path, home, prefix / "bin", reads=[prefix / "etc" / "npmrc.txt"])
    assert run.report["tool"] == "npmok", "a tool's link into its own tree did not run: %s" % run.report
    assert _refused(run.report["read"][str(prefix / "etc" / "npmrc.txt")]), run.report["read"]
    assert _notes_said(run) == 0, run.pane


def _face_env(home, first):
    """The lane's environment: the fake home, its settings folder, and @first ahead on the PATH."""
    return {"HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"), "PATH": "%s:/usr/bin:/bin" % first}


def _face_run(face, workspace, home, first, script):  # noqa: F811
    """@script run by /bin/sh as the assistant's own command, with @first on its PATH."""
    return face(["--workspace", str(workspace), "--", "/bin/sh", "-c", script], env=_face_env(home, first))


# @scenario SC-ai-contain-path-link-face
def test_the_same_links_show_nothing_to_the_assistants_own_command(face, workspace, home, request):  # noqa: F811
    _program(home / "Documents" / "priv" / "tool2", "privtool")
    folder = _links(Path(os.path.realpath(home_outside_emptied(request))) / "s" / "bin",
                    {"tool2": home / "Documents" / "priv" / "tool2", "peek": home / "secret.txt"})
    (home / "secret.txt").write_text(LOGIN + "\n")
    done = _face_run(face, workspace, home, folder,
                     "cat %s %s; tool2" % (home / "Documents" / "priv" / "other.txt", home / "secret.txt"))
    assert PRIV not in done.stdout and LOGIN not in done.stdout, \
        "a PATH link showed the home to the assistant's command: " + done.stdout
    assert "privtool" not in done.stdout, done.stdout + done.stderr


# @scenario SC-ai-contain-path-link-settings
def test_a_link_does_not_cross_into_a_settings_folder(face, workspace, home):  # noqa: F811
    share = home / ".local" / "share" / "someapp"
    _program(share / "x", "xtool")
    (share / "token").write_text(TOKEN + "\n")
    local_bin = _links(home / ".local" / "bin", {"x": share / "x"})
    vendor = home / ".config" / "composer" / "vendor"
    _program(vendor / "pkg" / "bin" / "y", "ytool")
    vendor_bin = _links(vendor / "bin", {"y": Path("..") / "pkg" / "bin" / "y"})
    done = _face_run(face, workspace, home, "%s:%s" % (local_bin, vendor_bin), "cat %s; y" % (share / "token"))
    assert TOKEN not in done.stdout, "a link crossed ~/.local/share and showed a token: " + done.stdout
    assert "ytool" in done.stdout, "a link inside a tree that lies in the settings folder did not run: " + \
        done.stdout + done.stderr


# @scenario SC-ai-contain-path-link-own-tree-face
def test_a_link_into_its_own_install_tree_runs_for_the_assistants_command_too(face, workspace, home):  # noqa: F811
    prefix = _npm_global(home)
    done = _face_run(face, workspace, home, prefix / "bin", "mytool; cat %s" % (prefix / "etc" / "npmrc.txt"))
    assert "npmok" in done.stdout, done.stdout + done.stderr
    assert "NPMRC" not in done.stdout, "the prefix outside the package was shown: " + done.stdout


def _links_to_their_tree(home, local=True):
    """`up -> ..` in bin folders of the home: ~/.npm-global/bin (its tree holds npm's settings),
    ~/Documents/bin and, with @local, ~/.local/bin (its tree holds ~/.local/share); a secret beside
    each.  The hosted rows leave ~/.local/bin to Run, whose tool lives there."""
    prefix = _npm_global(home)
    (home / "Documents" / "top.txt").write_text(PRIV + "\n")
    folders = [_links(prefix / "bin", {"up": Path("..")}), _links(home / "Documents" / "bin", {"up": Path("..")})]
    secrets = [prefix / "etc" / "npmrc.txt", home / "Documents" / "top.txt"]
    if local:
        share = home / ".local" / "share" / "someapp"
        share.mkdir(parents=True)
        (share / "token").write_text(TOKEN + "\n")
        folders.append(_links(home / ".local" / "bin", {"up": Path("..")}))
        secrets.append(share / "token")
    return folders, secrets


# @scenario SC-ai-contain-path-link-tree-whole
def test_a_link_to_its_own_tree_shows_no_more_than_the_gate_allows(face, workspace, home):  # noqa: F811
    folders, secrets = _links_to_their_tree(home)
    done = _face_run(face, workspace, home, ":".join(str(f) for f in folders),
                     "; ".join("cat %s" % s for s in secrets))
    for needle in (TOKEN, "NPMRC", PRIV):
        assert needle not in done.stdout, "a link to its own tree showed the tree whole: " + done.stdout


# @scenario SC-ai-contain-path-link-tree-whole-hosted
def test_a_link_to_its_own_tree_shows_no_more_than_the_gate_allows_to_the_hosted_command(tmp_path, home):
    folders, secrets = _links_to_their_tree(home, local=False)
    run = Run(tmp_path, home=home, probes={"read": [str(s) for s in secrets], "write": []},
              env_more={"PATH": "%s:%s" % (":".join(str(f) for f in folders), _path(tmp_path, home))})
    assert run.report, "the hosted command never ran:\n" + run.pane
    for probe in secrets:
        assert _refused(run.report["read"][str(probe)]), \
            "a link to its own tree showed the tree whole, %s: %s" % (probe, run.report["read"])


# @scenario SC-ai-contain-path-link-settings-tree
def test_a_bin_folder_whose_tree_is_a_settings_folder_shows_nothing_through_its_links(face, workspace, home):  # noqa: F811
    _program(home / ".config" / "someapp" / "x", "cfgtool")
    folder = _links(home / ".config" / "bin", {"x": Path("..") / "someapp" / "x"})
    done = _face_run(face, workspace, home, folder, "cat %s; x" % (home / ".config" / "someapp" / "token"))
    assert TOKEN not in done.stdout, "a link from ~/.config/bin showed a settings folder: " + done.stdout
    assert "cfgtool" not in done.stdout, done.stdout


PACKAGES = 2000          # the finding's count: with a place for each, bubblewrap refused the line


def _package_store(base, count):
    """A package manager's tree: base/Cellar/pkgNNNN/bin/prog, a program that says its number, and in base/bin a
    link to it for each of @count packages.  Return the PATH folder."""
    for number in range(count):
        _program(base / "Cellar" / ("pkg%04d" % number) / "bin" / "prog", "package%04d" % number)
    return _links(base / "bin", {"pkg%04d" % number: base / "Cellar" / ("pkg%04d" % number) / "bin" / "prog"
                                 for number in range(count)})


# @scenario SC-ai-contain-many-packages-face
def test_a_command_and_git_start_with_two_thousand_packages_on_the_path(face, workspace, home, request):  # noqa: F811
    """Each package was a place of its own, and past about three thousand places bubblewrap refused the line: no
    command of the assistant started.  The links into one store of packages show the store once."""
    folder = _package_store(Path(os.path.realpath(home_outside_emptied(request))) / "brew", PACKAGES)
    done = _face_run(face, workspace, home, folder, "pkg0007; pkg1999; git --version")
    assert "package0007" in done.stdout and "package1999" in done.stdout, \
        "a command did not start with %d packages on the PATH: %s" % (PACKAGES, done.stdout + done.stderr)
    assert "git version" in done.stdout, "git did not run in that command: " + done.stdout + done.stderr
