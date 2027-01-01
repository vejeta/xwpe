"""A yes to a hosted engine's write outside the opened folder lands on disk.

The engine runs in a sandbox that does not show such a file: its own write would stay in the sandbox's
memory while the pane said "edited".  The editor writes the text its box showed, by its own write owner,
and answers the engine with what was done; an outside Read the user allows is answered with the text.
Where the engine's own write lands (AIHostWrite, no sandbox) it goes on as it was.

Each row starts a stand-in `claude` that asks as the real one does, writes in its own sandbox only when it
is told yes, and reports the answers.  No row reads or writes the real home.
"""
import json
import sys
import textwrap

import pytest
from build_config import requires
from contain_support import read_text
from host_tools import needs
from test_ai_contain_engine_home import Engine, WAIT_S, home, logged_in, put  # noqa: F401  (home is a fixture)
from wpe_driver import wait_screen, wait_until, wait_review_answerable

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

OLD = "one\ntwo\n"
NEW = "one\nTWO\n"
WROTE = "the editor wrote it for the engine"
CUT_AT = 65536

STANDIN = textwrap.dedent('''\
    #!PYTHON
    import json, os, sys

    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()

    def does(tool, inp):
        path = inp["file_path"]
        if tool == "Write":
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as fh:
                fh.write(inp["content"])
        elif tool == "Edit":
            text = open(path).read().replace(inp["old_string"], inp["new_string"], 1)
            with open(path, "w") as fh:
                fh.write(text)

    sys.stdin.readline()
    steps = json.load(open("probes.json"))["steps"]
    emit({"type": "system", "subtype": "init", "session_id": "m", "tools": ["Read", "Write", "Edit"],
          "mcp_servers": [], "plugins": [], "permissionMode": "default", "cwd": os.getcwd()})
    answers = []
    for n, (tool, inp) in enumerate(steps):
        tid = "t%d" % n
        emit({"type": "assistant", "message": {"id": "m%d" % n, "usage": {"input_tokens": 1},
              "content": [{"type": "tool_use", "id": tid, "name": tool, "input": inp}]}})
        emit({"type": "control_request", "request_id": "r%d" % n, "request": {
            "subtype": "can_use_tool", "tool_name": tool, "tool_use_id": tid, "input": inp}})
        a = json.loads(sys.stdin.readline())["response"]["response"]
        failed = a["behavior"] != "allow"
        if not failed:
            try:
                does(tool, inp)
            except OSError as e:
                failed = True
                a["error"] = str(e)
        answers.append(a)
        emit({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": tid,
              "is_error": failed, "content": a.get("message", "done")}]}})
    with open("report.json.tmp", "w") as fh:
        json.dump(answers, fh)
    os.replace("report.json.tmp", "report.json")
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "STANDINDONE"})
''').replace("PYTHON", sys.executable)


def write(path, text=NEW):
    return ["Write", {"file_path": str(path), "content": text}]


def edit(path, old="two", new="TWO"):
    return ["Edit", {"file_path": str(path), "old_string": old, "new_string": new}]


def read(path):
    return ["Read", {"file_path": str(path)}]


def engine(tmp_path, home, steps, **kw):
    """The editor with the stand-in that asks for @steps, one after the other."""
    logged_in(home)
    e = Engine(tmp_path, home, "hosted", probes={"steps": steps}, **kw)
    put(e.claude, STANDIN)
    return e


def asked(e, words, key, nth=1):
    """Wait for the @nth box that holds @words and answer it with @key."""
    assert wait_screen(e.s, words, WAIT_S), "no box:\n" + "\n".join(e.s.display()) + read_text(e.trace)[-1500:]
    e.s.key(key, delay=0.8)


def ended(e):
    """The answers the engine got, once its turn is over."""
    answers = e.report()
    e.turn_over()
    return answers


OUTSIDE = "outside the workspace"


# @scenario SC-ai-host-outside-write-lands
@pytest.mark.parametrize("step", [write, edit], ids=["write", "edit"])
@pytest.mark.parametrize("where", ["home", "tmp"])
def test_a_yes_to_a_change_outside_lands_and_is_told(tmp_path, home, step, where):
    note = put((home if where == "home" else tmp_path) / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [step(note)]) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        answers = ended(e)
        pane = e.pane(WROTE)
    assert note.read_text() == NEW
    assert answers[0]["behavior"] == "deny" and "the editor has written it" in answers[0]["message"], answers
    assert "%d bytes" % len(NEW) in answers[0]["message"], answers
    assert WROTE in pane, pane
    assert "[agent] edited" not in pane, pane


# @scenario SC-ai-host-outside-write-new
def test_a_new_file_outside_is_made(tmp_path, home):
    put(home / "outside" / "other", "x\n")
    note = home / "outside" / "new.txt"
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        ended(e)
    assert note.read_text() == NEW


# @scenario SC-ai-host-outside-write-unsaved
def test_a_change_outside_under_unsaved_text_is_warned_about(tmp_path, home):
    """The file is open beside the project with words typed in it: the box says they go, Undo has them."""
    note = put(home / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note)]) as e:
        for key in ("\033OR", str(note), "\r"):
            e.s.key(key, delay=0.8)
        e.s.key("mine ", delay=0.5)
        e.s.key("\0331", delay=0.8)
        e.ask()
        assert wait_screen(e.s, "text you have not saved", WAIT_S), "\n".join(e.s.display())
        asked(e, OUTSIDE, "y")
        ended(e)
        wait_review_answerable(e.s, str(e.trace))
        e.s.key("a", delay=0.8)
        e.s.key("\0333", delay=0.8)
        e.s.key("\x15", delay=0.8)
        window = "\n".join(e.s.display())
    assert note.read_text() == NEW
    assert "mine one" in window, window


# @scenario SC-ai-host-outside-write-folder
@pytest.mark.parametrize("folders", ["a/b", "/".join("d%d" % n for n in range(40))], ids=["two", "forty"])
def test_a_new_file_in_a_folder_that_is_not_there_gets_its_folder(tmp_path, home, folders):
    put(home / "outside" / "other", "x\n")
    note = home / "outside" / folders / "new.txt"
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        answers = ended(e)
        pane = e.pane("the editor made its folder")
    assert note.read_text() == NEW, answers
    assert "the editor has written it" in answers[0]["message"], answers
    assert "the editor made its folder" in pane and WROTE in pane, pane


# @scenario SC-ai-host-outside-write-folder-no
@pytest.mark.parametrize("why", ["said no", "a link put there", "closed"])
def test_a_folder_that_is_not_there_is_not_made_for_nothing(tmp_path, home, why):
    """After a no, behind a link put there after the box, and in a folder closed to writing nothing is made."""
    top = put(home / "outside" / "other", "x\n").parent
    away = put(home / "away" / "other", "x\n").parent
    note = top / "a" / "b" / "new.txt"
    closed_to_writing = 0o555
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        assert wait_screen(e.s, OUTSIDE, WAIT_S), "\n".join(e.s.display())
        if why == "a link put there":
            (top / "a").symlink_to(away)
        elif why == "closed":
            top.chmod(closed_to_writing)
        e.s.key("n" if why == "said no" else "y", delay=0.8)
        answers = ended(e)
        pane = e.pane("turn complete")
    assert sorted(p.name for p in away.iterdir()) == ["other"], answers
    left = {"other", "a"} if why == "a link put there" else {"other"}
    assert {p.name for p in top.iterdir()} == left, answers
    assert answers[0]["behavior"] == "deny" and "the editor has written it" not in answers[0]["message"], answers
    assert WROTE not in pane and "the editor made its folder" not in pane, pane


# @scenario SC-ai-host-outside-write-folder-way
def test_a_folder_is_made_behind_one_that_may_only_be_gone_through(tmp_path, home):
    """The folders above his own may be closed to reading, as another user's home is."""
    way = put(home / "outside" / "way" / "mine" / "other", "x\n").parent.parent
    note = way / "mine" / "new" / "new.txt"
    only_through, as_before = 0o311, 0o755
    way.chmod(only_through)
    try:
        with engine(tmp_path, home, [write(note)]) as e:
            e.ask()
            asked(e, OUTSIDE, "y")
            answers = ended(e)
    finally:
        way.chmod(as_before)
    assert note.is_file() and note.read_text() == NEW, answers


# @scenario SC-ai-host-outside-write-first-credential
@pytest.mark.parametrize("place", [".ssh/id_new", ".aws/credentials", ".config/gh/hosts.yml", ".claude-other/login"])
def test_a_first_file_in_a_place_of_credentials_is_refused_like_the_second(tmp_path, home, place):
    """The place is not there yet: it is known by its name, and nobody is asked."""
    note = home / place
    assert not note.parent.exists()
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        answers = e.report()
        shown = "\n".join(e.s.display())
    assert "your credentials are kept in" in answers[0]["message"], answers
    assert OUTSIDE not in shown and not note.parent.exists(), shown


# @scenario SC-ai-host-outside-write-no
def test_a_no_changes_nothing_and_nothing_is_called_edited(tmp_path, home):
    note = put(home / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        asked(e, OUTSIDE, "n")
        answers = ended(e)
        pane = e.pane("turn complete")
    assert note.read_text() == OLD
    assert answers[0] == {"behavior": "deny", "message": "Denied by the user"}
    assert "[agent] edited" not in pane and WROTE not in pane, pane


# @scenario SC-ai-host-outside-write-twice
def test_a_second_write_starts_from_the_text_on_disk(tmp_path, home):
    note = put(home / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note), edit(note, "TWO", "2")]) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        assert wait_until(e.s, lambda: read_text(e.trace).count("host write by the editor") == 1, WAIT_S,
                          what="the first write"), read_text(e.trace)[-1500:]
        asked(e, "Edit", "y")
        answers = ended(e)
    assert note.read_text() == "one\n2\n", answers


# @scenario SC-ai-host-outside-write-listed
def test_a_folder_in_host_writes_is_written_by_the_engine(tmp_path, home):
    note = put(home / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note)], env={"XWPE_AI_HOST_WRITE": str(note.parent)}) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        answers = ended(e)
        pane = e.pane("[agent] edited")
    assert answers[0]["behavior"] == "allow", answers
    assert note.read_text() == NEW
    assert "[agent] edited" in pane and WROTE not in pane, pane


# @scenario SC-ai-host-outside-write-unheld
def test_without_a_sandbox_the_engine_writes_itself(tmp_path, home):
    note = put(home / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note)], config=["AIContain : off"]) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        answers = ended(e)
    assert answers[0]["behavior"] == "allow", answers
    assert note.read_text() == NEW


# @scenario SC-ai-host-outside-write-link
def test_a_link_put_there_after_the_box_is_not_followed(tmp_path, home):
    note = put(home / "outside" / "note.txt", OLD)
    other = put(home / "other" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        assert wait_screen(e.s, OUTSIDE, WAIT_S), "\n".join(e.s.display())
        note.parent.rename(home / "aside")
        note.parent.symlink_to(other.parent)
        e.s.key("y", delay=0.8)
        answers = ended(e)
        pane = e.pane("turn complete")
    assert other.read_text() == OLD and (home / "aside" / "note.txt").read_text() == OLD
    assert answers[0]["behavior"] == "deny" and "the editor has written it" not in answers[0]["message"], answers
    assert WROTE not in pane and "[agent] edited" not in pane, pane


# @scenario SC-ai-host-outside-credentials
@pytest.mark.parametrize("step", [write, read], ids=["write", "read"])
def test_a_place_of_credentials_stays_hidden(tmp_path, home, step):
    key = put(home / ".ssh" / "id_x", "SECRET\n")
    with engine(tmp_path, home, [step(key)]) as e:
        e.ask()
        answers = ended(e)
    assert key.read_text() == "SECRET\n"
    assert answers[0]["behavior"] == "deny" and "SECRET" not in answers[0]["message"], answers
    assert "hides on purpose" in answers[0]["message"], answers


# @scenario SC-ai-host-outside-read
@pytest.mark.parametrize("size", ["small", "long"])
def test_an_allowed_read_outside_is_answered_with_the_text(tmp_path, home, size):
    text = OLD if size == "small" else "\u00e9" * CUT_AT
    note = put(home / "outside" / "note.txt", text)
    with engine(tmp_path, home, [read(note)]) as e:
        e.ask()
        asked(e, "Allow this read?", "y")
        answers = ended(e)
    message = answers[0]["message"]
    if size == "small":
        assert message.endswith("\n" + OLD), message
        assert "use Write with the whole new text" in message, "the engine's own Edit finds no file:\n" + message
    else:
        assert "do not send it back with Write" in message, message[:400]
        assert message.count("\u00e9") == CUT_AT // 2 and "only its first %d bytes" % CUT_AT in message, message[:400]


# @scenario SC-ai-host-outside-revert
def test_r_in_the_review_leaves_what_the_editors_own_agent_leaves(tmp_path, home):
    """The checkpoint took the old text of the file before the write, so `r` puts it back and no copy lies beside it."""
    note = put(home / "outside" / "note.txt", OLD)
    with engine(tmp_path, home, [write(note)]) as e:
        e.ask()
        asked(e, OUTSIDE, "y")
        ended(e)
        wait_review_answerable(e.s, str(e.trace))
        shown = "\n".join(e.s.display())
        assert note.read_text() == NEW, shown
        e.s.key("r", delay=1.5)
        shown += "\n".join(e.s.display())
    assert note.read_text() == OLD, shown
    assert not (note.parent / "note.txt.ai-bak").exists(), shown
