"""Run -> Execute Make (Alt-K) shows make's real STDOUT in Messages.

This is the macOS-found bug (latent on Linux): the old temp-file + wait-then-read
capture lost make's block-buffered stdout, so Messages showed only the echoed
"make" command.  We now drain stdout+stderr with poll() while make runs, so its
output appears.  A unique marker printed by the Makefile makes the assert exact.
"""
import pytest

from host_tools import make_speaks, needs
from test_startplan import Folder
from wpe_driver import WpeSession, wait_screen, wait_until

ALT_K = "\033k"   # Execute Make (programming mode)
F9 = "\033[20~"
END_WAIT = 30
COUNTED = " warnings"          # the line every build ends with
FAILED = "the build failed"


def _ended(tmp_path, key, env=None):
    """The screen once the build @key starts in tmp_path/ws has ended."""
    folder = Folder(tmp_path)
    with folder.session(seed="int t;\n", env=env) as s:
        s.key(key, delay=0.5)
        assert wait_screen(s, COUNTED, tmo=END_WAIT), "\n".join(s.display())
        s._drain(0.5)
        return "\n".join(s.display())


def _makefile(tmp_path, recipe):
    ws = Folder(tmp_path).ws
    (ws / "Makefile").write_text("all:\n" + "".join("\t%s\n" % r for r in recipe))


# @scenario SC-compile-64
@needs("make")
@pytest.mark.parametrize("locale", [None, "es_ES.utf8", "de_DE.utf8"],
                         ids=["english", "spanish", "german"])
def test_a_make_with_nothing_to_do_did_not_fail(tmp_path, locale):
    _makefile(tmp_path, [])
    screen = _ended(tmp_path, ALT_K, make_speaks(locale) if locale else None)
    assert "make: " in screen, screen
    assert "Success" in screen and FAILED not in screen, screen


# @scenario SC-compile-64
@needs("make")
@pytest.mark.parametrize("program", ["ld", "/usr/bin/ld"])
@pytest.mark.parametrize("fails", [False, True], ids=["warns", "fails"])
def test_a_linker_that_only_warns_did_not_fail(tmp_path, program, fails):
    said = "cannot find -lnone" if fails else "warning: t.o: missing .note.GNU-stack section"
    _makefile(tmp_path, ["@echo '%s: %s'" % (program, said)] + ["@exit 1"] * fails)
    screen = _ended(tmp_path, ALT_K)
    assert said[:20] in screen, screen
    assert (FAILED in screen) == fails, screen


# @scenario SC-compile-64
def test_a_compiler_a_signal_ends_has_failed(tmp_path):
    folder = Folder(tmp_path)
    cc = tmp_path / "dying-cc"
    cc.write_text("#!/bin/sh\nkill -SEGV $$\n")
    cc.chmod(0o755)
    folder.own_config("[Language C]\nCompiler : %s\n" % cc)
    screen = _ended(tmp_path, F9)
    assert "the build failed (exit status 139)" in screen, screen


def test_execute_make_shows_stdout(tmp_path):
    (tmp_path / "Makefile").write_text("all:\n\t@echo MAKE_STDOUT_MARKER_OK\n")
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="t.c", wait=1.5) as w:
        w.key(ALT_K, delay=3.0)        # Alt-K -> make runs, output drained live
        screen = "\n".join(w.display())
    assert "MAKE_STDOUT_MARKER_OK" in screen, \
        "Execute Make should show make's stdout in Messages, got:\n" + screen


def test_execute_make_runs_in_file_dir(tmp_path):
    """Make runs in the active file's directory, not wpe's launch CWD.

    macOS repro: `cd xwpe-root; ./wpe docs/examples/c-lsp/main.cpp; Alt-K` used
    to build xwpe's own Makefile (the inherited CWD) instead of the example's.
    We put a DECOY Makefile in the launch dir and the real one in the file's
    subdir; only the subdir's marker may appear.
    """
    (tmp_path / "Makefile").write_text("all:\n\t@echo WRONG_DIR_MARKER\n")
    sub = tmp_path / "sub"
    sub.mkdir()
    (sub / "Makefile").write_text("all:\n\t@echo RIGHT_DIR_MARKER\n")
    # workdir (= launch CWD = HOME) is tmp_path; the file lives in sub/.
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="sub/t.c", wait=1.5) as w:
        w.key(ALT_K, delay=3.0)
        screen = "\n".join(w.display())
    assert "RIGHT_DIR_MARKER" in screen, \
        "make should run in the file's dir (sub/), got:\n" + screen
    assert "WRONG_DIR_MARKER" not in screen, \
        "make ran in the launch CWD, not the file's dir:\n" + screen
