"""A project named by a relative name stays that project (terminal).

The File Manager changes the editor's folder for good.  A project named
"demo.prj" (in your options, on the command line, in Project > Open Project
or in Save As) is the file in the folder you were in when you named it,
wherever you browse afterwards: F9 builds it there and Show Definition
searches its files.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_relative_name.py
"""
import os

import pytest

pytest.importorskip("pyte")

from wpe_driver import ALT, WpeSession, wait_until   # noqa: E402

F3 = "\033[13~"
F9 = "\033[20~"
CTRL_O = "\x0f"
CLEAR_NAME = "\x7f" * 5            # erase the "*.prj" / "*" filter of a name field
CLEAR_FIELD = "\x7f" * 200
PRJ = "demo.prj"
MARK = "demo"                      # the project's EXENAME
SEED = "int helper(void);\nint main(void) { return helper(); }\n"
OTHER = "int helper(void)\n{\n  return 0;\n}\n"
BUILD_S = 12.0                     # before XWPE_TEST_WAIT_SCALE
ASKED = "The project file sets the compiler"
COLS_ROWS = dict(cols=120, rows=40)
HOW = ("options", "command line", "open project")


def _folders(wd, how):
    """The project in @wd, an empty folder sub/ to browse to, and for the
    "options" row the Project the user's own configuration names."""
    with open(os.path.join(wd, "other.c"), "w") as fh:
        fh.write(OTHER)
    with open(os.path.join(wd, PRJ), "w") as fh:
        fh.write("CMP=\tgcc\nEXENAME=\t%s\nFILES=\tt.c other.c\n" % MARK)
    os.mkdir(os.path.join(wd, "sub"))
    if how == "options":
        cfg = os.path.join(wd, ".config", "xwpe")
        os.makedirs(cfg, exist_ok=True)
        with open(os.path.join(cfg, "xwperc"), "w") as fh:
            fh.write("[Programming]\nProject : %s\n" % PRJ)


def _session(wd, how):
    args = (PRJ,) if how == "command line" else ()
    return WpeSession(wd, SEED, filename="t.c", wait=2.0, args=args, **COLS_ROWS)


def _screen(s):
    return "\n".join(s.display(drain=0))


def _name_the_project(s, how):
    """Open the project the way the row says, and come back to t.c."""
    if how == "open project":
        s.menu(ALT.PROJECT, "p", delay=1.2)        # Open Project
        s.key(CLEAR_NAME + PRJ + "\r", delay=2.0)
        s.key("\0331", delay=1.0)          # t.c's window, opened first


def _browse_to_sub(s):
    s.key(F3, delay=1.5)
    s.key(CLEAR_NAME + "sub/\r", delay=2.0)
    s.key("\x1b", delay=1.2)


def _answered_and_there(s, path):
    if ASKED in _screen(s):
        s.key("\r", delay=0.3)
    return os.path.exists(path)


@pytest.mark.parametrize("how", HOW)
def test_f9_after_browsing_builds_the_project_in_its_own_folder(tmp_path, how):
    wd = str(tmp_path)
    _folders(wd, how)
    with _session(wd, how) as s:
        _name_the_project(s, how)
        _browse_to_sub(s)
        s.key(F9, delay=0.5)
        wait_until(s, lambda: _answered_and_there(s, os.path.join(wd, MARK)), BUILD_S,
                   what="the project's program")
        assert os.path.exists(os.path.join(wd, MARK)), _screen(s)
        assert os.listdir(os.path.join(wd, "sub")) == [], _screen(s)


def _found_in_other_c(s):
    return "other.c" in _screen(s)


@pytest.mark.parametrize("how", HOW)
def test_show_definition_after_browsing_searches_the_project_files(tmp_path, how):
    wd = str(tmp_path)
    _folders(wd, how)
    with _session(wd, how) as s:
        _name_the_project(s, how)
        _browse_to_sub(s)
        assert "other.c" not in _screen(s), _screen(s)
        s.key(CTRL_O, delay=0.6)
        s.key("s", delay=1.2)
        s.key("helper", delay=0.6)
        s.key("\r", delay=2.5)
        assert _found_in_other_c(s), _screen(s)


def test_a_name_typed_in_save_as_is_a_file_of_the_folder_it_was_typed_in(tmp_path):
    """Browse to sub/, Project Options > Save As "copy.prj", browse back: the
    project is sub/copy.prj, and F9 builds it in sub/."""
    wd = str(tmp_path)
    _folders(wd, "command line")
    sub = os.path.join(wd, "sub")
    for name, text in (("t.c", SEED), ("other.c", OTHER)):
        with open(os.path.join(sub, name), "w") as fh:
            fh.write(text)
    with _session(wd, "command line") as s:
        _name_the_project(s, "command line")
        _browse_to_sub(s)
        s.menu(ALT.PROJECT, "o", delay=1.5)        # Project Options
        assert "Project-Options" in _screen(s), _screen(s)
        s.key("\033a", delay=1.2)                  # Save As
        s.key("\033[F" + CLEAR_FIELD + "copy.prj\r", delay=2.0)    # End, erase
        assert os.path.exists(os.path.join(sub, "copy.prj")), _screen(s)
        s.key(F3, delay=1.5)                       # back to the first folder
        s.key(CLEAR_NAME + "../\r", delay=2.0)
        s.key("\x1b", delay=1.2)
        s.key(F9, delay=0.5)
        wait_until(s, lambda: _answered_and_there(s, os.path.join(sub, MARK)), BUILD_S,
                   what="the project's program")
        assert os.path.exists(os.path.join(sub, MARK)), _screen(s)
        assert not os.path.exists(os.path.join(wd, MARK)), _screen(s)
