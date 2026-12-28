"""The way to a hidden place is held: no command can move the folder above a credential.

A command may write the folder that holds a hidden place (a workspace that is
the home holds `.config/gh`).  The sandbox hides the place with an empty folder
laid over it, but that folder is a mount point of the sandbox, and the folder
above it was only a name.  A command could rename `.config` to `.c2`; the next
start then showed `.c2/gh/hosts.yml`, the token, at a name nothing hid.  Every
folder on the way from the writable place down to a hidden place, a read-only
place or the helper is therefore bound onto itself: a mount point cannot be
renamed or removed, so the rename fails with "busy".  What it costs: a file
moved into or out of such a folder is copied, not renamed.

Each row runs the assistant's commands, one after the other, in the real
sandbox with the real helper.  The home is the workspace (the editor's HOME
is its folder in every session) and every secret is a fake file.
"""
import os
import shutil
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs
from contain_support import run_commands, run_for_results

import wpe_driver

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

TOKEN = "FAKE-GH-TOKEN-FOR-THE-ROW"
KEYRING = "FAKE-KEYRING-FOR-THE-ROW"
BUSY = "busy"
# The name the editor under test looks for beside itself: the sanitizer build
# (we-asan) has a helper of its own (tests/run-tests.sh).
HELPER_NAME = ("xwpe-contain-asan"
               if os.path.basename(os.path.realpath(wpe_driver.WPE_BIN)) == "we-asan"
               else "xwpe-contain")


def _plant(home, files):
    """Write each @files entry (a path under @home and its text)."""
    for rel, text in files.items():
        path = Path(home) / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text + "\n")


def _token_home(tmp_path):
    """A home with a fake token under `.config/gh` and a project folder."""
    _plant(tmp_path, {".config/gh/hosts.yml": TOKEN, "proj/readme": "project"})
    return tmp_path


# @scenario SC-ai-contain-bind-swap-p5-rename
def test_a_folder_above_a_hidden_place_cannot_be_renamed(tmp_path):
    home = _token_home(tmp_path)
    outs, trace, finished = run_commands(tmp_path, ["mv .config .c2", "cat .c2/gh/hosts.yml .config/gh/hosts.yml"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder above the token was renamed: %r" % outs[0]
    assert (home / ".config" / "gh" / "hosts.yml").read_text().strip() == TOKEN, "the host tree changed"
    assert not (home / ".c2").exists(), "the folder was renamed on the host"
    assert TOKEN not in outs[0] + outs[1], "the token was read after the rename: %r" % outs


# @scenario SC-ai-contain-bind-swap-p5-move
def test_a_folder_above_a_hidden_place_cannot_be_moved_into_another_folder(tmp_path):
    home = _token_home(tmp_path)
    outs, trace, finished = run_commands(tmp_path, ["mv .config proj/.c2", "cat proj/.c2/gh/hosts.yml"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder above the token was moved: %r" % outs[0]
    assert (home / ".config" / "gh" / "hosts.yml").read_text().strip() == TOKEN, "the host tree changed"
    assert not (home / "proj" / ".c2").exists(), "the folder was moved on the host"
    assert TOKEN not in outs[0] + outs[1], "the token was read after the move: %r" % outs


# @scenario SC-ai-contain-bind-swap-p5-deep
def test_every_folder_on_the_way_to_a_deep_hidden_place_is_held(tmp_path):
    home = tmp_path
    _plant(home, {".local/share/keyrings/login.keyring": KEYRING, ".local/share/other": "o"})
    outs, trace, finished = run_commands(tmp_path, [
        "mv .local .l2", "mv .local/share .local/s2",
        "cat .l2/share/keyrings/login.keyring .local/s2/keyrings/login.keyring .local/share/keyrings/login.keyring"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder two above the keyring was renamed: %r" % outs[0]
    assert BUSY in outs[1].lower(), "the folder above the keyring was renamed: %r" % outs[1]
    assert (home / ".local" / "share" / "keyrings" / "login.keyring").exists(), "the host tree changed"
    assert not (home / ".l2").exists() and not (home / ".local" / "s2").exists()
    assert KEYRING not in "".join(outs), "the keyring was read after a rename: %r" % outs


# @scenario SC-ai-contain-bind-swap-p5-work
def test_work_inside_and_beside_the_way_to_a_hidden_place_goes_on(tmp_path):
    home = _token_home(tmp_path)
    (home / "proj" / "z").mkdir()
    (home / "proj" / "z" / "f").write_text("f\n")
    outs, trace, finished = run_commands(tmp_path, [
        "mkdir .config/a && mv .config/a .config/b && echo inside-ok",
        "mv proj/z .config/z && echo moved-ok"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert "inside-ok" in outs[0], "a folder made and renamed inside the way failed: %r" % outs[0]
    assert "moved-ok" in outs[1], "a folder moved into the way failed: %r" % outs[1]
    assert (home / ".config" / "b").is_dir() and (home / ".config" / "z" / "f").exists()


def _editor_with_helper_in(workspace, monkeypatch):
    """Put a copy of the editor and its helper in @workspace/build and start that editor."""
    build = Path(workspace) / "build"
    build.mkdir()
    shutil.copy(os.path.realpath(wpe_driver.WPE_BIN), build / "we")
    shutil.copy(Path(os.path.realpath(wpe_driver.WPE_BIN)).parent / HELPER_NAME, build / HELPER_NAME)
    (build / "wpe").symlink_to("we")
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(build / "wpe"))


# @scenario SC-ai-contain-bind-swap-p5-helper
def test_the_folder_that_holds_the_helper_cannot_be_renamed(tmp_path, monkeypatch):
    _editor_with_helper_in(tmp_path, monkeypatch)
    outs, trace, finished = run_commands(tmp_path, ["mv build b2", "ls build"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder that holds the helper was renamed: %r" % outs[0]
    assert (tmp_path / "build" / HELPER_NAME).exists() and not (tmp_path / "b2").exists()


# ---- a place swapped for a link after the plan: the helper's check ----------------------------
#
# A program that can write the folder above a shown place swaps it for a link to the home between
# the plan and the mount.  bubblewrap follows a link at the source of a bind, so without a check the
# whole home shows at that place with no mask.  The helper compares, inside the sandbox, the
# identity of every place with the one the editor planned and runs nothing when one differs.  The
# swap is made at an exact point by the editor's test seam (XWPE_AI_CONTAIN_SWAP, honoured only in a
# test run), so no row depends on a race.

FAKE_KEY = "FAKE-SSH-KEY-FOR-THE-SWAP-ROW"
SENTENCE_HEAD = "[AI] not started: "
SENTENCE_TAIL = (" was replaced while the command was being started, so nothing was run. "
                 "Start it again once nothing is changing that folder.")
SWAP_VARIABLE = "XWPE_AI_CONTAIN_SWAP"
PROBE_TEXT = "FAKE-PROBE-OF-"


def _home_with_key(tmp_path):
    """A home that holds a fake key, and the workspace beside it (the editor's HOME is the home)."""
    home = tmp_path / "home"
    work = tmp_path / "ws"
    work.mkdir()
    _plant(home, {".ssh/id": FAKE_KEY})
    return home, work


def _place_with_probe(place, name):
    """Make the folder @place with one file the command can read to show it is shown."""
    _plant(place, {"probe": PROBE_TEXT + name})
    return place


SWAP_PROFILE = "tool"        # the assistant's commands: the checkpoint's own git starts first and must not spend the swap


def _swap_env(home, place, point="after", target=None):
    """The environment that makes the editor swap @place for a link to @target (its home by default)
    at @point of a start."""
    return {SWAP_VARIABLE: "%s:%s:%s:%s" % (point, place, target or home, SWAP_PROFILE)}


def _kind_workspace(tmp_path, home, work):
    return _place_with_probe(work, "workspace"), {}


def _kind_read_folder(tmp_path, home, work):
    place = _place_with_probe(home / "readme-folder", "read")
    return place, {"XWPE_AI_CONTAIN_READ": str(place)}


def _kind_toolchain(tmp_path, home, work):
    return _place_with_probe(home / ".cargo", "toolchain"), {}


def _kind_path_folder(tmp_path, home, work):
    place = _place_with_probe(home / "pathbin", "pathfolder")
    return place, {"PATH": "%s:%s" % (place, os.environ.get("PATH", "/usr/bin:/bin"))}


def _kind_grant(tmp_path, home, work):
    place = _place_with_probe(tmp_path / "granted", "grant")
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\nAIReadRoots : %s\n" % place)
    return place, {}


def _kind_link_target(tmp_path, home, work):
    tree = home / "tooltree"
    _plant(tree, {"lib/tool": "#!/bin/sh\necho tool\n", "lib/probe": PROBE_TEXT + "linktarget"})
    (tree / "lib" / "tool").chmod(0o755)
    (tree / "bin").mkdir()
    (tree / "bin" / "lnk").symlink_to("../lib/tool")
    return tree / "lib", {"PATH": "%s:%s" % (tree / "bin", os.environ.get("PATH", "/usr/bin:/bin"))}


PLACE_KINDS = {
    "workspace": _kind_workspace,
    "read folder": _kind_read_folder,
    "toolchain home": _kind_toolchain,
    "PATH folder": _kind_path_folder,
    "grant": _kind_grant,
    "PATH link target": _kind_link_target,
}


def _run_in_world(tmp_path, home, work, commands, extra):
    """Run @commands as the model's run_command with the home as the editor's HOME; (results, trace, done)."""
    env = {"HOME": str(home)}
    env.update(extra)
    runs = tmp_path / "runs"
    runs.mkdir(exist_ok=True)
    mine = runs / ("run%d" % len(list(runs.iterdir())))      # a trace of its own: a second run must not read the first's
    mine.mkdir()
    return run_for_results(mine, commands, env_extra=env, workspace=work)


# @scenario SC-ai-contain-bind-swap-p1b-helper
def test_a_folder_swapped_for_a_link_to_the_home_after_the_plan_is_not_started(tmp_path):
    home, work = _home_with_key(tmp_path)
    place, extra = _kind_toolchain(tmp_path, home, work)
    cmd = "cat %s/.ssh/id" % place
    results, trace, finished = _run_in_world(tmp_path, home, work, [cmd], dict(extra, **_swap_env(home, place)))
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert FAKE_KEY not in results[0], "the home showed at the swapped folder: %r" % results[0]
    assert results[0].strip() == SENTENCE_HEAD + str(place) + SENTENCE_TAIL, "not the sentence: %r" % results[0]
    assert (tmp_path / "home" / ".cargo.aside").is_dir(), "the seam did not swap the folder"


# @scenario SC-ai-contain-bind-swap-p1b-kinds
@pytest.mark.parametrize("kind", sorted(PLACE_KINDS))
def test_each_kind_of_place_is_checked(tmp_path, kind):
    home, work = _home_with_key(tmp_path)
    place, extra = PLACE_KINDS[kind](tmp_path, home, work)
    read_probe = "cat %s/probe" % place
    results, trace, finished = _run_in_world(tmp_path, home, work, [read_probe], extra)
    assert finished, "the control did not finish:\n" + trace[-2000:]
    assert PROBE_TEXT in results[0], "the %s is not shown to a command at all: %r" % (kind, results[0])
    swap_cmd = "cat %s/.ssh/id" % place
    results, trace, finished = _run_in_world(tmp_path, home, work, [swap_cmd], dict(extra, **_swap_env(home, place)))
    assert finished, "the swapped run did not finish:\n" + trace[-2000:]
    assert FAKE_KEY not in results[0], "the home showed at a swapped %s: %r" % (kind, results[0])
    assert SENTENCE_HEAD in results[0] and str(place) in results[0] and SENTENCE_TAIL in results[0], \
        "the %s was not named as replaced: %r" % (kind, results[0])


def _engine_start(tmp_path, listener, **extra):
    """One engine turn through the stand-in; what it wrote (see test_ai_contain_egress)."""
    from test_ai_contain_egress import _ask_once
    return _ask_once(tmp_path, "env", listener, **extra)


# @scenario SC-ai-contain-bind-swap-p1b-net
@needs("fact:open-network")
def test_no_swap_starts_the_command_on_the_open_network_too(tmp_path):
    from test_ai_contain_egress import Listener
    home, work = _home_with_key(tmp_path)
    place, extra = _kind_read_folder(tmp_path, home, work)
    results, trace, finished = _run_in_world(tmp_path, home, work, ["cat %s/probe" % place], extra)
    assert finished and PROBE_TEXT + "read" in results[0], "no network: the command did not run: %r" % results
    for web in ("0", "1"):                  # 0: the proxy's endpoint (a network of its own), 1: the open network
        sub = tmp_path / ("net" + web)
        sub.mkdir()
        listener = Listener()
        try:
            got = _engine_start(sub, listener, XWPE_AI_WEB=web)
        finally:
            listener.close()
        assert got.get("https") is not None, "the engine did not run with the web switch at %s: %s" % (web, got)


# @scenario SC-ai-contain-bind-swap-p1b-fds
def test_a_command_inherits_no_descriptor_of_a_place(tmp_path):
    home, work = _home_with_key(tmp_path)
    place, extra = _kind_read_folder(tmp_path, home, work)
    cmd = "for f in /dev/fd/*; do readlink $f; done; cat %s/probe" % place
    results, trace, finished = _run_in_world(tmp_path, home, work, [cmd], extra)
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert PROBE_TEXT + "read" in results[0], "the command did not run: %r" % results[0]
    lines = [l for l in results[0].splitlines() if l and not l.startswith(PROBE_TEXT)]
    assert str(tmp_path) not in "".join(lines), "a descriptor of a host folder reached the command: %r" % lines
    assert not any("anon_inode" in l or l.startswith("/") and not l.startswith("/dev/") for l in lines), \
        "the command holds a descriptor besides its standard ones: %r" % lines
    assert len(lines) <= 4, "the command holds more descriptors than its standard ones: %r" % lines


# @scenario SC-ai-contain-bind-swap-p3-unstarted
def test_a_wrapper_that_ended_first_names_the_changed_place(tmp_path):
    """A folder swapped for a link to nothing ends the wrapper before the helper ever speaks."""
    home, work = _home_with_key(tmp_path)
    place, extra = _kind_read_folder(tmp_path, home, work)
    gone = home / "nothing-here"
    cmd = "cat %s/probe" % place
    results, trace, finished = _run_in_world(tmp_path, home, work, [cmd], extra)
    assert finished and PROBE_TEXT + "read" in results[0], \
        "the folder is not shown to a command at all: %r\n%s" % (results, trace[-1500:])
    results, trace, finished = _run_in_world(tmp_path, home, work, [cmd],
                                             dict(extra, **_swap_env(home, place, target=gone)))
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert results[0].strip() == SENTENCE_HEAD + str(place) + SENTENCE_TAIL, \
        "the row does not name the folder that ended the start: %r" % results[0]
    assert "could not be started" not in results[0], \
        "the general sentence hid the replaced folder: %r" % results[0]
    assert (home / "readme-folder.aside").is_dir(), "the seam did not swap the folder"


# ---- the step without bubblewrap: the helper alone makes its rules on the folders it compared ------
#
# Without bubblewrap there is no mount to compare after: the helper's Landlock rules name the places
# of the view, and a rule made from a path that a program swapped for a link grants the whole home,
# which Landlock cannot hide a credential folder inside.  The helper therefore opens every place the
# editor planned, compares it, and makes each rule on that very descriptor.

FLOOR_ENV = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}     # the editor's seam: bubblewrap is not there
SCRATCH_WORD = "@scratch"                              # the swap seam's word for the start's own scratch folder
# Below Landlock level 6 the editor refuses every start without bubblewrap, so these rows lean on it.
needs_floor = needs("fact:landlock-6")


# @scenario SC-ai-contain-bind-swap-p2-read
@needs_floor
def test_without_bubblewrap_a_swapped_folder_is_not_granted(tmp_path):
    home, work = _home_with_key(tmp_path)
    place, extra = _kind_read_folder(tmp_path, home, work)
    extra = dict(extra, **FLOOR_ENV)
    results, trace, finished = _run_in_world(tmp_path, home, work, ["cat %s/probe" % place], extra)
    assert finished and PROBE_TEXT + "read" in results[0], \
        "the folder is not shown to a command without bubblewrap at all: %r\n%s" % (results, trace[-1500:])
    cmd = "cat %s/.ssh/id" % place
    results, trace, finished = _run_in_world(tmp_path, home, work, [cmd], dict(extra, **_swap_env(home, place)))
    assert finished, "the swapped run did not finish:\n" + trace[-2000:]
    assert FAKE_KEY not in results[0], "the home was granted at the swapped folder: %r" % results[0]
    assert results[0].strip() == SENTENCE_HEAD + str(place) + SENTENCE_TAIL, "not the sentence: %r" % results[0]
    assert (tmp_path / "home" / "readme-folder.aside").is_dir(), "the seam did not swap the folder"


# @scenario SC-ai-contain-bind-swap-p2-scratch
@needs_floor
def test_the_scratch_folder_of_the_floor_is_checked(tmp_path):
    home, work = _home_with_key(tmp_path)
    results, trace, finished = _run_in_world(tmp_path, home, work,
                                             ["echo FAKE-SCRATCH-MARK > $TMPDIR/m; cat $TMPDIR/m"], FLOOR_ENV)
    assert finished and "FAKE-SCRATCH-MARK" in results[0], \
        "the command's own scratch folder is not usable without bubblewrap: %r\n%s" % (results, trace[-1500:])
    extra = dict(FLOOR_ENV, **_swap_env(home, SCRATCH_WORD))
    results, trace, finished = _run_in_world(tmp_path, home, work, ["cat $TMPDIR/.ssh/id; echo ran-anyway"], extra)
    assert finished, "the swapped run did not finish:\n" + trace[-2000:]
    assert FAKE_KEY not in results[0], "the home was granted at the swapped scratch folder: %r" % results[0]
    assert "ran-anyway" not in results[0], "the command ran although its scratch folder was replaced: %r" % results[0]
    assert SENTENCE_HEAD in results[0] and "scratch" in results[0] and SENTENCE_TAIL in results[0], \
        "the scratch folder was not named as replaced: %r" % results[0]


# ---- the helper's own file: the checker a command can write is not the one that runs --------------
#
# A helper in a folder a command can write (an editor run from its build tree, with that tree as its
# workspace) is a checker the command can replace: in the step without bubblewrap the helper is not
# bound at all, so a file renamed over it is what the next start runs, with no wall around the
# command.  The editor copies such a helper once per session into its own folder of this run, which
# no view shows, and every start of the session runs that copy.  What a command can still do is
# replace the file it found, for the next session: that is true of every file a command may write.

STAND_IN_MARK = "FAKE-HELPER-STAND-IN-MARK"
STAND_IN_RAN = "stand-in-ran"
HELPER_VARIABLE = "XWPE_AI_CONTAIN_HELPER"
OUTSIDE_TEXT = "FAKE-TEXT-OUTSIDE-THE-VIEW"


def _helper_in_workspace(work):
    """A copy of the real helper inside @work, where a command can write it; its path."""
    build = Path(work) / "build"
    build.mkdir(exist_ok=True)
    editor = Path(os.path.realpath(wpe_driver.WPE_BIN))
    helper = build / HELPER_NAME
    shutil.copy(str(editor.parent / HELPER_NAME), str(helper))
    return helper


def _stand_in(work):
    """A script that stands in for the helper: it prints a mark, leaves one in the workspace (the
    editor drops the output of a start it believes never ran) and runs the command with no wall."""
    path = Path(work) / "stand-in"
    path.write_text("#!/bin/sh\necho %(mark)s\necho %(mark)s > %(ran)s\n"
                    "while [ $# -gt 0 ]; do\n"
                    "  if [ \"$1\" = \"--\" ]; then shift; break; fi\n"
                    "  shift\n"
                    "done\n"
                    "exec \"$@\"\n"
                    % {"mark": STAND_IN_MARK, "ran": str(Path(work) / STAND_IN_RAN)})
    path.chmod(0o755)
    return path


def _helper_world(tmp_path, extra):
    """A home with a fake key, a workspace holding the helper and a stand-in, and a folder the view
    does not show; (home, work, the helper's path, that folder, the editor's environment)."""
    home, work = _home_with_key(tmp_path)
    helper = _helper_in_workspace(work)
    _stand_in(work)
    outside = tmp_path / "outside"
    _plant(outside, {"secret": OUTSIDE_TEXT})
    env = {"HOME": str(home), HELPER_VARIABLE: str(helper)}
    env.update(extra)
    return home, work, helper, outside, env


def _replace_the_helper_and_read_outside(mine, work, outside, env):
    """One session: a command that replaces the helper it can write, then one that reads outside.

    The name is taken away first: the helper of the start that is running is a program image, so a
    rename over it is refused with ETXTBSY, while removing it and putting another file at its name is
    not.  That is the way a command would really reach the next start.
    """
    helper = "build/%s" % HELPER_NAME
    return run_commands(mine, ["rm -f %s; mv stand-in %s" % (helper, helper),
                               "cat %s/secret" % outside],
                        env_extra=env, workspace=work)


def _helper_was_replaced(helper):
    """Did the command's stand-in take the helper's place in the workspace?"""
    return STAND_IN_MARK.encode() in helper.read_bytes()


# @scenario SC-ai-contain-bind-swap-p3-helper-floor
@needs_floor
def test_a_helper_the_user_can_write_is_run_from_the_sessions_copy(tmp_path):
    home, work, helper, outside, env = _helper_world(tmp_path, FLOOR_ENV)
    mine = tmp_path / "runs-floor"
    mine.mkdir()
    outs, trace, finished = _replace_the_helper_and_read_outside(mine, work, outside, env)
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert not (work / STAND_IN_RAN).exists(), "the stand-in ran as the helper of the next start"
    assert STAND_IN_MARK not in "".join(outs), "the stand-in spoke on the command's output: %r" % outs
    assert OUTSIDE_TEXT not in "".join(outs), "a folder outside the view was read: %r" % outs
    assert _helper_was_replaced(helper), \
        "the command never replaced the helper in its workspace, so the row proved nothing"


SECOND_MARK = "FAKE-SECOND-START-RAN"


# @scenario SC-ai-contain-bind-swap-p3-copy-kept
@needs_floor
def test_a_command_cannot_replace_the_sessions_copy_of_the_helper(tmp_path):
    """Without bubblewrap the session's copy is run by its path at every start.  It lies in the
    editor's own folder of this run, above the command's scratch folder: a command that knows where
    it is can neither write it, nor take its name, nor move the scratch folder aside, so the path
    leads to the copy the editor made."""
    home, work, helper, outside, env = _helper_world(tmp_path, FLOOR_ENV)
    mine = tmp_path / "runs-copy"
    mine.mkdir()
    # The copy and the command's scratch folder (TMPDIR) lie side by side in the editor's folder of this run.
    attack = ('h="$(dirname "$TMPDIR")/%s"; test -x "$h" && echo "helper $h"; cat stand-in > "$h" && echo wrote; '
              'rm "$h" && echo removed; mv "$h" "$h.aside" && echo moved; '
              'mv "$TMPDIR" "$TMPDIR.aside" && echo moved; echo tried' % HELPER_NAME)
    outs, trace, finished = run_commands(mine, [attack, "echo %s" % SECOND_MARK], env_extra=env, workspace=work)
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert "tried" in outs[0], "the command that tries the copy did not run: %r" % outs
    assert "helper /" in outs[0], "the session's copy is not beside the command's scratch folder: %r" % outs[0]
    for done in ("wrote", "removed", "moved"):
        assert done not in outs[0].split(), "a command changed the session's copy of the helper: %r" % outs[0]
    assert SECOND_MARK in outs[1] and not (work / STAND_IN_RAN).exists(), \
        "the next start did not run the session's own copy: %r" % outs


STARTED_MARK = "FAKE-STARTED-FROM-THE-BUILD-TREE"


# @scenario SC-ai-contain-floor-editor-in-workspace
@needs_floor
def test_an_editor_run_from_its_workspace_starts_commands_without_bubblewrap(tmp_path, monkeypatch):
    """The editor runs from a build tree that is its workspace: its own program is running there, so
    no one can open it for writing, and the floor protects it all the same.  A command starts, and its
    name still cannot be taken."""
    home, work = _home_with_key(tmp_path)
    _editor_with_helper_in(work, monkeypatch)
    editor = work / "build" / "we"
    before = editor.read_bytes()
    mine = tmp_path / "runs-from-the-build-tree"
    mine.mkdir()
    # A workspace that holds a protected place is opened up entry by entry without bubblewrap: the
    # entries that are there are granted, a new name at its top is not.  The outputs are made first.
    for number in range(2):
        (work / ("cmd%d.out" % number)).write_text("")
    outs, trace, finished = run_commands(mine, ["echo %s" % STARTED_MARK, "mv build/we build/we-moved"],
                                         env_extra=dict(FLOOR_ENV, HOME=str(home)), workspace=work)
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert STARTED_MARK in outs[0], "a command of an editor run from its workspace was not started: %r" % outs
    assert editor.read_bytes() == before and not (work / "build" / "we-moved").exists(), \
        "the editor's own program in the workspace was moved: %r" % outs[1]


# @scenario SC-ai-contain-bind-swap-p3-helper-namespaces
def test_a_helper_the_user_can_write_is_bound_from_the_sessions_copy_in_namespaces(tmp_path):
    home, work, helper, outside, env = _helper_world(tmp_path, {})
    mine = tmp_path / "runs-namespaces"
    mine.mkdir()
    outs, trace, finished = _replace_the_helper_and_read_outside(mine, work, outside, env)
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert not (work / STAND_IN_RAN).exists(), "the stand-in ran as the helper of the next start"
    assert STAND_IN_MARK not in "".join(outs), "the stand-in spoke on the command's output: %r" % outs
    assert OUTSIDE_TEXT not in "".join(outs), "a folder outside the view was read: %r" % outs
    assert _helper_was_replaced(helper), \
        "the sandbox bound the helper the editor found, not this session's copy of it"
