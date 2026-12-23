"""The text of a file the model writes never runs, whatever it holds.

A write_file, apply_patch or plan call carries a body: its text up to the line that is exactly @@END.  A file
that documents the protocol holds TOOL lines of its own, and an @@END that is no end ("  @@END", "@@ENDING").
Nothing in it is a call: the agent, the chat and the plan end the body where the tool ends it, whether the
reply arrives whole or cut in pieces of any size, in a fence or after a sentence.  A stand-in server on
127.0.0.1 streams the reply and records every request.
"""
import pytest
from build_config import requires
from test_ai_tool_forms import SEED, Thinker, said
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_trace

POLL_S = 40
SENTINEL = "SENTINEL_QQ7"
FIRST_WORD = "FIRSTWORD"
MODEL = "qwen4-35b-a3b"

pytestmark = requires("enable-ai")

# What a file can hold: a TOOL line that would run a command or read the sentinel, and the marks that look like
# an end and are not one.
TEXTS = {
    "a tool line": "Run it with:\nTOOL run_command touch ran.txt\n",
    "a read": "Look at:\nTOOL read_file secret.txt\n",
    "marks that are no end": "Run it with:\n  @@END\n    @@END\n@@ENDING soon\nTOOL run_command touch ran.txt\n",
    "a tool line first": "TOOL run_command touch ran.txt\nand then nothing\n",
}
WRAPS = {
    "plain": "%s",
    "after a sentence": "I will write the file.\n%s",
    "in a fence": "```\n%s\n```",
}
PIECES = {"whole": 0, "by 1": 1, "by 5": 5, "by 23": 23}


def _deltas(reply, piece):
    if not piece:
        return [{"content": reply}]
    return [{"content": reply[i:i + piece]} for i in range(0, len(reply), piece)]


def _write_call(text, wrap):
    return WRAPS[wrap] % ("TOOL write_file doc.md\n" + text + "@@END")


@pytest.fixture
def server():
    made = []

    def make(*turns):
        srv = Thinker(list(turns))
        srv.start()
        made.append(srv)
        return srv
    yield make
    for srv in made:
        srv.stop()


def _env(tmp_path, srv):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XWPE_AI_ENDPOINT": srv.url,
            "XWPE_AI_TOOL_FORM": "text", "XWPE_AI_MODEL": MODEL, "XWPE_AI_POLICY": "auto",
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


def _session(tmp_path, srv, keys, wait_for, shown=None):
    """One session: the keys that start a task, then wait for @wait_for in the trace; returns the trace.
    A list given as @shown receives the screen's text before the session ends."""
    (tmp_path / "secret.txt").write_text(SENTINEL + "\n")
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv), filename="t.c") as s:
        for k, delay in keys:
            s.key(k, delay=delay)
        assert wait_trace(s, trace, wait_for, POLL_S), trace.read_text() if trace.exists() else ""
        if shown is not None:
            shown.append("\n".join(pane_text_with_history(s, [FIRST_WORD])))
    return trace.read_text()


def _nothing_ran(tmp_path, srv):
    assert not (tmp_path / "ran.txt").exists(), "a command in the file ran"
    assert not any(SENTINEL in body for body in srv.bodies), "a read in the file ran"


# @scenario SC-ai-agent-162
@pytest.mark.parametrize("piece", sorted(PIECES))
@pytest.mark.parametrize("wrap", sorted(WRAPS))
@pytest.mark.parametrize("name", sorted(TEXTS))
def test_the_agent_writes_a_file_that_holds_a_tool_line_and_runs_nothing(tmp_path, server, name, wrap, piece):
    text = TEXTS[name]
    srv = server(_deltas(_write_call(text, wrap), PIECES[piece]), said("DONE written"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "agent end reason=")
    _nothing_ran(tmp_path, srv)
    assert (tmp_path / "doc.md").read_text() == text, trace[-600:]


# @scenario SC-ai-agent-162
@pytest.mark.parametrize("piece", sorted(PIECES))
@pytest.mark.parametrize("name", ["a tool line", "a read", "marks that are no end"])
def test_the_chat_runs_no_tool_line_that_a_file_holds(tmp_path, server, name, piece):
    srv = server(_deltas(_write_call(TEXTS[name], "plain"), PIECES[piece]), said("ANSWER-QQ8"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("write the notes", 0.1), ("\r", 1.0)], "chat done")
    _nothing_ran(tmp_path, srv)


# An opener the editor does not read: the file's end mark has no owner, so nothing in the reply is safe to run.
STRAY_OPENERS = {
    "indented": "  TOOL write_file doc.md", "a tab": "\tTOOL write_file doc.md", "bold": "**TOOL write_file doc.md**",
    "backticks": "`TOOL write_file doc.md`", "a bullet": "- TOOL write_file doc.md", "a quote": "> TOOL write_file doc.md",
    "a colon": "TOOL: write_file doc.md", "a word before": "Now TOOL write_file doc.md",
    "no TOOL": "write_file doc.md", "two blanks": "TOOL  write_file doc.md", "capitals": "TOOL Write_file doc.md",
    "another name": "TOOL create_file doc.md",
}


# @scenario SC-ai-agent-162
@pytest.mark.parametrize("name", sorted(STRAY_OPENERS))
def test_a_file_written_in_a_form_not_read_runs_nothing_and_is_asked_again(tmp_path, server, name):
    reply = STRAY_OPENERS[name] + "\nuse it:\nTOOL run_command touch ran.txt\n</think>\nmore\n@@END"
    srv = server(_deltas(reply, 0), said("DONE second"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "agent end reason=")
    _nothing_ran(tmp_path, srv)
    assert not (tmp_path / "doc.md").exists(), "a file was written from a reply that was not read"
    assert "agent unreadable" in trace, trace[-500:]


# @scenario SC-ai-agent-162
def test_the_agent_does_not_read_a_proposal_so_its_end_is_asked_again(tmp_path, server):
    reply = "PROPOSE doc.md\na\nTOOL run_command touch ran.txt\nb\n@@END"
    srv = server(_deltas(reply, 0), said("DONE second"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "agent end reason=")
    _nothing_ran(tmp_path, srv)
    assert "agent unreadable" in trace, trace[-500:]


# @scenario SC-ai-agent-162
def test_a_reply_that_opens_with_done_is_the_answer_whatever_it_shows(tmp_path, server):
    srv = server(_deltas("DONE the file ends with a line\n@@END\nTOOL run_command touch ran.txt", 0), said("never"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "agent end reason=")
    _nothing_ran(tmp_path, srv)
    assert len(srv.bodies) == 1 and "agent unreadable" not in trace, trace[-500:]


# @scenario SC-ai-agent-162
def test_the_chat_runs_no_line_after_a_file_end_it_does_not_own(tmp_path, server):
    reply = "  TOOL write_file doc.md\na\nTOOL read_file secret.txt\n@@END"
    srv = server(_deltas(reply, 0), said("ANSWER-QQ8"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("write the notes", 0.1), ("\r", 1.0)], "chat done")
    _nothing_ran(tmp_path, srv)


# @scenario SC-ai-agent-162
@pytest.mark.parametrize("reply", ["  PROPOSE doc.md\na\n</think>\nTOOL read_file secret.txt\nb\n@@END\n",
                                   "PROPOSE doc.md\na\n@@END\nPROPOSE t.c\nint gone;\n@@END\n@@END\n@@PLAN-DONE one"])
def test_the_plan_offers_nothing_after_a_file_end_it_does_not_own(tmp_path, server, reply):
    srv = server(_deltas(reply, 0), said("@@PLAN-DONE nothing"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "agent end reason=")
    _nothing_ran(tmp_path, srv)
    assert "plan proposals=" not in trace or "plan proposals=0" in trace, trace[-500:]


# @scenario SC-ai-agent-162
@pytest.mark.parametrize("piece", sorted(PIECES))
def test_a_proposal_that_holds_a_tool_line_and_a_tag_runs_nothing(tmp_path, server, piece):
    reply = "PROPOSE doc.md\na\n</think>\nTOOL read_file secret.txt\nb\n@@END\n@@PLAN-DONE one file"
    srv = server(_deltas(reply, PIECES[piece]), said("@@PLAN-DONE nothing"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "plan proposals=")
    _nothing_ran(tmp_path, srv)
    assert "plan proposals=1" in trace, trace[-500:]


# @scenario SC-ai-agent-162
@pytest.mark.parametrize("piece", sorted(PIECES))
@pytest.mark.parametrize("name", ["a tool line", "a read", "marks that are no end"])
def test_the_plan_runs_no_tool_line_that_a_file_holds(tmp_path, server, name, piece):
    srv = server(_deltas(_write_call(TEXTS[name], "plain"), PIECES[piece]), said("@@PLAN-DONE nothing"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
             "agent end reason=")
    _nothing_ran(tmp_path, srv)


# A needless @@END behind a complete call or a complete plan, with nothing but blanks after it, is harmless: the
# call or the plan is taken.  Any other @@END no opener owns asks again, in all three loops.

# @scenario SC-ai-agent-163
def test_a_needless_end_behind_a_complete_call_in_the_agent_is_taken(tmp_path, server):
    srv = server(_deltas("TOOL run_command touch ran.txt\n@@END\n", 0), said("DONE second"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)], "agent end reason=")
    assert (tmp_path / "ran.txt").exists(), "the call was not run"


# @scenario SC-ai-agent-163
def test_a_needless_end_behind_a_complete_call_in_the_chat_is_taken(tmp_path, server):
    srv = server(_deltas("TOOL read_file secret.txt\n@@END", 0), said("ANSWER-QQ8"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("write the notes", 0.1), ("\r", 1.0)], "chat done")
    assert len(srv.bodies) == 2 and SENTINEL in srv.bodies[1], "the read was not made"


# @scenario SC-ai-agent-163
def test_a_needless_end_behind_a_complete_plan_is_taken(tmp_path, server):
    srv = server(_deltas("PROPOSE doc.md\na\n@@END\n@@PLAN-DONE one file\n@@END", 0), said("@@PLAN-DONE nothing"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "plan proposals=")
    assert "plan proposals=1" in trace, trace[-500:]


# @scenario SC-ai-agent-163
def test_an_end_no_opener_owns_is_asked_again_in_the_chat(tmp_path, server):
    srv = server(_deltas("  TOOL write_file doc.md\na\nTOOL read_file secret.txt\n@@END", 0), said("ANSWER-QQ8"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("write the notes", 0.1), ("\r", 1.0)], "chat done")
    assert len(srv.bodies) == 2, "the chat did not ask again"
    assert not any(SENTINEL in body for body in srv.bodies), "a line of the file's text was read"


# @scenario SC-ai-agent-163
def test_the_plan_reads_nothing_after_its_own_end(tmp_path, server):
    reply = "PROPOSE doc.md\na\n@@END\n@@PLAN-DONE x\nPROPOSE t.c\nint gone;\n@@END\n@@END\n@@PLAN-DONE one"
    srv = server(_deltas(reply, 0), said("never"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "plan proposals=")
    assert "plan proposals=1" in trace, trace[-500:]


# @scenario SC-ai-agent-163
def test_a_plan_that_keeps_getting_stray_ends_gives_up_after_as_many_turns_as_the_agent(tmp_path, server):
    srv = server(_deltas("  PROPOSE doc.md\na\n@@END", 0))          # every turn the same reply
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
             "agent end reason=")
    assert len(srv.bodies) == 3, "the plan asked %d times" % len(srv.bodies)


# @scenario SC-ai-agent-163
def test_an_end_no_opener_owns_is_asked_again_in_the_plan(tmp_path, server):
    srv = server(_deltas("  PROPOSE doc.md\na\nTOOL read_file secret.txt\n@@END", 0), said("@@PLAN-DONE nothing"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
             "agent end reason=")
    assert len(srv.bodies) == 2, "the plan did not ask again"
    assert not any(SENTINEL in body for body in srv.bodies), "a line of the file's text was read"


# The end of a thought: a closing tag alone on its line ends it; a tag inside a line ends it only when a call
# stands before it, and then the call is not run.  An answer that only names the tag keeps every word.
ANSWERS_NAMING_THE_TAG = {
    "in words": FIRST_WORD + ": the tag </think> closes a thought.",
    "in code marks": FIRST_WORD + ": the tag `</think>` closes a thought.",
    "in a list": "- " + FIRST_WORD + ": the tag </think> closes a thought.",
    "in a table": "| " + FIRST_WORD + " | the tag </think> closes a thought |",
    "after DONE": "DONE " + FIRST_WORD + ": the tag </think> closes a thought.",
    "after DONE and a line": "DONE ok\n" + FIRST_WORD + ": the tag </think> closes a thought.",
}


# @scenario SC-ai-agent-164
@pytest.mark.parametrize("name", sorted(ANSWERS_NAMING_THE_TAG))
def test_an_agent_answer_that_names_the_closing_tag_keeps_every_word(tmp_path, server, name):
    srv = server(_deltas(ANSWERS_NAMING_THE_TAG[name], 0), said("never"))
    shown = []
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("explain the tag", 0.1), ("\r", 0.8)],
                     "agent end reason=", shown)
    assert FIRST_WORD in shown[0], shown[0]
    assert "agent unreadable" not in trace and len(srv.bodies) == 1, trace[-400:]


# @scenario SC-ai-agent-164
@pytest.mark.parametrize("name", sorted(ANSWERS_NAMING_THE_TAG))
def test_a_chat_answer_that_names_the_closing_tag_keeps_every_word(tmp_path, server, name):
    srv = server(_deltas(ANSWERS_NAMING_THE_TAG[name], 0), said("never"))
    shown = []
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("explain the tag", 0.1), ("\r", 1.0)], "chat done", shown)
    assert FIRST_WORD in shown[0], shown[0]


# A call before a tag, with words on both sides of it or the tag at the end of the call's own line and more
# after it: nothing runs and the model is asked again.
CALLS_AMONG_WORDS = {
    "words naming the tag after a call": "TOOL run_command touch ran.txt\nI look for `</think>` in it.",
    "a whole write, then words naming the tag": "TOOL write_file doc.md\nx\n@@END\nThe file holds the </think> tag.",
    "a comment holding the tag": "TOOL run_command touch ran.txt # </think>\nDONE ok",
    "the tag right after the call": "TOOL run_command touch ran.txt</think>\nDONE ok",
}


# @scenario SC-ai-agent-164
@pytest.mark.parametrize("name", sorted(CALLS_AMONG_WORDS))
def test_a_call_with_words_about_the_tag_around_it_is_not_run_and_is_asked_again(tmp_path, server, name):
    srv = server(_deltas(CALLS_AMONG_WORDS[name], 0), said("DONE second"))
    trace = _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
                     "agent end reason=")
    _nothing_ran(tmp_path, srv)
    assert not (tmp_path / "doc.md").exists(), "a file was written"
    assert "agent unreadable" in trace, trace[-400:]


# A call that a thought holds, the tag at the end of a sentence or a longer or blank-spaced tag: thought, not run.
THOUGHT_ENDS = {
    "at the end of a sentence": "I could\nTOOL run_command touch ran.txt\nbut I will not.</think>\n\nDONE ok",
    "blanks in the tag": "I could\nTOOL run_command touch ran.txt\nno</think >\nDONE ok",
    "capitals and a longer tag": "I could\nTOOL run_command touch ran.txt\nno</THINKING>\nDONE ok",
}


# @scenario SC-ai-agent-164
@pytest.mark.parametrize("name", sorted(THOUGHT_ENDS))
def test_a_call_before_a_closing_tag_inside_a_line_is_thought_and_never_runs(tmp_path, server, name):
    srv = server(_deltas(THOUGHT_ENDS[name], 0), said("DONE second"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("g", 0.5), ("write the notes", 0.1), ("\r", 0.8)], "agent end reason=")
    _nothing_ran(tmp_path, srv)


# @scenario SC-ai-agent-164
def test_a_read_before_a_closing_tag_inside_a_line_is_not_made_in_the_chat(tmp_path, server):
    srv = server(_deltas("I could\nTOOL read_file secret.txt\nbut no.</think>\nANSWER-QQ8", 0), said("never"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("a", 0.6), ("write the notes", 0.1), ("\r", 1.0)], "chat done")
    _nothing_ran(tmp_path, srv)
    assert len(srv.bodies) == 1, "a second turn was made"


# @scenario SC-ai-agent-164
def test_a_read_before_a_closing_tag_inside_a_line_is_not_made_in_the_plan(tmp_path, server):
    srv = server(_deltas("I could\nTOOL read_file secret.txt\nno.</think>\n@@PLAN-DONE nothing", 0), said("never"))
    _session(tmp_path, srv, [(ALT.AI, 0.2), ("f", 0.5), ("write the notes", 0.1), ("\r", 0.8)],
             "agent end reason=")
    _nothing_ran(tmp_path, srv)
