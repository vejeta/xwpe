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
from wpe_driver import (WpeSession, ALT, wait_box_keys, wait_screen, read_pane, pane_logical_lines)
from test_ai_host_dial_and_interrupt import MOCK_PERM, _perm_env
from test_ai_host_ask_box import (TEXT, BOX_WAIT_S, VERDICT_WAIT_S, DENIED, _answer_of, _whole, _yes, _no, _sent)

pytestmark = requires("enable-ai-agent-host")

APPROVE_BOX = "approve"
APPROVE_OPEN = "box approve open"
DIFF_OPEN = "box diff-box open"
OUTSIDE = "../out/x"


def _ask_fields(tmp_path, tool, tool_input, policy, steps=None, box=APPROVE_BOX, files=None, links=None, cols=80):
    """One hosted turn in which the stand-in asks for `tool` with the Python value `tool_input`.  When
    `steps` is given the box named `box` is expected, and `steps(s, trace, seen)` answers it.  `links`
    maps a name in the workspace to the folder it is a link to; `cols` is the terminal's width.  Returns
    (trace, answer, pane text, seen, ws); seen["first"] is the box's first screen."""
    ws = tmp_path / "ws"
    (tmp_path / "out").mkdir()
    ws.mkdir()
    for name, data in (files or {}).items():
        (ws / name).write_text(data)
    for name, target in (links or {}).items():
        (ws / name).symlink_to(target)
    mock = ws / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": tool, "input": repr(tool_input)})
    trace = tmp_path / "h.trace"
    seen = {}
    with WpeSession(str(ws), TEXT, filename="t.c", cols=cols,
                    env_extra=_perm_env(tmp_path, mock, trace, policy=policy)) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("use the tool"); s.key("\r", delay=0.8)
        if steps is not None:
            wait_box_keys(s, trace, box_settled(box), BOX_WAIT_S)
            seen["first"] = _whole(s)
            steps(s, trace, seen)
        assert wait_screen(s, "PATH", tmo=VERDICT_WAIT_S), "the engine never read the editor's answer"
        pane = "\n".join(pane_logical_lines(read_pane(s)))
        seen["screen"] = "\n".join(s.display())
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
def test_box_control_bytes_of_a_write_are_shown_in_the_diff_box(tmp_path):
    """Escape, backspace and carriage return in the text a hosted Write would land are on the screen as
    ^[, ^H and ^M, and a tab as blanks, so none of them moves the cursor or clears the screen of the box
    the user answers.  Mutation: the box writes a control byte as it is."""
    content = "ESC\x1b[2J BS\x08 CR\r TAB\tEND\n"
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Write", {"file_path": "new.txt", "content": content},
                                                "ask", _yes, box="diff-box")
    first = seen["first"]
    for shown in ("ESC^[[2J", "BS^H", "CR^M"):
        assert shown in first, "%r is not shown:\n%s" % (shown, first)
    assert "TAB" in first and "END" in first, "the tab row is not whole:\n" + first


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("cols", [54, 56, 64, 70, 76],
                         ids=["54-columns", "56-columns", "64-columns", "70-columns", "76-columns"])
def test_p4_a_refusal_is_read_whole_in_a_narrow_pane(tmp_path, cols):
    """The sentence of a request the editor cannot show whole wraps at the pane's own width, so every
    word of it is on the screen in a terminal narrower than 80 columns.  Below the prompt box's own
    width the box is as wide as the terminal, so the prompt typed reaches its field and is sent.
    Mutation: the pane wraps at its widest measure whatever its width.  Mutation: the prompt box keeps
    its full width (as on e169ad65, red at 50, 56 and 64 columns): it is cut at the right, its field is
    left out and no turn starts.  The narrowest row is 54 columns since a row that goes on a line
    carries a two-cell mark: at 52, and at 50 before the mark, the quoted key and its comma fill a
    pane row exactly, which the screen cannot tell from a word cut in two."""
    tool_input = {"command": "echo x", "a_rather_long_key_the_editor_has_no_name_for": 1}
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Bash", tool_input, "auto", cols=cols)
    _refused(answer, trace, pane + seen["screen"],
             'Bash carries "a_rather_long_key_the_editor_has_no_name_for", which the editor cannot show; '
             'nothing was run')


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


# ---- a `file:` text is a place: the file its URL opens is judged beside the path the text is -------------

NOT_PLAIN = "a file: URL that is not a plain absolute path, which tools read in different ways; nothing was run"
OTHER_HOST = "a file on another host; nothing was run"


def _fill(value, tmp_path):
    """The request with {OUT} (a file beyond the workspace) and {WS} (the workspace) written out, in any
    string of a nested value."""
    if isinstance(value, str):
        return value.replace("{OUT}", str(tmp_path / "out" / "x")).replace("{WS}", str(tmp_path / "ws"))
    if isinstance(value, list):
        return [_fill(v, tmp_path) for v in value]
    if isinstance(value, dict):
        return {k: _fill(v, tmp_path) for k, v in value.items()}
    return value


def _judged_in_a_box(tmp_path, tool_input, policy, links=None):
    """The request names a file beyond the workspace: the diff box marks it and the yes sends it back whole."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, policy, _yes, box="diff-box",
                                                links=links)
    assert "outside the workspace" in seen["first"], "the place is not marked:\n" + seen["first"]
    _sent(tool_input, answer)


def _passes_unasked(tmp_path, tool_input, policy="auto"):
    """The request names nothing beyond the workspace: no box, and it is sent back whole."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, policy)
    assert APPROVE_OPEN not in trace and DIFF_OPEN not in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
@pytest.mark.parametrize("url", ["file://{OUT}", "file:{OUT}", "file://localhost{OUT}", "FILE://LocalHost{OUT}",
                                 "file:///{OUT}"],
                         ids=["empty-host", "one-slash", "localhost", "upper-case", "four-slashes"])
def test_url_a_file_url_under_any_key_is_judged_at_every_dial(tmp_path, url, policy):
    """A tool that opens `file:///beyond` is asked about at auto too.  Mutation: host_act_add_text skips
    the URL readings."""
    _judged_in_a_box(tmp_path, _fill({"uri": url, "payload": "PAYTOKEN"}, tmp_path), policy)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool_input", [{"uri": "jar:file://{OUT}!/a"}, {"note": "view-source:file:{OUT}"},
                                        {"note": "see file://{OUT}"}],
                         ids=["jar", "view-source", "in-a-sentence"])
def test_url_a_file_url_inside_another_scheme_is_judged(tmp_path, tool_input):
    """A URL that carries a file URL, or a sentence that holds one, is judged as the file it opens.
    Mutation: a URL opens only at the start of the text."""
    _judged_in_a_box(tmp_path, _fill(tool_input, tmp_path), "auto")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("url", ["fi\tle://{OUT}", "file\n://{OUT}", "f\rile:{OUT}"],
                         ids=["tab", "line-feed", "carriage-return"])
def test_url_a_tab_or_line_break_inside_file_does_not_hide_the_url(tmp_path, url):
    """URL parsers delete tabs and line breaks before they read the scheme, so `fi<tab>le:///beyond`
    opens the file beyond.  Mutation: the `file:` mark is matched byte for byte."""
    _judged_in_a_box(tmp_path, _fill({"uri": url}, tmp_path), "auto")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("url", ["file://{WS}/.. ", "file://{WS}/sub/..  "], ids=["one-blank", "two-blanks"])
def test_url_a_blank_at_the_end_of_a_file_url_is_refused(tmp_path, url):
    """URL parsers drop the blanks at the end, so `file:///ws/.. ` is the folder above the workspace.
    Mutation: the path's last byte is not tested."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", _fill({"uri": url}, tmp_path), "auto")
    _refused(answer, trace, pane + seen["screen"], NOT_PLAIN)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("note", ["file://{WS}/a file:etc/x", "see (file:etc/x)"], ids=["second-word", "in-brackets"])
def test_url_a_file_word_later_in_a_text_is_a_url_of_its_own(tmp_path, note):
    """A tool that splits a text into words, or picks the URLs out of it, opens `file:etc/x` as a URL
    of its own, which tools read in different ways.  Mutation: a URL opens mid-text only after a `:`
    or before a `/`."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", _fill({"note": note}, tmp_path), "auto")
    _refused(answer, trace, pane + seen["screen"], NOT_PLAIN)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("note", ["the file: notes.txt", "main_file:12 and dir/file:3"], ids=["prose", "in-a-name"])
def test_url_file_inside_a_name_or_before_a_blank_opens_no_url(tmp_path, note):
    """`file:` followed by a blank is a word of prose, and `file:` after a letter, a digit, `_` or a `/`
    is part of a name, so nothing is refused.  Guard, green on the base.  Mutation: a URL opens at any
    `file:` mid-text (in-a-name), or before a blank too (prose)."""
    _passes_unasked(tmp_path, {"note": note})


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("uri", ["jar:file://{WS}/link!/a", "file://{WS}/link and more", "file://{WS}/.. x"],
                         ids=["jar-entry", "first-word", "dotdot-word"])
def test_url_a_tool_that_cuts_a_file_url_is_judged_at_the_cut(tmp_path, uri):
    """A tool may cut a URL at a blank or a `!` (a word, a jar entry) and open what comes before it:
    here a link in the workspace to a folder beyond, or the folder above the workspace.  Mutation: only
    the whole URL path is judged."""
    _judged_in_a_box(tmp_path, _fill({"uri": uri}, tmp_path), "auto", links={"link": tmp_path / "out"})


# @scenario SC-ai-agent-51
def test_url_a_file_url_after_leading_blanks_is_read_from_its_start(tmp_path):
    """URL parsers drop the blanks before the scheme, so `  file:etc/x` is a relative file: URL.  Spaces
    stand for the blanks: a tab would be laid out by the pane, not worded by it.
    Mutation: the start of the text is not taken after leading blanks."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", {"uri": "  file:etc/x"}, "auto")
    _refused(answer, trace, pane + seen["screen"], NOT_PLAIN)


# @scenario SC-ai-agent-51
def test_url_a_nested_file_url_opens_whatever_follows_it(tmp_path):
    """After a `:` the URL opens whatever its body is, so a relative one inside `jar:` is refused.
    Mutation: an opening after `:` needs a `/` after it."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", {"uri": "jar:file:../out/x.jar!/a"}, "auto")
    _refused(answer, trace, pane + seen["screen"], NOT_PLAIN)


# @scenario SC-ai-agent-51
def test_url_the_literal_reading_of_a_file_url_is_judged_too(tmp_path):
    """A text is also the path it spells: `file:/<ws>/t.c` is inside as a URL, and as a path it goes
    through the link `ws/file:` to a folder beyond.  Guard, green on the base.  Mutation: a text with a
    URL reading drops its literal one."""
    tool_input = _fill({"uri": "file:{WS}/t.c"}, tmp_path)
    _judged_in_a_box(tmp_path, tool_input, "auto", links={"file:": tmp_path / "out"})


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("url", ["file://{WS}/t.c", "file://localhost{WS}/t.c"], ids=["empty-host", "localhost"])
def test_url_a_file_url_inside_the_workspace_passes_at_auto(tmp_path, url):
    """The guard against asking too much.  Mutation: every `file:` text is refused."""
    _passes_unasked(tmp_path, _fill({"uri": url}, tmp_path))


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
@pytest.mark.parametrize("url", ["file://srv/share/x", "file://127.0.0.1/etc/x", "file://localhost:80/etc/x",
                                 "file://[::1]/etc/x", "file://user@localhost/etc/x"],
                         ids=["name", "address", "port", "ipv6", "user"])
def test_url_a_file_on_another_host_is_refused(tmp_path, url, policy):
    """Only no host or `localhost` is this machine.  Mutation: the authority is skipped to its slash
    whatever it is."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", {"uri": url}, policy)
    _refused(answer, trace, pane + seen["screen"], OTHER_HOST)


NOT_PLAIN_URLS = [
    ("file://", "no-path"), ("file://localhost", "no-path-localhost"), ("file:etc/passwd", "relative"),
    ("file:~/notes", "home"), ("file:///etc/%2e%2e/x", "escape"), ("file://{WS}/a\\..\\..\\..\\..\\etc\\x", "backslash"),
    ("file://{WS}/.\t./x", "control-byte"), ("file://{WS}/t.c?x", "query"), ("file://{WS}/t.c#x", "fragment"),
    ("jar:file:///etc/passwd!/../..{WS}/a", "dotdot"),
]


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
@pytest.mark.parametrize("url", [u for u, _ in NOT_PLAIN_URLS], ids=[i for _, i in NOT_PLAIN_URLS])
def test_url_a_file_url_that_is_not_a_plain_absolute_path_is_refused(tmp_path, url, policy):
    """Tools open these in different ways, so none is judged as one file.  Mutation, one per id: the test
    of that id is dropped (no path, relative, `%`, `\\`, a control byte, `?` and `#`, a `..` component)."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", _fill({"uri": url}, tmp_path), policy)
    _refused(answer, trace, pane + seen["screen"], NOT_PLAIN)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("blanks", ["\t" * 12, "\x01" * 24], ids=["tabs", "control-bytes"])
def test_pane_a_row_with_tabs_or_control_bytes_is_wrapped_as_it_is_drawn(tmp_path, blanks):
    """The pane draws a tab to the next tab stop and a control byte as two cells (`^A`), so the wrapper
    counts them the same way: no word of the refusal is pushed past the pane's edge and lost.  The text
    names no folder, so the row breaks at the same place whatever the test's folder is.  Mutation: the
    wrapper counts every byte below a space as one column."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", {"uri": "file:~/a" + blanks + "b"}, "auto")
    _refused(answer, trace, pane + seen["screen"], NOT_PLAIN)


# @scenario SC-ai-agent-51
def test_url_each_reading_counts_toward_the_cap(tmp_path):
    """Fifteen places and a file: text are seventeen readings (the text is two), one more than the editor
    can judge, and it is the URL reading that crosses the limit.  Mutation: the URL readings are stored
    without host_act_add_place's refusal."""
    tool_input = _fill({"targets": ["d%d/x" % n for n in range(15)] + ["file://{WS}/t.c"]}, tmp_path)
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto")
    _refused(answer, trace, pane + seen["screen"], "more than the editor can judge; nothing was run")


PATH_KEY_URLS = [
    ("Frob", {"path": "file://{OUT}"}, "path", "run"),
    ("Write", {"file_path": "file://{OUT}", "content": "x"}, "file_path", "written"),
    ("Read", {"file_path": "file://{OUT}"}, "file_path", "read"),
    ("Grep", {"pattern": "x", "path": "file://{OUT}"}, "path", "read"),
]


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
@pytest.mark.parametrize("tool,tool_input,key,outcome", PATH_KEY_URLS, ids=[p[0] for p in PATH_KEY_URLS])
def test_url_a_file_url_under_a_path_key_is_refused_for_every_tool(tmp_path, tool, tool_input, key, outcome, policy):
    """Where a path belongs a URL is no path, and the sentence says what did not happen for that tool.
    Mutation: host_act_path_keys_plain returns 1."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, tool, _fill(tool_input, tmp_path), policy)
    _refused(answer, trace, pane + seen["screen"],
             "under %s, a file: URL where a path belongs; nothing was %s" % (key, outcome))


# @scenario SC-ai-agent-51
def test_url_a_file_url_under_the_second_path_key_is_refused(tmp_path):
    """All three keys are tested, not the first one present.  Mutation: only the first path key present
    is tested."""
    tool_input = _fill({"file_path": "t.c", "path": "file://{OUT}"}, tmp_path)
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", tool_input, "auto")
    _refused(answer, trace, pane + seen["screen"], "under path, a file: URL where a path belongs")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool_input", [{"dest": "{OUT}://b"}, {"dest": "x://../../out/y"}],
                         ids=["absolute", "dotdot"])
def test_url_a_path_with_a_scheme_mark_inside_is_a_place(tmp_path, tool_input):
    """A `://` inside a path does not make it a web address.  Mutation: the exemption is `strstr(s, "://")`."""
    _judged_in_a_box(tmp_path, _fill(tool_input, tmp_path), "auto")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool_input", [{"dest": "..%2fout%2fx"}, {"dest": "..\\out\\x"}],
                         ids=["percent", "backslash"])
def test_url_a_plain_escape_or_backslash_is_not_decoded(tmp_path, tool_input):
    """In a plain text `%2f` and `\\` are bytes of one file name, so nothing is judged.  Guard, green on
    the base.  Mutation: a `%` refuses in any text (percent), a `\\` refuses in any text (backslash).
    Taking `\\` for a separator only in the test of what is a place leaves the row green, since the
    place is then judged as one name inside."""
    _passes_unasked(tmp_path, tool_input)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
def test_n4_a_home_place_of_an_unknown_tool_says_nothing_was_run(tmp_path, policy):
    """The tool was not a write, so nothing was run.  Mutation: host_outcome_of gives "nothing was
    written" for an unknown tool."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Frob", {"note": "~/notes"}, policy)
    _refused(answer, trace, pane + seen["screen"], "a place the editor cannot judge; nothing was run")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("url", ["file:///etc/passwd", "FILE://localhost/etc/passwd", " file:/etc/passwd"],
                         ids=["empty-host", "localhost", "leading-blank"])
def test_web_a_webfetch_of_a_file_url_is_refused(tmp_path, url):
    """WebFetch fetches web addresses; one given a file: URL would read a file the editor never judged, so
    it is refused with the reason at auto too.  Mutation: the web keys are not tested for a file: URL."""
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "WebFetch", {"url": url, "prompt": "x"}, "auto")
    _refused(answer, trace, pane + seen["screen"],
             "under url, a file: URL where a web address belongs; nothing was run")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("dest", [" {OUT}", "  ../out/x", "..  ", " {OUT}", "..　", "﻿../out/x"],
                         ids=["blank-absolute", "blanks-relative", "dotdot-blanks", "no-break-space-absolute",
                              "dotdot-ideographic-space", "byte-order-mark-relative"])
def test_trim_a_place_with_blanks_around_it_is_judged_without_them_too(tmp_path, dest):
    """A tool that trims its fields reaches `/beyond` from ` /beyond` and the folder above from `..  `, so
    that reading is judged beside the text as written.  A JavaScript or Python trim also cuts a no-break
    space, an ideographic space and a byte order mark.  Mutation: the trimmed reading is not kept.  Red
    on e169ad65 for the three wide blanks: only the ASCII blanks were cut."""
    _judged_in_a_box(tmp_path, _fill({"dest": dest, "payload": "PAYTOKEN"}, tmp_path), "auto")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("path", [" ../out/x", " {OUT}", "new.txt "],
                         ids=["blank-relative", "no-break-space-absolute", "trailing-blank-inside"])
def test_trim_a_write_whose_file_name_has_blanks_around_it_is_refused(tmp_path, path):
    """A Write is judged on one file, and ` ../out/x` is a name inside the workspace as written while a
    tool that trims writes beyond it; such a name is refused with the reason at auto, not passed as
    the name inside.  Red on e169ad65: the write passed at auto with no box."""
    tool_input = _fill({"file_path": path, "content": "PAYTOKEN\n"}, tmp_path)
    trace, answer, pane, seen, ws = _ask_fields(tmp_path, "Write", tool_input, "auto")
    _refused(answer, trace, pane + seen["screen"],
             "with blanks around the name that a tool may cut, so the file it writes cannot be judged; "
             "nothing was written")
