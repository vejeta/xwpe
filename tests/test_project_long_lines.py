"""The install lines of a project, however long and wherever they go on.

A project file is read 255 bytes at a time, and a line goes on in the next read
when it is longer than that or ends in a backslash.  Two readers (Install, and
the project window that writes the file again) each looked for the end of the
line by hand: a long line lost two characters at every read when the project
was saved, and a line that went on into an empty one made them look at the byte
before the buffer, or write there (red under the sanitizer build only).

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_long_lines.py
"""
import pytest

from host_tools import needs
from test_project_hold import THIS_PROJECT, _add_member, _files, _open_project, _session, _wait_member_written
from test_startplan import _screen
from test_startplan_run import ALT_L, RUN_IT, RUN_WAIT
from wpe_driver import wait_screen, wait_until

READ = 255                      # what one read of the project file takes
WORD = "".join("%04d-" % i for i in range(180))          # 900 characters, no two pieces alike

# Lines that go on into an empty one, or are cut where only one character of the command was read.
AWKWARD = {
    "install-goes-on": "install:\\\n\n\ttrue\n",
    "comment-goes-on": "install:\n\t# a note\\\n\n\ttrue\n",
    "command-goes-on": "install:\n\ttrue\\\n\n",
    "backslash-ends-the-read": "install:\n\t#%s\\\n\n\ttrue\n" % ("c" * (READ - 3)),
    "one-character-read": "install:\n\t%s%s\n" % (" " * (READ - 2), "true"),
    "no-line-end": "install:\n\ttrue\\",
}


def _project(tmp_path, install):
    _files(tmp_path)
    (tmp_path / "m.c").write_text("int main(void) { return 0; }\n")
    (tmp_path / "p.prj").write_text(THIS_PROJECT + "\n" + install)


# @scenario SC-compile-39
def test_a_long_install_line_is_whole_after_the_project_is_written_again(tmp_path):
    """Add Item writes the project: the install line of 900 characters is in it as it was."""
    _project(tmp_path, "install:\n\techo %s\n" % WORD)
    with _session(tmp_path) as s:
        _open_project(s)
        _add_member(s)
        _wait_member_written(s, tmp_path / "p.prj", "e.c")
    text = (tmp_path / "p.prj").read_text().split("install:", 1)[1]
    assert "".join(text.replace("\\\n", "").split()) == "echo" + WORD, text


# @scenario SC-compile-39
@pytest.mark.parametrize("end", ["", "\n"], ids=["no-line-end", "line-end"])
def test_a_last_install_line_that_ends_in_a_backslash_comes_back_with_its_bytes(tmp_path, end):
    """Nothing follows the last line of the file, so its backslash joins nothing: it was left out."""
    lines = "install:\n\techo first\n\techo second\\" + end
    _project(tmp_path, lines)
    with _session(tmp_path) as s:
        _open_project(s)
        _add_member(s)
        _wait_member_written(s, tmp_path / "p.prj", "e.c")
        assert "Left out of the project" not in _screen(s), _screen(s)
    assert (tmp_path / "p.prj").read_text().endswith("\n" + lines), (tmp_path / "p.prj").read_text()


# @scenario SC-compile-39
@needs("gcc")
@pytest.mark.parametrize("install", list(AWKWARD.values()), ids=list(AWKWARD))
def test_an_install_line_that_goes_on_is_read_and_written(tmp_path, install):
    """The project opens, is written again and is installed: the editor lives and nothing is read
    or written outside its buffers."""
    _project(tmp_path, install)
    with _session(tmp_path) as s:
        _open_project(s)
        _add_member(s)
        _wait_member_written(s, tmp_path / "p.prj", "e.c")
        assert s.alive()
    _project(tmp_path, install)
    with _session(tmp_path) as s:
        _open_project(s)
        s.key(ALT_L, delay=0.8)
        assert wait_screen(s, "Command from p.prj", tmo=RUN_WAIT), _screen(s)
        s.key(RUN_IT, delay=0.8)
        assert wait_until(s, lambda: "Command from" not in _screen(s), RUN_WAIT, what="the box to go")
        assert s.alive()
