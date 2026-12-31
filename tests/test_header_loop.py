"""F9 reads the headers of a source to see whether it must be compiled again.

Headers that include each other are ordinary C, kept apart by their guards.
The look at them followed every include line with no memory of what it had
read, so two such headers ended the editor with a segmentation fault once the
object existed, and a long chain of headers ran out of open files.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_header_loop.py
"""
import os

import pytest

import procinfo
from host_tools import needs
from mode_premise import file_mode_is_obeyed
from wpe_driver import WpeSession, wait_screen, wait_until

pytestmark = needs("gcc")

F9 = "\033[20~"
BUILD_WAIT = 30
DONE = "0 errors"
CURRENT = "is up to date"
CHAIN = 10000
RUN_IT = "\033r"                  # Alt-R: Run it


def _header(ws, name, includes, guarded=True):
    """@name includes @includes.  The guard keeps the compiler out of the loop;
    an unguarded one is included where the compiler never looks."""
    lines = "".join('#include "%s"\n' % other for other in includes)
    path = ws / name
    path.parent.mkdir(parents=True, exist_ok=True)
    if guarded:
        macro = "G_%s" % "".join(c if c.isalnum() else "_" for c in name)
        path.write_text("#ifndef %s\n#define %s\n%s#endif\n" % (macro, macro, lines))
    else:
        path.write_text("#ifdef NOT_DEFINED\n%s#endif\n" % lines)


def _pair(ws):
    _header(ws, "h1.h", ["h2.h"])
    _header(ws, "h2.h", ["h1.h"])


def _three(ws):
    _header(ws, "h1.h", ["h2.h"])
    _header(ws, "h2.h", ["h3.h"])
    _header(ws, "h3.h", ["h1.h"])


def _itself(ws):
    _header(ws, "h1.h", ["h1.h"])


def _through_a_link(ws):
    _header(ws, "h1.h", ["l.h"])
    (ws / "l.h").symlink_to("h1.h")


def _through_folders(ws):
    _header(ws, "h1.h", ["sub/h2.h"])
    _header(ws, "sub/h2.h", ["../h1.h"], guarded=False)


def _two_loops(ws):
    _header(ws, "h1.h", ["h2.h", "h3.h"])
    _header(ws, "h2.h", ["h1.h", "h3.h"])
    _header(ws, "h3.h", ["h1.h", "h2.h"])


def _chain(ws):
    for n in range(1, CHAIN):
        _header(ws, "h%d.h" % n, ["h%d.h" % (n + 1)], guarded=False)
    _header(ws, "h%d.h" % CHAIN, [], guarded=False)


SHAPES = [_pair, _three, _itself, _through_a_link, _through_folders, _two_loops, _chain]


# @scenario SC-compile-45
@pytest.mark.parametrize("shape", SHAPES, ids=[f.__name__[1:].replace("_", "-") for f in SHAPES])
def test_headers_that_include_each_other_are_read_once(tmp_path, shape):
    """F9 builds, and F9 again says there is nothing to build."""
    shape(tmp_path)
    source = '#include "h1.h"\nint main(void) { return 0; }\n'
    with WpeSession(str(tmp_path), source, filename="b.c",
                    env_extra={"XWPE_UI_TRACE": str(tmp_path / "ui.trace")}) as s:
        s.key(F9, delay=0.8)
        assert wait_screen(s, DONE, tmo=BUILD_WAIT), "\n".join(s.display())
        s.key(F9, delay=0.8)
        said = wait_screen(s, CURRENT, tmo=BUILD_WAIT)
        screen = "\n".join(s.display())
        assert s.alive(), "the editor ended:\n" + screen
    assert said, screen
    assert os.path.exists(str(tmp_path / "b.o")) or os.path.exists(str(tmp_path / "b.e")), screen


ALT_1, ALT_2 = "\0331", "\0332"      # the window of @opened, and b.c's
LATER = 5
NO_BOX_S = 1.5                       # a box that was going to open has opened by then
ASKED = "replaced on disk"


def _built(ws):
    """The newest time of what F9 made."""
    made = [os.stat(str(p)).st_mtime for p in ws.glob("b.[oe]")]
    return max(made) if made else 0.0


def _stamps_newer(ws, made):
    """Is a file written now stamped in a later second than @made?"""
    probe = ws / "stamp"
    probe.write_text("")
    return int(probe.stat().st_mtime) > made


def _a_second_after_the_build(s, ws):
    """A file written from here on is newer than the object to the second."""
    made = int(_built(ws))
    assert wait_until(s, lambda: _stamps_newer(ws, made), what="a later file time")


def _session(ws, includes, opened=()):
    source = "".join('#include "%s"\n' % name for name in includes)
    return WpeSession(str(ws), source + "int main(void) { return 0; }\n", filename="b.c",
                      args=opened, env_extra={"XWPE_UI_TRACE": str(ws / "ui.trace")})


def _f9(s, said):
    s.key(F9, delay=0.8)
    assert wait_screen(s, said, tmo=BUILD_WAIT), "\n".join(s.display())


def _f9_compiles_again(s, ws):
    old = _built(ws)
    s.key(F9, delay=0.8)
    assert wait_until(s, lambda: _built(ws) > old, BUILD_WAIT, what="a new build"), \
        "\n".join(s.display())


# @scenario SC-compile-45
@pytest.mark.parametrize("shape, newer", [(_itself, "h1.h"), (_pair, "h2.h"), (_three, "h3.h")],
                         ids=["the-only-header", "second-of-two", "third-of-three"])
def test_a_newer_header_anywhere_in_the_loop_is_compiled_again(tmp_path, shape, newer):
    shape(tmp_path)
    with _session(tmp_path, ["h1.h"]) as s:
        _f9(s, DONE)
        _f9(s, CURRENT)
        _a_second_after_the_build(s, tmp_path)
        later = _built(tmp_path) + LATER
        os.utime(str(tmp_path / newer), (later, later))
        _f9_compiles_again(s, tmp_path)


# @scenario SC-compile-45
def test_a_header_that_cannot_be_read_counts_as_newer(tmp_path):
    """The build is tried, so the compiler says what is wrong with it."""
    file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
    _pair(tmp_path)
    with _session(tmp_path, ["h1.h"]) as s:
        _f9(s, DONE)
        _f9(s, CURRENT)
        (tmp_path / "h2.h").chmod(0)
        _f9(s, "1 error,")


# How the source names h1.h, and which of its names the window was opened by.
WINDOWS = {
    "edited-in-its-window": (["h1.h"], "h1.h"),
    "another-spelling-first": (["./h1.h", "h1.h"], "h1.h"),
    "a-link-to-it-first": (["l.h", "h1.h"], "h1.h"),
    "the-link-in-the-window-second": (["h1.h", "l.h"], "l.h"),
}


# @scenario SC-compile-45
@pytest.mark.parametrize("case", sorted(WINDOWS))
def test_a_header_with_unsaved_text_is_saved_and_compiled(tmp_path, case):
    """Under whatever name the header is met first, the window's text is saved
    and the source compiled again."""
    includes, opened = WINDOWS[case]
    _pair(tmp_path)
    (tmp_path / "l.h").symlink_to("h1.h")
    with _session(tmp_path, includes, opened=(opened,)) as s:
        s.key(ALT_2, delay=0.6)
        _f9(s, DONE)
        _a_second_after_the_build(s, tmp_path)
        _f9(s, CURRENT)
        s.key(ALT_1, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(ALT_2, delay=0.6)
        _f9_compiles_again(s, tmp_path)
    assert (tmp_path / "h1.h").read_text().startswith(" #ifndef"), (tmp_path / "h1.h").read_text()


# @scenario SC-compile-45
def test_no_to_the_question_about_a_header_counts_for_the_whole_f9(tmp_path):
    """A header with unsaved text was replaced on disk and four include lines
    name it: after No it is not asked again, nothing is written or built, and
    the bottom row says why."""
    _header(tmp_path, "h1.h", [])
    theirs = "/* somebody else's */\n"
    with _session(tmp_path, ["h1.h"] * 4, opened=("h1.h",)) as s:
        s.key(ALT_1, delay=0.6)
        s.key(" ", delay=0.4)
        s.key(ALT_2, delay=0.6)
        (tmp_path / "other").write_text(theirs)
        os.replace(str(tmp_path / "other"), str(tmp_path / "h1.h"))
        _f9(s, ASKED)
        s.key("n", delay=0.8)
        s._drain(NO_BOX_S)
        screen = "\n".join(s.display())
    assert ASKED not in screen, "asked again:\n" + screen
    assert "h1.h was not saved: nothing was built" in screen, screen
    assert _built(tmp_path) == 0.0, "built with the older text"
    assert (tmp_path / "h1.h").read_text() == theirs


# @scenario SC-compile-45
def test_the_look_at_the_headers_leaves_no_file_open(tmp_path):
    """Three headers in a loop, read at every F9: the editor holds no more
    descriptors after several than after one."""
    _three(tmp_path)
    with _session(tmp_path, ["h1.h"]) as s:
        _f9(s, DONE)
        _f9(s, CURRENT)
        before = procinfo.descriptor_targets(s.proc.pid)
        for _ in range(3):
            _f9(s, CURRENT)
        after = procinfo.descriptor_targets(s.proc.pid)
    assert len(after) <= len(before), (before, after)


# @scenario SC-compile-45
def test_a_header_behind_a_response_file_is_compiled_again(tmp_path):
    """CMPFLAGS may name a file of options: a header found through it is
    compiled again when it changes."""
    header = tmp_path / "inc" / "h1.h"
    header.parent.mkdir()
    header.write_text("#define H1 1\n")
    (tmp_path / "flags").write_text("-Iinc\n")
    (tmp_path / "main.c").write_text('#include "h1.h"\nint main(void) { return 0; }\n')
    project = ("#\n# xwpe - project-file: p.prj\n#\n\nCMP=\tgcc\nCMPFLAGS=\t@flags\n"
               "LDFLAGS=\nEXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tmain.c\n\n")
    (tmp_path / "p.prj").write_text(project)
    made = tmp_path / "main.o"
    with WpeSession(str(tmp_path), project, filename="p.prj",
                    env_extra={"XWPE_UI_TRACE": str(tmp_path / "ui.trace")}) as s:
        _f9(s, "Run it")          # the project's own options are asked about once
        s.key(RUN_IT, delay=0.8)
        assert wait_screen(s, DONE, tmo=BUILD_WAIT), "\n".join(s.display())
        _f9(s, CURRENT)
        old = made.stat().st_mtime_ns
        header.write_text("#define H1 1234\n")
        later = old / 1e9 + LATER
        os.utime(str(header), (later, later))
        s.key(F9, delay=0.8)
        assert wait_until(s, lambda: made.stat().st_mtime_ns > old, BUILD_WAIT,
                          what="a new object"), "\n".join(s.display())
