"""Alt-G is Go to Line under xwpe whatever the assistant does; Alt-A is the assistant's door.

The programming layer reads its keys before the editing layer, so a
programming key on Alt-G used to hide Go to Line under xwpe.  The assistant
now lives on Alt-A.  These rows press Alt-G under xwpe with the assistant on
and off and check that line 3 takes the next typed letter, and that the old
key no longer paints the assistant's dropdown while Alt-A does.
"""
import pytest
from build_config import requires_gui
from conftest import changed_pixels

AI_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "ok",
}
AI_OFF_ENV = {"XWPE_AI_BACKEND": "mock"}
AI_TRACE = "ai.trace"
PAINTED_PIXELS = 2000              # a dropdown that painted changes far more than this
GOTO_LINE = 3


def _goto_line_three_by_alt_g(xwpe):
    """Alt-G, the line number, Return, then a marker: the file shows where the cursor went."""
    xwpe.key("alt+g", delay=0.8)
    xwpe.type(str(GOTO_LINE))
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died on Alt-G"
    lines = xwpe.saved_text().splitlines()
    assert len(lines) >= GOTO_LINE and lines[GOTO_LINE - 1].startswith("X"), \
        "Alt-G did not go to line 3, got %r" % xwpe.saved_text()


# @scenario SC-ai-menu-02
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_alt_g_is_go_to_line_with_the_assistant_on(xwpe):
    _goto_line_three_by_alt_g(xwpe)


# @scenario SC-ai-menu-02
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_OFF_ENV], indirect=True)
def test_alt_g_is_go_to_line_with_the_assistant_off(xwpe):
    _goto_line_three_by_alt_g(xwpe)


# @scenario SC-ai-menu-01
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [dict(AI_ENV, XWPE_AI_TRACE=AI_TRACE)], indirect=True)
def test_alt_a_opens_the_assistant_dropdown(tmp_path, xwpe):
    before = xwpe.screenshot()
    xwpe.key("alt+a", delay=1.0)
    menu = xwpe.screenshot()
    xwpe.key("Escape", delay=0.5)
    assert xwpe.proc.poll() is None, "xwpe died on Alt-A"
    assert changed_pixels(before, menu) > PAINTED_PIXELS, \
        "Alt-A did not paint the assistant's dropdown"
    trace = (tmp_path / AI_TRACE).read_text() if (tmp_path / AI_TRACE).exists() else ""
    assert "menu open" in trace, "the assistant's menu was not opened (trace):\n" + trace
