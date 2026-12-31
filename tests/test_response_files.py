"""CMPFLAGS may name a file of options, @file.  F9 compiles with what stands in
its window, and goes on when the folder it is in does not answer.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_response_files.py
"""
import os

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
from host_tools import needs  # noqa: E402
from test_dead_mount import _editor_over_python_files, dead_mount  # noqa: E402
from test_dead_mount_work import _refusal_read_and_closed  # noqa: E402
from wpe_driver import WpeSession, wait_screen, wait_until  # noqa: E402

pytestmark = needs("gcc")

F9 = "\033[20~"
ALT_1, ALT_2, ALT_3 = "\0331", "\0332", "\0333"      # in the order the files are opened, the project's last
RUN_IT = "r"
BUILD_WAIT = 40
PAST_JUST_SILENT_S = 4.5             # a folder silent a moment ago is given only a short time to answer
DONE = "Success"
CURRENT = "nothing to build"
TRUSTED_S = 0.5                      # within the second in which a folder's last answer is taken for good
ASKED = "replaced on disk"
SOURCE = ("#ifndef K\n#define K 1\n#endif\n#ifndef J\n#define J 1\n#endif\n"
          "int main(void) { return 10 * J + K; }\n")


def _screen(s):
    return "\n".join(s.display())


def _session(ws, flags, opened, also=(), tools=None):
    """The project of main.c, compiled with the words @flags; the windows of @opened and @also come before its own."""
    (ws / "main.c").write_text(SOURCE)
    project = ("#\n# xwpe - project-file: p.prj\n#\n\nCMP=\tgcc\nCMPFLAGS=\t%s\n"
               "LDFLAGS=\nEXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tmain.c\n\n" % flags)
    env = {"XWPE_UI_TRACE": str(ws / "ui.trace")}
    if tools:
        env["XWPE_TEST_TOOLS"] = tools
    return WpeSession(str(ws), project, filename="p.prj", args=(opened,) + also, cols=100, env_extra=env)


def _returns(ws):
    try:
        return gui_owner.run_tool([str(ws / "p")], 10).returncode
    except OSError:
        return None


def _first_f9(s, said=DONE):
    """F9 with a yes to the project's own options, which are asked about once."""
    s.key(F9, delay=0.8)
    assert wait_screen(s, "Run it", tmo=BUILD_WAIT), _screen(s)
    s.key(RUN_IT, delay=0.8)
    assert wait_screen(s, said, tmo=BUILD_WAIT), _screen(s)


def _f9_gives(s, ws, value):
    s.key(F9, delay=0.8)
    assert wait_until(s, lambda: _returns(ws) == value, BUILD_WAIT, what="the new program"), \
        "returns %s:\n%s" % (_returns(ws), _screen(s))


def _typed_in_window_1(s, text):
    s.key(ALT_1, delay=0.6)
    s.key(text, delay=0.6)
    s.key(ALT_2, delay=0.6)


# The compiler's words, the files of options, and the one open in a window.
SPELLED = {
    "beside-the-project": ("@flags", {"flags": "-DK=2\n"}, "flags"),
    "in-a-folder": ("@opt/flags", {"opt/flags": "-DK=2\n"}, "opt/flags"),
    "named-by-another": ("@flags", {"flags": "@more\n", "more": "-DK=2\n"}, "more"),
}


# @scenario SC-compile-45
@pytest.mark.parametrize("case", sorted(SPELLED))
def test_the_typed_options_are_saved_and_compiled_with(tmp_path, case):
    """Before the first build and after one."""
    words, files, opened = SPELLED[case]
    for name, text in files.items():
        (tmp_path / name).parent.mkdir(exist_ok=True)
        (tmp_path / name).write_text(text)
    with _session(tmp_path, words, opened) as s:
        _typed_in_window_1(s, "-DJ=3 ")
        _first_f9(s)
        assert _returns(tmp_path) == 32, _screen(s)
        _typed_in_window_1(s, "-DJ=4 ")
        _f9_gives(s, tmp_path, 42)
    assert (tmp_path / opened).read_text().startswith("-DJ=3 "), (tmp_path / opened).read_text()


# @scenario SC-compile-45
def test_a_header_the_typed_options_name_is_followed(tmp_path):
    """The header is found only through the option typed a moment ago: its
    next change is compiled."""
    (tmp_path / "flags").write_text("\n")
    (tmp_path / "k.h").write_text("#define K 2\n")
    with _session(tmp_path, "@flags", "flags") as s:
        _first_f9(s)
        assert _returns(tmp_path) == 11, _screen(s)
        _typed_in_window_1(s, "-include k.h")
        _f9_gives(s, tmp_path, 12)
        (tmp_path / "k.h").write_text("#define K 3 /* now */\n")
        _f9_gives(s, tmp_path, 13)


# @scenario SC-compile-45
def test_no_to_the_save_of_the_options_builds_nothing(tmp_path):
    (tmp_path / "flags").write_text("-DK=2\n")
    theirs = "-DK=7\n"
    with _session(tmp_path, "@flags", "flags") as s:
        _typed_in_window_1(s, "-DJ=3 ")
        (tmp_path / "other").write_text(theirs)
        os.replace(str(tmp_path / "other"), str(tmp_path / "flags"))
        _first_f9(s, ASKED)
        s.key("n", delay=0.8)
        assert wait_screen(s, "flags was not saved: nothing was built"), _screen(s)
    assert not (tmp_path / "p").exists() and not (tmp_path / "main.o").exists()
    assert (tmp_path / "flags").read_text() == theirs


# @scenario SC-compile-45
def test_the_options_are_saved_beside_a_file_of_the_same_name(tmp_path):
    """Two windows called flags, both edited; the one the compiler reads lies under the other."""
    (tmp_path / "sub").mkdir()
    for name in ("flags", "sub/flags"):
        (tmp_path / name).write_text("-DK=2\n")
    with _session(tmp_path, "@flags", "flags", also=("sub/flags",)) as s:
        for window in (ALT_1, ALT_2):
            s.key(window, delay=0.6)
            s.key("-DJ=3 ", delay=0.6)
        s.key(ALT_3, delay=0.6)
        _first_f9(s)
        assert _returns(tmp_path) == 32, _screen(s)


# @scenario SC-compile-45
@dead_mount
def test_the_users_own_options_on_a_folder_that_does_not_answer(tmp_path, monkeypatch):
    """No project: the file stands in the Options of the user, for every C file."""
    config = tmp_path / "home" / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[Language/C]\nCompiler : gcc\nCompilerOptions : @mnt/flags\n")
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/flags",), "-DK=2")
    with WpeSession(str(tmp_path), SOURCE, filename="p.c", args=("mnt/flags",), cols=100,
                    env_extra={"HOME": str(tmp_path / "home"), "XWPE_TEST_TOOLS": "unshare gcc"}) as s:
        s.key(F9, delay=0.8)
        assert wait_screen(s, DONE, tmo=BUILD_WAIT), _screen(s)
        made = (tmp_path / "p.o").stat().st_mtime_ns
        _typed_in_window_1(s, "-DJ=3 ")
        flag.touch()
        s.key(F9, delay=0.8)
        _refusal_read_and_closed(s)
        flag.unlink()
        s._read_for(PAST_JUST_SILENT_S, 0)   # the product's own four seconds, not to be stretched
        s.key(F9, delay=0.8)
        assert wait_until(s, lambda: (tmp_path / "p.o").exists() and
                          (tmp_path / "p.o").stat().st_mtime_ns > made, BUILD_WAIT,
                          what="a new object"), _screen(s)
        assert wait_screen(s, DONE, tmo=BUILD_WAIT), _screen(s)
    assert gui_owner.run_tool([str(tmp_path / "p.e")], 10).returncode == 32


# Where the words of the project lead, and whether the edit is there before the folder dies.
SILENT = {
    "edited": ("@mnt/flags", True),
    "edited-later": ("@mnt/flags", False),
    "named-by-another": ("@near", True),
}


# @scenario SC-compile-45
@dead_mount
@pytest.mark.parametrize("case", sorted(SILENT))
def test_the_options_on_a_folder_that_does_not_answer(tmp_path, monkeypatch, case):
    """F9 says so and starts no compiler, which would wait there; the user
    goes on typing, and F9 builds with it when the folder answers again."""
    words, before = SILENT[case]
    (tmp_path / "near").write_text("@mnt/flags\n")
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/flags",), "-DK=2")
    with _session(tmp_path, words, "mnt/flags", tools="unshare gcc") as s:
        _first_f9(s)
        assert _returns(tmp_path) == 12, _screen(s)
        if before:
            _typed_in_window_1(s, "-DJ=3 ")
        else:                                # the folder answered an F9 a moment before it dies
            s.key(F9, delay=0)
            assert wait_screen(s, CURRENT, tmo=BUILD_WAIT), _screen(s)
            s._read_for(TRUSTED_S, 0)        # the product's own second, not to be stretched
        flag.touch()
        s.key(F9, delay=0.8)
        _refusal_read_and_closed(s)
        if not before:
            _typed_in_window_1(s, "-DJ=3 ")
        flag.unlink()
        s._read_for(PAST_JUST_SILENT_S, 0)   # the product's own four seconds, not to be stretched
        _f9_gives(s, tmp_path, 32)
