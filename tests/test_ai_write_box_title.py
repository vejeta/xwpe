"""The title of the write box keeps the file's name, and the path below the workspace is relative.

A box that asks about a write names the file in its title.  The title is only as wide as the screen,
and a model that writes a long absolute path used to push the file's name off it ("Write
/var/tmp/.../test_probe_nati...", no question mark): a user at 80 columns could not tell which file
was asked about.  The title now keeps the file's name and its nearest folders, and the whole path
stands in the box's first row, relative to the workspace when the file is inside it.
"""
import os

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_trace

POLL_S = 25
SEED = "int main(void){return 0;}\n"
NAME = "caf\u00e9.txt"                     # a letter with an accent in the file's own name
FOLDERS = ["\u00fc" * 25, "x" * 40]         # 50 + 40 bytes of folders, a path of more than 100 bytes

pytestmark = requires("enable-ai")


def _screen(s):
    return "\n".join(s.display())


def _box_rows(s):
    """The rows of the box: from its title to its key row."""
    rows = s.display()
    at = next((i for i, row in enumerate(rows) if " Write " in row), None)
    if at is None:
        return []
    for end in range(at, len(rows)):
        if "y allow" in rows[end]:
            return rows[at:end + 1]
    return rows[at:]


# @scenario SC-ai-agent-172
@pytest.mark.parametrize("how", ["relative", "absolute"])
def test_the_title_names_the_file_and_the_path_inside_the_workspace_is_relative(tmp_path, how):
    folder = tmp_path
    for part in FOLDERS:
        folder = folder / part
    os.makedirs(str(folder))
    relative = "/".join(FOLDERS + [NAME])
    named = relative if how == "relative" else str(tmp_path / relative)
    assert len(relative.encode("utf-8")) > 100
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_MOCK_REPLY": "TOOL write_file %s\nhello\n@@END@@TURN@@DONE ok" % named,
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, cols=80, rows=30, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g", delay=0.5)
        s.key("write it")
        s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "box diff-box settled", POLL_S), _screen(s)
        box = _box_rows(s)
        screen = _screen(s)
    assert box, "no write box:\n" + screen
    assert NAME in box[0], "the title lost the file's name:\n" + screen
    assert "?" in box[0], "the title lost its question:\n" + screen
    assert str(tmp_path) not in "".join(box), "a path inside the workspace is shown whole:\n" + screen


LONG_NAME = "the-same-name-of-a-file-that-is-long.txt"


# @scenario SC-ai-agent-172
@pytest.mark.parametrize("cols", [80, 40])
def test_the_title_fills_the_room_the_box_has_and_ends_with_its_question(tmp_path, cols):
    """A file outside the workspace is shown as named; the title uses all the room of the box, so
    it keeps the end of the name and the question mark even at 40 columns."""
    work = tmp_path / "work"
    work.mkdir()
    far = tmp_path / "one" / "two" / "three"
    far.mkdir(parents=True)
    named = str(far / LONG_NAME)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_MOCK_REPLY": "TOOL write_file %s\nhello\n@@END@@TURN@@DONE ok" % named,
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(work), SEED, cols=cols, rows=30, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g", delay=0.5)
        s.key("write it")
        s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "box diff-box settled", POLL_S), _screen(s)
        box = _box_rows(s)
        screen = _screen(s)
    assert box, "no write box:\n" + screen
    title = box[0]
    assert "?" in title, "the title lost its question:\n" + screen
    kept = LONG_NAME[-12:] if cols >= 80 else LONG_NAME[-4:]      # the owner of cut paths cuts the middle of a name
    assert kept + " ?" in title, "the title lost the end of the file's name:\n" + screen
