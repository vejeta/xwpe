"""An accepted assistant edit that joins a line as wide as the window with the
next: the line that was joined has no breakpoint any more, whatever the width
of the first line is (a line of exactly Max. Columns letters is the edge)."""
import pytest

from test_buffer_owner import _accept_edit, _ai_env, _toggle_breakpoint_at
from wpe_driver import WpeSession


# @scenario SC-edit-model-26
@pytest.mark.parametrize("n", [38, 39, 40, 41])
def test_a_breakpoint_goes_with_the_line_an_accepted_edit_joins(tmp_path, n):
    """Max. Columns 40.  The first line has @n letters, the second holds a
    breakpoint; the edit joins them, and the joined line wraps.  The breakpoint
    is on a line, never on the row that goes on: it is gone after the edit,
    for a first line of 38, 39, 40 and 41 letters alike."""
    first = "/*" + "x" * (n - 2)
    seed = "int a;\n" + first + "\nbbb();\n*/\nint c;\n"
    new = "int a;\n" + first + "bbb();\n*/\nint c;\n"
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[General]\nMaxColumn : 40\n")
    env = dict(_ai_env(tmp_path, new), HOME=str(tmp_path))
    with WpeSession(str(tmp_path), seed, env_extra=env) as s:
        row = next(i for i, r in enumerate(s.display()) if "bbb();" in r) - 2
        _toggle_breakpoint_at(s, row)
        assert s.breakpoint_lines(), "the breakpoint was set on the line to be joined"
        _accept_edit(s, tmp_path)
        assert s.breakpoint_lines() == [], "a breakpoint on a row that goes on"
