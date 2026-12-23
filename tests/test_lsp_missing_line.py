"""The one-line box that says a language server is missing keeps its end.

The end of these lines says what to install.  A screen of 80 columns draws a
box line of at most 74 cells, so each line is written to fit that, and the
box shows it whole.
"""
import os

import pytest

from wpe_driver import WpeSession

ALT_Q = "\033q"
BOX_WAIT_S = 6
ONLY = ("sh", "sleep", "cat", "env")

# (file, seed, the last words of the line)
MISSING = [
    ("a.py", "x = 1\n", "python3-pylsp)."),
    ("a.go", "package main\n", "has go install)."),
]


def _path_without_servers(tmp_path):
    """A PATH that holds the shell and little else, so no server is found."""
    only = tmp_path / "onlybin"
    only.mkdir()
    for name in ONLY:
        os.symlink("/usr/bin/" + name, str(only / name))
    return str(only)


def _screen(w):
    return "\n".join(w.display())


# @scenario SC-lsp-missing
@pytest.mark.parametrize("cols", [80, 120])
@pytest.mark.parametrize("name,seed,end", MISSING)
def test_a_missing_language_server_line_is_whole_at_80_columns(
        tmp_path, name, seed, end, cols):
    """Alt-Q on a file whose language server is not installed: the box shows
    the line to its last word at 80 columns and wider."""
    env = {"PATH": _path_without_servers(tmp_path)}
    with WpeSession(str(tmp_path), seed, filename=name, wait=1.5,
                    env_extra=env, cols=cols) as w:
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=1.0)
        assert "PATH" in _screen(w) or "language server" in _screen(w), \
            _screen(w)
        assert end in _screen(w), _screen(w)
