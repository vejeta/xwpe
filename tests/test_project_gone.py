"""A project whose file went away while it was open: every act is saved or said.

A checkout, a delete or a rename can take the .prj while the project is open.
What the user expects: with the project's window open, Add and Delete keep the
list and make the file again; with no window, the act says that the project's
file is not found and names it, and nothing is made up.
"""
import os
import stat

import pytest

from wpe_driver import WpeSession, ALT, box_says

PRJ = ("#\n# xwpe - project-file: p.prj\n# created by xwpe version 1.5.30a\n#\n"
       "CMP=\tgcc\nCMPFLAGS=\t-g -O2\nLDFLAGS=\t-lm\nEXENAME=\tprog\nCMPSWTCH=\tother\n\n"
       "FILES=\tc.c \\\n\tb.c \n")
LETTER = {"add": "a", "delete": "d", "options": "o"}


def screen(s):
    return "\n".join(r.rstrip() for r in s.display(drain=0.4) if r.strip())


def start(tmp_path):
    """A folder with a project, and a home for the editor."""
    work = tmp_path / "w"
    work.mkdir()
    (work / "b.c").write_text("int b;\n")
    (work / "a9.c").write_text("int q;\n")
    (work / "p.prj").write_text(PRJ)
    home = tmp_path / "home"
    home.mkdir()
    return work, {"HOME": str(home), "XDG_CONFIG_HOME": ""}


def open_project(s):
    s.key("\033p", "p", delay=0.8)
    s.key("\r", "\r", delay=0.8)


@pytest.mark.parametrize("act", ["add", "delete"])
def test_with_the_window_open_the_file_is_made_again(tmp_path, act):
    work, env = start(tmp_path)
    os.umask(0o022)
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        open_project(s)
        os.unlink(work / "p.prj")
        s.key("\033" + LETTER[act], delay=1.0)
        if act == "add":
            s.key("\r", delay=0.6)
            s.key("\r", delay=0.8)
            s.key("\r", delay=0.8)
    assert (work / "p.prj").exists(), "the project was not saved"
    text = (work / "p.prj").read_text()
    assert ("a9.c" in text) == (act == "add"), text
    assert "b.c" in text or act == "delete"
    assert stat.S_IMODE(os.stat(work / "p.prj").st_mode) == 0o644


@pytest.mark.parametrize("act", ["add", "options"])
def test_with_no_window_the_act_says_the_file_is_not_found(tmp_path, act):
    work, env = start(tmp_path)
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        open_project(s)
        s.key("\033", delay=0.6)
        os.unlink(work / "p.prj")
        s.key(ALT.PROJECT, delay=0.6)
        s.key(LETTER[act], delay=1.0)
        shown = screen(s)
        rows = s.display()
        alive = s.alive()
    assert alive
    assert box_says(rows, "Message", "not found") and box_says(rows, "Message", "p.prj"), shown
    assert "No project open" not in shown, shown
    assert not (work / "p.prj").exists()
