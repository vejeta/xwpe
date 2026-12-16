"""Hosted engine: a tool with no path is asked with every field its request carries.

A Bash, WebFetch or WebSearch request is read key by key, like the file tools: each key the editor
knows is a row of the paging approval box, and a key it does not know refuses the request with the
reason.  A tool the editor has no table for shows all its fields, never an empty argument.  A tool
that names a place under a key the editor does not know (`destination`, an array, a nested object)
is judged like a path, so it cannot pass at `auto` unjudged.

The engine is a stand-in (XWPE_AI_HOST_CMD) that asks for one tool and records the answer on disk.
Needs a build with --enable-ai-agent-host; skips otherwise.
"""
import pytest
from build_config import requires
from gui_owner import box_settled, trace_text
from wpe_driver import (WpeSession, ALT, wait_box_keys, wait_screen, pane_rows, pane_logical_lines)
from test_ai_host_dial_and_interrupt import MOCK_PERM, _perm_env
from test_ai_host_ask_box import (TEXT, BOX_WAIT_S, VERDICT_WAIT_S, DENIED, _answer_of, _whole, _yes, _no, _sent)

pytestmark = requires("enable-ai-agent-host")

APPROVE_BOX = "approve"
APPROVE_OPEN = "box approve open"
DIFF_OPEN = "box diff-box open"
OUTSIDE = "../out/x"


def _ask_fields(tmp_path, tool, tool_input, policy, steps=None, box=APPROVE_BOX, files=None):
    """One hosted turn in which the stand-in asks for `tool` with the Python value `tool_input`.  When
    `steps` is given the box named `box` is expected, and `steps(s, trace, seen)` answers it.  Returns
    (trace, answer, pane text, seen, ws); seen["first"] is the box's first screen."""
    ws = tmp_path / "ws"
    (tmp_path / "out").mkdir()
    ws.mkdir()
    for name, data in (files or {}).items():
        (ws / name).write_text(data)
    mock = ws / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": tool, "input": repr(tool_input)})
    trace = tmp_path / "h.trace"
    seen = {}
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=_perm_env(tmp_path, mock, trace, policy=policy)) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("use the tool"); s.key("\r", delay=0.8)
        if steps is not None:
            wait_box_keys(s, trace, box_settled(box), BOX_WAIT_S)
            seen["first"] = _whole(s)
            steps(s, trace, seen)
        assert wait_screen(s, "PATH", tmo=VERDICT_WAIT_S), "the engine never read the editor's answer"
        disp = s.display()
        pane = "\n".join(pane_logical_lines(pane_rows(disp)))
        seen["screen"] = "\n".join(disp)
    return trace_text(trace), _answer_of(ws), pane, seen, ws


def _refused(answer, trace, pane, words):
    """The contract of a request the editor cannot show whole: deny, no box, the sentence on both sides."""
    assert answer["behavior"] == "deny", answer
    assert words in answer["message"], answer
    assert answer["message"] != DENIED, answer
    assert words in pane, "the pane does not say why:\n" + pane
    assert APPROVE_OPEN not in trace and DIFF_OPEN not in trace, trace


BASH_ALL = {"command": "echo BASHTOKEN", "description": "say a token", "run_in_background": True,
            "timeout": 5000}


# @scenario SC-ai-agent-51
def test_p4_a_bash_under_ask_shows_every_field_it_carries(tmp_path):
    """P4: the user sees the background flag, the timeout and the description, not the command alone.
    Mutation: the reader drops the keys other than `command`."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Bash", BASH_ALL, "ask", _yes)
    first = seen["first"]
    for row in ("command: echo BASHTOKEN", "description: say a token", "run_in_background: true",
                "timeout: 5000"):
        assert row in first, "no row %r in the box:\n%s" % (row, first)
    _sent(BASH_ALL, answer)


# @scenario SC-ai-agent-51
def test_p4_a_bash_with_a_newline_in_its_command_cannot_forge_a_row(tmp_path):
    """The command's own newline is written out, so no row of the box starts with a forged field."""
    tool_input = {"command": "echo A\ntimeout: 1", "run_in_background": False}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Bash", tool_input, "ask", _yes)
    first = seen["first"]
    assert "command: echo A\\ntimeout: 1" in first, "the newline is not written out:\n" + first
    assert first.count("timeout: 1") == 1, "a row of its own was forged:\n" + first
    assert "run_in_background: false" in first, first
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
@pytest.mark.parametrize("extra", [{"dangerouslyDisableSandbox2": True}, {"env": {"A": "b"}}],
                         ids=["sandbox-switch", "env"])
def test_p4_a_bash_with_a_key_the_editor_does_not_know_is_refused(tmp_path, policy, extra):
    """P4: a key the box cannot show would be run unseen, so the request is refused at every dial and the
    engine reads which key.  Mutation: the unknown-key refusal is dropped for Bash."""
    tool_input = dict(command="echo x", **extra)
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Bash", tool_input, policy)
    name = list(extra)[0]
    _refused(answer, trace, pane + seen["screen"],
             'Bash carries "%s", which the editor cannot show; nothing was run' % name)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool_input,key", [
    ({"command": "x", "timeout": "5"}, "timeout"),
    ({"command": "x", "run_in_background": "true"}, "run_in_background"),
    ({"command": ["x"]}, "command"),
    ({"description": "no command"}, "command"),
], ids=["timeout-string", "background-string", "command-array", "no-command"])
def test_p4_a_bash_of_the_wrong_shape_is_refused(tmp_path, tool_input, key):
    """A value of another type is not coerced, and the command is required."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Bash", tool_input, "auto")
    _refused(answer, trace, pane + seen["screen"], "not one the editor can show whole (%s); nothing was run" % key)


# @scenario SC-ai-agent-51
def test_p4_a_webfetch_shows_its_prompt_and_a_websearch_its_domains(tmp_path):
    """P4: the other tools with no path: every key the table holds is a row."""
    fetch = {"url": "https://example.org/page", "prompt": "FETCHPROMPT"}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "WebFetch", fetch, "ask", _yes)
    assert "url: https://example.org/page" in seen["first"], seen["first"]
    assert "prompt: FETCHPROMPT" in seen["first"], seen["first"]
    _sent(fetch, answer)


# @scenario SC-ai-agent-51
def test_p4_a_websearch_shows_its_domain_lists(tmp_path):
    search = {"query": "SEARCHTOKEN", "allowed_domains": ["example.org"], "blocked_domains": ["bad.example"]}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "WebSearch", search, "ask", _yes)
    for row in ("query: SEARCHTOKEN", "allowed_domains: [", "blocked_domains: ["):
        assert row in seen["first"], "no row %r:\n%s" % (row, seen["first"])
    assert "bad.example" in seen["first"], seen["first"]
    _sent(search, answer)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool", ["WebFetch", "WebSearch"])
def test_p4_a_web_request_with_an_unknown_key_is_refused(tmp_path, tool):
    key = "url" if tool == "WebFetch" else "query"
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, tool, {key: "x", "extra": 1}, "auto")
    _refused(answer, trace, pane + seen["screen"], '%s carries "extra", which the editor cannot show' % tool)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits"])
def test_p4_an_unknown_tool_with_no_path_shows_its_fields(tmp_path, policy):
    """P4: `Frob` was asked with an empty argument.  Now every field is a row.  Mutation: the unknown
    tool's fields are not read."""
    tool_input = {"payload": "PAYTOKEN", "mode": "fast", "count": 3}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, policy, _yes)
    for row in ("payload: PAYTOKEN", "mode: fast", "count: 3"):
        assert row in seen["first"], "no row %r in the box:\n%s" % (row, seen["first"])
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_p4_an_unknown_tool_with_no_path_passes_at_auto_as_before(tmp_path):
    """The guard: auto passes it with no box, and nothing in its request looks like a place."""
    tool_input = {"note": "hello world", "count": 3, "url": "https://example.org/a/b"}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto")
    assert APPROVE_OPEN not in trace and DIFF_OPEN not in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_p4_an_unknown_tool_with_a_text_with_a_nul_is_refused(tmp_path):
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", {"payload": "a\u0000b"}, "ask")
    _refused(answer, trace, pane + seen["screen"], "not one the editor can show whole (payload)")


PLACES = [
    ({"destination": OUTSIDE, "payload": "PAYTOKEN"}, "a key the editor has no name for"),
    ({"path": [OUTSIDE], "payload": "PAYTOKEN"}, "an array under path"),
    ({"targets": ["t.c", OUTSIDE], "payload": "PAYTOKEN"}, "an array of places"),
    ({"args": {"to": {"dest": OUTSIDE}}, "payload": "PAYTOKEN"}, "a place inside a nested object"),
    ({"target": "/etc/xwpe-p4-probe", "payload": "PAYTOKEN"}, "an absolute place"),
    ({"destination": "../my out/x", "payload": "PAYTOKEN"}, "a place with a space in it"),
]


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
@pytest.mark.parametrize("tool_input", [p[0] for p in PLACES], ids=[p[1].replace(" ", "-") for p in PLACES])
def test_x2_a_place_under_an_unknown_key_is_judged_like_a_path_at_every_dial(tmp_path, tool_input, policy):
    """X2: the place beyond the workspace is marked and asked about, auto included.  Mutation: the owner
    collects the three path keys only."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, policy, _yes, box="diff-box")
    assert "outside the workspace" in seen["first"], "the place is not marked:\n" + seen["first"]
    assert "PAYTOKEN" in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_x2_a_place_the_user_refuses_is_the_users_no(tmp_path):
    tool_input = {"destination": OUTSIDE}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto", _no, box="diff-box")
    assert answer["behavior"] == "deny", answer
    assert answer["message"] == DENIED, answer


# @scenario SC-ai-agent-51
def test_x2_an_array_under_a_known_key_is_not_read_as_its_text_for_a_read(tmp_path):
    """A Read whose path is an array names no place: refused, not judged as a file called `[ "x" ]`.
    Mutation: host_tool_path takes the text of any value."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Read", {"file_path": [OUTSIDE]}, "auto")
    _refused(answer, trace, pane + seen["screen"], "Read names no place the editor can judge; nothing was read")


# @scenario SC-ai-agent-51
def test_x2_places_inside_the_workspace_pass_at_auto_as_before(tmp_path):
    """The guard against asking too much: every place is inside, so auto passes it with no box."""
    tool_input = {"destination": "u.c", "targets": ["t.c", "sub/v.c"], "payload": "x"}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto")
    assert APPROVE_OPEN not in trace and DIFF_OPEN not in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_x2_a_request_with_more_places_than_can_be_judged_is_refused(tmp_path):
    tool_input = {"targets": ["d%d/x" % n for n in range(40)]}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto")
    _refused(answer, trace, pane + seen["screen"], "more than the editor can judge; nothing was run")


def _nested(depth, place):
    """A request whose one place lies @depth levels down: the key's own value is level 1."""
    value = place
    for _ in range(depth - 1):
        value = [value]
    return {"args": value}


# @scenario SC-ai-agent-51
def test_x2_a_place_at_the_deepest_level_searched_is_judged(tmp_path):
    """The guard of the depth limit: a place 6 levels down is still found, marked and asked about."""
    tool_input = _nested(6, OUTSIDE)
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto", _yes, box="diff-box")
    assert "outside the workspace" in seen["first"], "the place is not marked:\n" + seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_x2_a_request_nested_deeper_than_can_be_searched_is_refused(tmp_path):
    """A place one level below the search cannot be judged, so the request is refused with the reason,
    at auto too.  Mutation: the depth limit stops the search without refusing."""
    tool_input = _nested(7, OUTSIDE)
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto")
    _refused(answer, trace, pane + seen["screen"], "nests its fields deeper than the editor can judge; nothing was run")
