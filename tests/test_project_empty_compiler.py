"""A project whose CMP line names no compiler is not built.

"CMP=" with nothing behind it is a line of the project file like any other, so
the build found the variable and went on: the first word of CMPFLAGS then stood
where the compiler stands and was started as a program, and with no word there
either the build wrote behind the end of its list of words.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_empty_compiler.py
"""
import pytest

from host_tools import needs
from test_project_hold import _open_project, _session
from test_startplan import _screen
from wpe_driver import wait_until

F9 = "\033[20~"
RUN_IT = "\033r"                # Alt-R: Run it, in the box that shows a project's line
SAID_WAIT = 12                  # the build has answered by then
NO_COMPILER = "No Compiler specified"

PROJECT = "CMP=%s\nCMPFLAGS=\t%s\nLDFLAGS=\t\nEXENAME=\tp\nFILES=\tm.c\n"


# @scenario SC-compile-62
@pytest.mark.parametrize("cmp_text", ["", "\t", "\t  "], ids=["nothing", "tab", "blanks"])
@pytest.mark.parametrize("flags", ["", "./planted"], ids=["no-flags", "a-program-in-the-flags"])
def test_a_project_with_an_empty_compiler_line_starts_nothing(tmp_path, cmp_text, flags):
    """F9 says there is nothing to compile with, and no word of the flags is started as the compiler."""
    (tmp_path / "m.c").write_text("int main(void) { return 0; }\n")
    planted = tmp_path / "planted"
    planted.write_text("#!/bin/sh\necho ran > %s\n" % (tmp_path / "ran"))
    planted.chmod(0o755)
    (tmp_path / "p.prj").write_text(PROJECT % (cmp_text, flags))
    with _session(tmp_path) as s:
        _open_project(s)
        s.key(F9)
        assert wait_until(s, lambda: NO_COMPILER in _screen(s) or "Run it" in _screen(s), SAID_WAIT,
                          what="the build's answer or its question"), _screen(s)
        if "Run it" in _screen(s):
            s.key(RUN_IT)
        assert wait_until(s, lambda: NO_COMPILER in _screen(s) or (tmp_path / "ran").exists(), SAID_WAIT,
                          what="the build's answer"), _screen(s)
        shown = _screen(s)
        assert s.proc.poll() is None, "the editor went down:\n" + shown
    assert not (tmp_path / "ran").exists(), "a word of the flags was started as the compiler:\n" + shown
    assert NO_COMPILER in shown, shown


# @scenario SC-compile-62
@needs("gcc")
def test_a_project_with_an_empty_switch_line_is_built(tmp_path):
    """CMPSWTCH names no kind of compiler: the usual one is meant, and the word that is not there is not read.

    The C library fills what it hands out, so a word read where none was written is no address.
    """
    (tmp_path / "m.c").write_text("int main(void) { return 0; }\n")
    (tmp_path / "p.prj").write_text(PROJECT % ("\tgcc", "-g") + "CMPSWTCH=\n")
    with _session(tmp_path, env_extra={"MALLOC_PERTURB_": "165"}) as s:
        _open_project(s)
        s.key(F9)
        assert wait_until(s, lambda: "Run it" in _screen(s) or (tmp_path / "p").exists(), SAID_WAIT,
                          what="the build's program or its question"), _screen(s)
        if "Run it" in _screen(s):
            s.key(RUN_IT)
        assert wait_until(s, lambda: (tmp_path / "p").exists(), SAID_WAIT, what="the build's program"), _screen(s)
        assert s.proc.poll() is None, "the editor went down in the build"
    assert (tmp_path / "p").exists(), "nothing was built"
