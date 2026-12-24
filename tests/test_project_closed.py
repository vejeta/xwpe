"""A project the user closed is not built (terminal).

The Project option of xwperc remembers a project's name, and the build asks
"is a project open?" from that name and the file on disk.  Close Project did
not say otherwise: its name stayed known, so the next F9 built the project the
user had just closed.  The project's program is named demo, so a file demo in
the folder says whether the project was built; a plain build of t.c makes none.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_closed.py
"""
import os

from wpe_driver import ALT, WpeSession, wait_until

F9 = "\033[20~"
PROJECT = "demo.prj"
MARK = "demo"               # the project's EXENAME
SEED = "int main(void) { return 0; }\n"
BUILD_S = 12.0              # before XWPE_TEST_WAIT_SCALE
ASKED = "The project file sets the compiler"
DONE = "errors,"            # the Messages window's last line of a build


def _seed(wd):
    cfg = os.path.join(wd, ".config", "xwpe")
    os.makedirs(cfg, exist_ok=True)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nProject : %s\n" % os.path.join(wd, PROJECT))
    with open(os.path.join(wd, PROJECT), "w") as fh:
        fh.write("CMP=\tgcc\nEXENAME=\t%s\nFILES=\tt.c\n" % MARK)


def _screen(s):
    return "\n".join(s.display(drain=0))


def _answered_and_built(s, wd):
    """Answer the question about the project's compiler when it is asked (a
    folder that was answered before is not asked again), then say whether the
    project's program is there."""
    if ASKED in _screen(s):
        s.key("\r", delay=0.3)
    return os.path.exists(os.path.join(wd, MARK))


def test_f9_builds_the_remembered_project(tmp_path):
    """The guard row: with the project remembered and not closed, F9 builds it."""
    wd = str(tmp_path)
    _seed(wd)
    with WpeSession(wd, SEED, filename="t.c") as s:
        s.key(F9, delay=0.5)
        assert wait_until(s, lambda: _answered_and_built(s, wd), BUILD_S,
                          what="the project's program"), "the project was not built"


def test_f9_after_close_project_does_not_build_it(tmp_path):
    wd = str(tmp_path)
    _seed(wd)
    with WpeSession(wd, SEED, filename="t.c") as s:
        s.menu(ALT.PROJECT, "c")                       # Project > Close Project
        s.key(F9, delay=0.5)
        assert wait_until(s, lambda: DONE in _screen(s), BUILD_S, what="the build of t.c to end"), _screen(s)
        assert ASKED not in _screen(s), "the closed project's compiler was asked about"
        assert not os.path.exists(os.path.join(wd, MARK)), "the closed project was built"
        assert s.alive()
