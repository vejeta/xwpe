"""X11 and Wayland: F9 asks about the project's second file before the compiler.

The terminal rows are in tests/test_project_save_ahead.py; the Wayland twin
(tests/wayland/test_project_save_ahead.py) runs this same body.  A graphical
row cannot read the screen, so it reads the editor's trace: "modal enter" is a
box open.  The compiler is a stub named gcc on PATH that notes it was started.

Self-skips if the graphical harness is missing.
"""
import os
import shutil

import pytest
from build_config import requires_gui
from conftest import wait_for
from desk_work_rig import Desk
from host_tools import needs

A = "int b(void);\nint main(void) { return b(); }\n"
B = "int b(void) { return 0; }\n"
FOREIGN = "/* another program wrote this */\n" + B
BOX = "modal enter depth=1"
BOX_GONE = "modal leave"
UNDER_CALLBACK = "modal under a callback"
WAIT_S = 30
NO_BUILD_S = 2.0           # a compiler that was going to start has started by then
STATE_TAIL = 1500


class Rig(Desk):
    """A project of t.c and b.c, and a compiler that notes its start."""

    def __init__(self, listed="b.c"):
        self.listed = listed
        self.started = None
        self.b = None

    def __call__(self, tmp_path):
        Desk.__init__(self, tmp_path)
        self.started = tmp_path / "gcc.started"
        self.b = tmp_path / self.listed
        stubs = tmp_path / "stub-bin"
        stubs.mkdir()
        compiler = stubs / "gcc"
        compiler.write_text("#!/bin/sh\necho x >> '%s'\nexec %s \"$@\"\n"
                            % (self.started, shutil.which("gcc")))
        compiler.chmod(0o755)
        (tmp_path / "demo.prj").write_text("CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tt.c %s\n" % self.listed)
        config = tmp_path / ".config" / "xwpe"
        config.mkdir(parents=True, exist_ok=True)
        (config / "xwperc").write_text("[Programming]\nProject : %s\n" % (tmp_path / "demo.prj"))
        return {"PATH": "%s:%s" % (stubs, os.environ.get("PATH", "")), "XWPE_UI_TRACE": self.trace}

    def state(self):
        return "trace tail:\n%s" % self.text()[-STATE_TAIL:]

    def replace_b(self):
        other = self.b.with_name("other")
        other.write_text(FOREIGN)
        os.replace(other, self.b)


PARAM = {"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": A, "XWPE_TEST_ALSO": {"b.c": B}}
DOT_PARAM = {"XWPE_TEST_ENV_FOR": Rig("./b.c"), "XWPE_TEST_SOURCE": A, "XWPE_TEST_ALSO": {"b.c": B}}


# @scenario SC-compile-41
@requires_gui()
@needs("gcc")
@pytest.mark.parametrize("xwpe", [DOT_PARAM], indirect=True, ids=["dot"])
def test_a_file_listed_with_a_folder_is_saved_at_f9(xwpe, request):
    """The list names ./b.c: F9 saves the edit in its window."""
    rig = request.node.callspec.params["xwpe"]["XWPE_TEST_ENV_FOR"]
    xwpe.key("alt+1", delay=1.0)
    xwpe.key("space", delay=0.5)
    xwpe.key("alt+2", delay=1.0)
    xwpe.key("F9", delay=1.0)
    wait_for(lambda: rig.b.read_text() == " " + B and rig.started.exists(),
             "the file to be saved and compiled", WAIT_S, state_fn=rig.state)
    assert xwpe.proc.poll() is None, rig.state()


# @scenario SC-compile-40
@requires_gui()
@needs("gcc")
@pytest.mark.parametrize("xwpe", [PARAM], indirect=True, ids=["replaced"])
def test_the_question_about_the_second_file_is_asked_at_f9(xwpe, request):
    """b.c has an edit and was replaced on disk: F9 asks before the compiler
    starts, and No compiles nothing and leaves the file."""
    rig = request.node.callspec.params["xwpe"]["XWPE_TEST_ENV_FOR"]
    xwpe.key("alt+1", delay=1.0)
    xwpe.key("space", delay=0.5)
    xwpe.key("alt+2", delay=1.0)
    rig.replace_b()
    before = len(rig.text())
    xwpe.key("F9", delay=1.0)
    wait_for(lambda: BOX in rig.text()[before:], "the question to open at F9", WAIT_S,
             state_fn=rig.state)
    assert not rig.started.exists(), "the compiler was started before the question"
    xwpe.key("n", delay=0.5)
    wait_for(lambda: BOX_GONE in rig.text()[before:], "the question to close", WAIT_S,
             state_fn=rig.state)
    xwpe.key("Down", delay=NO_BUILD_S)
    assert not rig.started.exists(), "a file was compiled after No"
    assert rig.b.read_text() == FOREIGN, "b.c was written after No"
    assert UNDER_CALLBACK not in rig.text(), rig.state()
    assert xwpe.proc.poll() is None, rig.state()
