"""A refusal that fills a pane row to the width leaves the pane readable from its first column.

The refusal of a start is written row by row at the end of the transcript, with
the caret on the row just written.  A row that is the pane's width plus a break
space put that caret one column past the view and the pane scrolled sideways:
the start of the refusal was off the left edge.  The folder named in the refusal
is made as long as it takes for one row to be exactly full at the width the
refusal wraps to, so the row holds for any home path.
"""
from pathlib import Path

from build_config import requires
from host_tools import needs

from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run
from test_ai_contain_host_names import _config_env, _credentials

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

PANE_WIDTH = 77   # the wrap width of the 80-column test terminal
LONGEST_FOLDER_NAME = 60
REFUSAL = ("[agent] could not start claude-code: [AI] not started: AIHostRead lists %s, "
           "which is, or lies inside, a place your credentials are kept in.")


def _rows_filled_with_a_break_space(text, width):
    """How many rows of `text`, wrapped at `width` by a wrapper that lets a break space hang, end that way."""
    hanging = 0
    while len(text) > width:
        if text[width] == " ":
            hanging += 1
            text = text[width + 1:]
            continue
        space = text.rfind(" ", 1, width)
        text = text[space + 1:] if space > 0 else text[width:]
    return hanging


def _folder_name_that_fills_a_row(folder):
    """A folder name under `folder` that makes one refusal row exactly the pane width plus a break space."""
    for length in range(1, LONGEST_FOLDER_NAME):
        name = "d" * length
        if _rows_filled_with_a_break_space(REFUSAL % (folder / name), PANE_WIDTH):
            return name
    raise AssertionError("no folder name up to %d characters fills a row" % LONGEST_FOLDER_NAME)


# @scenario SC-ai-chat-72
def test_a_refusal_with_a_row_filled_to_the_width_is_read_from_its_first_column(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    gh = home / ".config" / "gh"
    listed = gh / _folder_name_that_fills_a_row(gh)
    listed.mkdir()
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(listed), **_config_env(home)},
              wait_for_report=False)
    lines = run.pane.splitlines()
    assert any(line.startswith("[agent] could not start") for line in lines), \
        "the start of the refusal is scrolled off the left edge:\n" + run.pane
    assert not any(line.startswith(" ") for line in lines), "a row starts with a break space:\n" + run.pane
