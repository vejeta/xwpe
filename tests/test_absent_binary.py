"""A row that names the graphical editor skips only where none was asked for.

A job that builds the terminal editor alone (no X, no Wayland) has no `xwpe`
and its graphical rows skip by name.  A job whose terminal editor says it has
X or Wayland and that lost its `xwpe` (a link not made, a mistyped XWPE_BIN)
must not read as green: the row errors.
"""
import build_config


def _terminal_build(monkeypatch, **words):
    monkeypatch.setattr(build_config, "features", lambda binary=None: dict(words))


def test_no_graphical_editor_beside_a_terminal_only_build_is_a_skip(monkeypatch, tmp_path):
    _terminal_build(monkeypatch, **{"with-x": False, "with-wayland": False})
    reason = build_config.absent_binary(str(tmp_path / "xwpe"))
    assert reason and reason.startswith(build_config.NOT_BUILT), reason


def test_no_graphical_editor_beside_a_build_that_has_one_is_not_excused(monkeypatch, tmp_path):
    for word in ("with-x", "with-wayland"):
        _terminal_build(monkeypatch, **{"with-x": False, "with-wayland": False, word: True})
        assert build_config.absent_binary(str(tmp_path / "xwpe")) is None, word


def test_a_graphical_editor_that_is_there_is_never_absent(monkeypatch, tmp_path):
    _terminal_build(monkeypatch, **{"with-x": False, "with-wayland": False})
    (tmp_path / "xwpe").write_text("")
    assert build_config.absent_binary(str(tmp_path / "xwpe")) is None


def test_a_terminal_editor_that_cannot_say_what_it_has_is_not_excused(monkeypatch, tmp_path):
    def cannot(binary=None):
        raise build_config.BuildUnknown("no such editor")
    monkeypatch.setattr(build_config, "features", cannot)
    assert build_config.absent_binary(str(tmp_path / "xwpe")) is None
