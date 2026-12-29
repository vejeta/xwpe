"""F9 on a project saves the files of the list at the key, before the compiler.

A save can need a question: the file was replaced on disk since it was opened,
or it lost NUL bytes when it was read.  The project build used to save each
file when its turn to compile came, so the question about the second file
opened in the middle of his typing, once the first one was compiled, and took
the letters he typed; Enter after a pause wrote the file without its NUL bytes.

The compiler here is a stub named gcc on PATH: it notes that it was started,
waits until the row lets it go on, and becomes the real one.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_save_ahead.py
"""
import os

import pytest

import gui_owner
from host_tools import needs
from test_start_question import Gate
from test_startplan import Folder
from wpe_driver import WpeSession, wait_screen, wait_until

pytestmark = needs("gcc")

F9 = "\033[20~"
ENTER = "\r"
ALT_1 = "\0331"            # b.c's window
ALT_2 = "\0332"            # a.c's window, the second file opened
ALT_3 = "\0333"
A ="int b(void);\nint main(void) { return b(); }\n"
B = "int b(void) { return 0; }\n"
FOREIGN = "/* another program wrote this */\n" + B
PROJECT = "CMP=\tgcc\nEXENAME=\tdemo\nFILES=\ta.c b.c\n"
NOT_SAVED = "b.c was not saved: nothing was built"
ASKED = {"swapped": "replaced on disk", "nul": "writes the file without them"}
WHY = ["swapped", "nul"]
BOX_WAIT = 12
BUILD_WAIT = 30
NO_BOX_S = 1.5             # a box that was going to open has opened by then
TYPED = "qwzx"


def _screen(s, drain=0.3):
    return "\n".join(s.display(drain=drain))


class Project:
    """a.c and b.c in a project the user's own options name, and a compiler that waits."""

    def __init__(self, tmp_path, b=B.encode(), listed="a.c b.c", b_name="b.c"):
        self.folder = Folder(tmp_path)
        self.ws = self.folder.ws
        self.b = self.ws / b_name
        self.b.parent.mkdir(parents=True, exist_ok=True)
        self.b.write_bytes(b)
        self.b_name = b_name
        (self.ws / "demo.prj").write_text(PROJECT.replace("a.c b.c", listed))
        self.folder.own_config("[Programming]\nProject : %s\n" % (self.ws / "demo.prj"))
        self.gate = Gate(self.folder)

    def session(self, opened=None):
        env = dict(self.gate.env, HOME=str(self.folder.home), XWPE_UI_TRACE=str(self.folder.trace))
        return WpeSession(str(self.ws), A, filename="a.c", args=opened or (self.b_name,), env_extra=env)

    def edit_b(self, s):
        """An unsaved change in b.c's window, then back to a.c."""
        s.key(ALT_1, delay=0.6)
        s.key(" ", delay=0.4)
        assert " " + B.strip() in _screen(s), _screen(s)
        s.key(ALT_2, delay=0.6)

    def replace_b(self):
        other = self.ws / "other"
        other.write_text(FOREIGN)
        os.replace(other, self.b)


def _spoiled(tmp_path, why):
    """A project whose b.c cannot be saved without the user's word."""
    nul = b"/* \0\0 */\n" if why == "nul" else b""
    return Project(tmp_path, b=B.encode() + nul)


def _press_f9_and_wait_for_the_question(s, project, why):
    if why == "swapped":
        project.replace_b()
    s.key(F9, delay=0.8)
    assert wait_screen(s, ASKED[why], tmo=BOX_WAIT), "no question at the key:\n" + _screen(s)
    assert not project.gate.is_reached(), "the compiler was started before the question"


# @scenario SC-compile-40
@pytest.mark.parametrize("why", WHY)
def test_the_question_about_the_second_file_is_asked_at_f9_and_no_builds_nothing(tmp_path, why):
    """F9 with b.c replaced on disk, or read without its NUL bytes: the question
    is up before the compiler starts.  No leaves the file as it is on disk,
    compiles nothing, and the bottom row says so."""
    project = _spoiled(tmp_path, why)
    with project.session() as s:
        project.edit_b(s)
        on_disk = FOREIGN.encode() if why == "swapped" else project.b.read_bytes()
        _press_f9_and_wait_for_the_question(s, project, why)
        s.key("n", delay=0.8)
        s._drain(NO_BOX_S)
        screen = _screen(s)
    assert not project.gate.is_reached(), "a file was compiled after No:\n" + screen
    assert project.b.read_bytes() == on_disk, "b.c was written after No"
    assert NOT_SAVED in screen, "the row does not say why nothing was built:\n" + screen


# @scenario SC-compile-40
@pytest.mark.parametrize("why", WHY)
def test_yes_at_f9_saves_the_file_and_builds_both_with_one_question(tmp_path, why):
    """Yes writes b.c, both files are compiled and linked, and nothing more is
    asked."""
    project = _spoiled(tmp_path, why)
    written = b" " + project.b.read_bytes().replace(b"\0", b"")
    with project.session() as s:
        project.edit_b(s)
        _press_f9_and_wait_for_the_question(s, project, why)
        s.key("y", delay=0.8)
        assert wait_until(s, project.gate.is_reached, BUILD_WAIT, what="compiler"), _screen(s)
        project.gate.open()
        built = wait_until(s, (project.ws / "demo").exists, BUILD_WAIT, what="program")
        s._drain(NO_BOX_S)
        screen = _screen(s)
    assert built, "both files were not built:\n" + screen
    assert project.b.read_bytes() == written, project.b.read_bytes()
    assert ASKED[why] not in screen, "asked twice:\n" + screen


# @scenario SC-compile-40
def test_what_is_typed_into_the_second_file_during_the_build_is_compiled(tmp_path):
    """b.c is edited while a.c compiles: no box opens, and the build saves it
    before its turn."""
    project = Project(tmp_path)
    with project.session() as s:
        s.key(F9, delay=0.8)
        assert wait_until(s, project.gate.is_reached, BUILD_WAIT, what="compiler"), _screen(s)
        s.key(ALT_1, delay=0.6)
        s.key("/", "/", *TYPED, delay=0.2)
        s.key(ENTER, delay=0.4)
        project.gate.open()
        built = wait_until(s, (project.ws / "demo").exists, BUILD_WAIT, what="program")
        screen = _screen(s)
    assert built, "both files were not built:\n" + screen
    assert project.b.read_text() == "//%s\n%s" % (TYPED, B), project.b.read_text()


# @scenario SC-compile-40
def test_a_save_refused_in_mid_build_says_the_build_stopped_and_messages_keeps_it(tmp_path):
    """b.c is edited and replaced on disk while a.c compiles: at b.c's turn no
    box opens.  The words do not say that nothing was built, and after the
    notice is closed Messages still says that the build stopped."""
    project = Project(tmp_path)
    with project.session() as s:
        s.owned.expect_not_asked()
        s.key(F9, delay=0.8)
        assert wait_until(s, project.gate.is_reached, BUILD_WAIT, what="compiler"), _screen(s)
        s.key(ALT_1, delay=0.6)
        s.key(" ", delay=0.4)
        project.replace_b()
        project.gate.open()
        assert wait_screen(s, "Do it again", tmo=BUILD_WAIT), "no notice:\n" + _screen(s)
        s.key("\033", delay=0.8)
        assert wait_until(s, lambda: "Do it again" not in _screen(s), BOX_WAIT, what="the notice"), _screen(s)
        after = _screen(s)
    assert "b.c was not saved: the build stopped" in after, after
    assert "nothing was built" not in after and "build failed" not in after, after
    assert project.b.read_text() == FOREIGN, project.b.read_text()


# The ways a project's list can name a file, with the file it then is.
SPELLINGS = [("sub/b.c", "sub/b.c"), ("./b.c", "b.c"), ("sub/../b.c", "b.c")]


def _f9_and_build(s, project):
    s.key(F9, delay=0.8)
    assert wait_until(s, project.gate.is_reached, BUILD_WAIT, what="compiler"), _screen(s)
    project.gate.open()
    assert wait_until(s, (project.ws / "demo").exists, BUILD_WAIT, what="program"), _screen(s)
    # The program is there before the build has ended.
    assert wait_screen(s, "0 errors", tmo=BUILD_WAIT), _screen(s)


# How b.c reaches a file of another name or folder: the list's name, the
# window's name, and the links made to the file real/b.c.
LINKS = [("b.c", "real/b.c", "b.c"), ("real/b.c", "l.c", "l.c"), ("l.c", "real/b.c", "l.c")]


# @scenario SC-compile-41
@pytest.mark.parametrize("listed,window,link", LINKS,
                         ids=["list-the-link", "window-the-link", "list-another-link"])
def test_a_file_reached_through_a_link_is_saved_before_it_is_compiled(tmp_path, listed, window, link):
    """The list and the window name the same file, one of them by a link: F9
    saves the edit before compiling it."""
    (tmp_path / "ws" / "real").mkdir(parents=True)
    project = Project(tmp_path, listed="a.c " + listed, b_name="real/b.c")
    os.symlink("real/b.c", str(project.ws / link))
    with project.session(opened=(window,)) as s:
        project.edit_b(s)
        _f9_and_build(s, project)
    assert project.b.read_text() == " " + B, project.b.read_text()


# @scenario SC-compile-41
@pytest.mark.parametrize("gone", [False, True], ids=["on-disk", "gone-from-disk"])
@pytest.mark.parametrize("listed,name", SPELLINGS, ids=["folder", "dot", "up"])
def test_a_file_listed_with_a_folder_is_saved_before_it_is_compiled(tmp_path, listed, name, gone):
    """The list names b.c with a folder in front of it: F9 still saves the edit
    in its window before compiling, also when the file has left the disk."""
    (tmp_path / "ws" / "sub").mkdir(parents=True)
    project = Project(tmp_path, listed="a.c " + listed, b_name=name)
    with project.session() as s:
        project.edit_b(s)
        if gone:
            project.b.unlink()
        _f9_and_build(s, project)
    assert project.b.read_text() == " " + B, project.b.read_text()


MAIN_OF_TWO = "int one(void);\nint two(void);\nint main(void) { return one() * 10 + two(); }\n"


def _returns(name, n, extern=""):
    return "%sint %s(void) { return %d; }\n" % (extern, name, n)


# The project's files beside a.c: two that give an object the same name.
SAME_NAME = {
    "in-two-folders": {"b.c": _returns("one", 1), "sub/b.c": _returns("two", 2)},
    "c-and-c++": {"b.c": _returns("one", 1), "b.cc": _returns("two", 2, 'extern "C" ')},
}


def _built_returns(s, program, code):
    """F9, and wait for the program that returns @code."""
    s.key(F9, delay=1.0)
    return wait_until(s, lambda: program.exists() and
                      gui_owner.run_tool([str(program)], 10).returncode == code,
                      BUILD_WAIT, what="a program returning %d" % code)


# @scenario SC-compile-46
@needs("gcc", "g++")
@pytest.mark.parametrize("pair", sorted(SAME_NAME))
def test_two_sources_of_one_name_are_both_built_and_linked(tmp_path, pair):
    """Each gets an object of its own; a change in one is built again."""
    files = SAME_NAME[pair]
    folder = Folder(tmp_path)
    (folder.ws / "sub").mkdir()
    (folder.ws / "a.c").write_text(MAIN_OF_TWO)
    for name, text in files.items():
        (folder.ws / name).write_text(text)
    (folder.ws / "demo.prj").write_text(
        PROJECT.replace("a.c b.c", "a.c " + " ".join(files)))
    folder.own_config("[Programming]\nProject : %s\n" % (folder.ws / "demo.prj"))
    other = [name for name in files if name != "b.c"][0]
    with folder.session(filename="t.c", seed="int t;\n") as s:
        assert _built_returns(s, folder.ws / "demo", 12), _screen(s)
        (folder.ws / other).write_text(files[other].replace("return 2", "return 3"))
        assert _built_returns(s, folder.ws / "demo", 13), _screen(s)


# Where b.c's header lies and how b.c, in sub/, names it: from its own folder.
BESIDE = [("sub/inc/h.h", "inc/h.h"), ("inc/h.h", "../inc/h.h"), ("sub/h.h", "h.h")]


# @scenario SC-compile-44
@pytest.mark.parametrize("header,written", BESIDE, ids=["below", "above", "beside"])
def test_a_header_named_from_its_sources_folder_is_saved(tmp_path, header, written):
    """The first F9 of a project whose sub/b.c includes a header the way the
    compiler finds it: the edit in the header's window is saved."""
    (tmp_path / "ws" / "sub" / "inc").mkdir(parents=True)
    (tmp_path / "ws" / "inc").mkdir()
    h = tmp_path / "ws" / header
    h.write_text("int b(void);\n")
    project = Project(tmp_path, listed="a.c sub/b.c", b_name="sub/b.c",
                      b=('#include "%s"\n' % written + B).encode())
    with project.session(opened=("sub/b.c", header)) as s:
        s.key(ALT_2, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(ALT_3, delay=0.6)
        _f9_and_build(s, project)
    assert h.read_text() == " int b(void);\n", h.read_text()


# @scenario SC-compile-44
def test_a_header_is_saved_before_the_first_compile_of_a_single_file(tmp_path):
    """No project and no object yet: F9 saves the edited header before the
    compiler reads it."""
    ws = tmp_path / "ws"
    ws.mkdir()
    (ws / "h.h").write_text("int b(void);\n")
    main = '#include "h.h"\nint main(void) { return 0; }\n'
    env = {"XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
    with WpeSession(str(ws), main, filename="t.c", args=("h.h",), env_extra=env) as s:
        s.key(ALT_1, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(ALT_2, delay=0.6)
        s.key(F9, delay=0.8)
        assert wait_screen(s, "0 errors", tmo=BUILD_WAIT), _screen(s)
    assert (ws / "h.h").read_text() == " int b(void);\n", (ws / "h.h").read_text()


# @scenario SC-compile-41
def test_a_header_included_with_a_folder_is_saved_before_the_build_looks_at_it(tmp_path):
    """b.c includes "inc/h.h", whose window has an edit while b.o is up to date:
    F9 saves the header before it decides what to compile."""
    (tmp_path / "ws" / "inc").mkdir(parents=True)
    header = tmp_path / "ws" / "inc" / "h.h"
    header.write_text("int b(void);\n")
    project = Project(tmp_path, b=('#include "inc/h.h"\n' + B).encode())
    with project.session(opened=("b.c", "inc/h.h")) as s:
        _f9_and_build(s, project)
        program = project.ws / "demo"
        program.unlink()
        s.key(ALT_2, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(F9, delay=0.8)
        assert wait_until(s, program.exists, BUILD_WAIT, what="the second program"), _screen(s)
    assert header.read_text() == " int b(void);\n", header.read_text()


# @scenario SC-compile-41
def test_a_file_of_the_same_name_in_another_folder_is_not_saved_for_the_project(tmp_path):
    """The project lists b.c, and another folder's b.c is open with an edit too:
    F9 saves the project's alone, at the first build and at one where the
    project's object is up to date."""
    (tmp_path / "ws" / "other").mkdir(parents=True)
    (tmp_path / "ws" / "other" / "b.c").write_text(B)
    project = Project(tmp_path)
    stranger = project.ws / "other" / "b.c"
    with project.session(opened=("b.c", "other/b.c")) as s:
        s.key(ALT_1, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(ALT_2, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(ALT_3, delay=0.6)
        _f9_and_build(s, project)
        first = stranger.read_text()
        program = project.ws / "demo"
        program.unlink()
        s.key(F9, delay=0.8)
        assert wait_until(s, program.exists, BUILD_WAIT, what="the second program"), _screen(s)
    assert project.b.read_text() == " " + B, project.b.read_text()
    assert first == B, "the other folder's file was written: " + first
    assert stranger.read_text() == B, "the second build wrote the other folder's file"
