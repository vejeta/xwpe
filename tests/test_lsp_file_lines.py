"""The language server works on the file's lines, wherever the editor wraps them.

A line longer than Max. Columns stands on several rows and is one line of the
file.  Each row here makes the same keys in two sessions, at Max. Columns 120,
where the long lines wrap, and at 2000, where they do not, with the stand-in
server of test_lsp_positions.py, and compares what the server was asked and
what the file holds after a save.  The numbers a request must carry are
computed by Python from the file's text, and the numbers of an answer too, so
a row of the screen taken for a line cannot pass by agreeing with itself.
"""
import json
import os
import re

import pytest

pytest.importorskip("pyte")

import test_lsp_positions as pos  # noqa: E402
from program_gate import widen_options  # noqa: E402
from wpe_driver import WpeSession  # noqa: E402

WRAPPED, WIDE = 120, 2000
ALT_Q, ENTER, CTRL_K, SHIFT_RIGHT = "\033q", "\r", "\x0b", "\033[1;2C"
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

WORDS = " ".join("w%03d" % i for i in range(24))
# `omega` is on the second row, with letters of two, three and four bytes on
# the row before it; `alpha` is on the first row; the long line below wraps too.
LONG = "int alpha = 1; /* é 漢字 😀 " + WORDS + " */ int omega = alpha; /* " + WORDS + " */"
UNTOUCHED = "/* " + WORDS + " " + WORDS + " */"
SEED = "\n".join(["#include <stdio.h>", UNTOUCHED, LONG, "int last = 3;", "int other = 4;", ""])
LINES = SEED.split("\n")
LINE = 2


def units(line, word, after=0):
    return pos.units_of(LINES[line], pos.byte_of(LINES[line], word) + after, "utf-16")


OMEGA, ALPHA = units(LINE, "omega"), units(LINE, "alpha")
LAST_LINE = 3
# From a word in view on the first row to one of the second: the wrap is inside.
OVER_WRAP = (units(LINE, "w005"), units(LINE, "omega", 5))


def _range(line, start, end):
    return pos.span(line, start, end)


def _edit(new):
    return {"changes": {"@URI@": [{"range": _range(LINE, OMEGA, OMEGA + 5), "newText": new}]}}


def _answers():
    here = {"uri": "@URI@", "range": _range(LAST_LINE, 4, 8)}
    item = {"name": "omega", "kind": 13, "uri": "@URI@", "range": _range(LINE, OMEGA, OMEGA + 5),
            "selectionRange": _range(LINE, OMEGA, OMEGA + 5)}
    return {
        "textDocument/hover": {"contents": {"kind": "plaintext", "value": pos.HOVER_TEXT}},
        "textDocument/completion": [{"label": "omega2", "insertText": "omega2"}],
        "textDocument/definition": [here],
        "textDocument/implementation": [here],
        "textDocument/typeDefinition": [here],
        "textDocument/references": [here],
        "textDocument/prepareCallHierarchy": [item],
        "textDocument/prepareTypeHierarchy": [item],
        "textDocument/documentHighlight": [{"range": _range(LINE, OMEGA, OMEGA + 5), "kind": 1}],
        "textDocument/selectionRange": [{"range": _range(LINE, OMEGA, OMEGA + 5)}],
        "textDocument/semanticTokens/full": {"data": [LINE, OMEGA, 5, 0, 0]},
        "textDocument/inlayHint": [{"position": {"line": LINE, "character": OMEGA + 5}, "label": ": HINT"}],
        "textDocument/codeAction": [{"title": "Make it long", "kind": "quickfix", "edit": _edit("longer")}],
        "textDocument/rename": _edit("sum"),
        "textDocument/formatting": [{"range": _range(LINE, OMEGA, OMEGA + 5), "newText": "formed"}],
        "textDocument/rangeFormatting": [{"range": _range(LINE, OMEGA, OMEGA + 5), "newText": "formed"}],
    }


# The stand-in writes down each whole message, not only its column.
WHOLE = 'def log_request(msg):\n    note("MSG " + json.dumps([msg["method"], msg.get("params", {})], sort_keys=True))\n'
SAID = '    if "id" not in msg:\n        note("SAID " + json.dumps([method, msg.get("params", {})], sort_keys=True))\n'
SERVER = pos.FAKE_CLANGD.replace("def log_request(msg):\n", WHOLE).replace('    if "id" not in msg:\n', SAID)


class Session:
    def __init__(self, folder, columns, seed=SEED, diag=None):
        folder.mkdir()
        self.folder = folder
        config = folder / ".config" / "xwpe"
        config.mkdir(parents=True)
        (config / "xwperc").write_text("[General]\nMaxColumn : %d\nKeysNotice : 1\n" % columns)
        fake, pos.FAKE_CLANGD = pos.FAKE_CLANGD, SERVER
        try:
            env = pos._env(folder, {"encoding": None, "diag": diag, "answers": _answers()})
        finally:
            pos.FAKE_CLANGD = fake
        self.w = WpeSession(str(folder), seed, filename="demo.c", wait=1.5, env_extra=env)

    def __enter__(self):
        self.w.__enter__()
        self.w.key(ALT_Q, "e", delay=0.4)
        self.wait(lambda: "NOTE textDocument/didOpen" in pos._log(self.folder), pos.STARTED_S)
        return self

    def __exit__(self, *exc):
        return self.w.__exit__(*exc)

    def wait(self, what, seconds=pos.SAID_S):
        assert pos._wait_for(self.w, what, seconds), pos._screen(self.w) + pos._log(self.folder)

    def find(self, word):
        self.w.key(pos.ALT_S, "f", *word, ENTER, delay=0.3)

    def ask(self, letter, method, *more):
        before = pos._log(self.folder).count("REQ " + method)
        self.w.key(ALT_Q, letter, *more, delay=0.4)
        self.wait(lambda: pos._log(self.folder).count("REQ " + method) > before)
        self.w._drain(1.0)

    def said(self, tag, *methods):
        """What the server got: [method, params], the file's name taken out."""
        out = []
        for line in pos._log(self.folder).splitlines():
            if line.startswith(tag + " "):
                method, params = json.loads(line[len(tag) + 1:].replace(str(self.folder), ""))
                if method in methods:
                    out.append((method, params))
        return out

    def saved(self):
        self.w.key("\033[H", delay=0.3)
        self.w.save()
        return self.w.text()


# letter -> (the request, the keys after the letter, the word the cursor is on)
AT_SYMBOL = {
    "d": ("textDocument/definition", ()), "i": ("textDocument/implementation", ()),
    "t": ("textDocument/typeDefinition", ()), "h": ("textDocument/hover", ()),
    "r": ("textDocument/references", ()), "b": ("textDocument/prepareCallHierarchy", ()),
    "k": ("textDocument/prepareTypeHierarchy", ()), "u": ("textDocument/documentHighlight", ()),
    "n": ("textDocument/rename", (ENTER,)),
}
AT_CURSOR = {
    "c": ("textDocument/completion", ()), "s": ("textDocument/signatureHelp", ()),
    "v": ("textDocument/selectionRange", ()), "a": ("textDocument/codeAction", ()),
}


def _positions(params):
    if "position" in params:
        return [params["position"]]
    if "positions" in params:
        return params["positions"]
    return [params["range"]["start"], params["range"]["end"]]


@pytest.mark.parametrize("columns", [WIDE, WRAPPED], ids=["wide", "wrapped"])
@pytest.mark.parametrize("letter", list(AT_SYMBOL) + list(AT_CURSOR))
def test_a_request_names_the_line_of_the_file(tmp_path, letter, columns):
    """The cursor behind `omega`, on the second row of its line: an action on
    the symbol asks for its start, one at the cursor for the cursor's place."""
    method, more = AT_SYMBOL.get(letter) or AT_CURSOR[letter]
    want = OMEGA if letter in AT_SYMBOL else OMEGA + 5
    with Session(tmp_path / "s", columns) as s:
        s.find("omega")
        s.ask(letter, method, *more)
        got = [_positions(p) for _m, p in s.said("MSG", method)]
        assert got and all(at == {"line": LINE, "character": want} for one in got for at in one), got


@pytest.mark.parametrize("columns", [WIDE, WRAPPED], ids=["wide", "wrapped"])
def test_the_server_has_the_text_of_the_file(tmp_path, columns):
    """At the start, and after a change to a wrapped line."""
    with Session(tmp_path / "s", columns) as s:
        opened = s.said("SAID", "textDocument/didOpen")
        assert opened[0][1]["textDocument"]["text"].split("\n") == LINES
        s.find("omega")
        s.w.key("Z", delay=0.3)
        s.ask("h", "textDocument/hover")
        text = opened[0][1]["textDocument"]["text"]
        for _m, params in s.said("SAID", "textDocument/didChange"):
            for change in params["contentChanges"]:
                text = _changed(text, change)
        assert text.split("\n") == SEED.replace("omega", "omegaZ").split("\n")


def _changed(text, change):
    """@text after one change of the protocol, whole or of a range."""
    if "range" not in change:
        return change["text"]
    lines = text.split("\n")

    def offset(at):
        head = lines[at["line"]].encode("utf-16-le")[:2 * at["character"]].decode("utf-16-le")
        return sum(len(line) + 1 for line in lines[:at["line"]]) + len(head)

    return text[:offset(change["range"]["start"])] + change["text"] + text[offset(change["range"]["end"]):]


def test_the_inlay_range_ends_on_the_last_line(tmp_path):
    seen = []
    for columns in (WIDE, WRAPPED):
        with Session(tmp_path / str(columns), columns) as s:
            s.ask("y", "textDocument/inlayHint")
            seen.append(s.said("MSG", "textDocument/inlayHint")[0][1]["range"])
    assert seen[0] == seen[1] and seen[1]["end"]["line"] <= len(LINES), seen


def _changes(s, name):
    """The keys of each answer that changes the file or sets a place in it."""
    if name == "rename":
        s.find("omega")
        s.ask("n", "textDocument/rename", ENTER)
    elif name == "rename-and-type":              # the cursor is behind the word it was behind
        s.find("omega")
        s.ask("n", "textDocument/rename", ENTER)
        s.w.key("Z", delay=0.3)
    elif name == "format":
        s.ask("f", "textDocument/formatting")
    elif name == "format-block":
        s.find("omega")
        s.w.key(CTRL_K, "l", delay=0.3)
        s.ask("f", "textDocument/rangeFormatting")
    elif name == "action":
        s.find("omega")
        s.ask("a", "textDocument/codeAction")
        s.w.key(ENTER, delay=0.8)
    elif name == "completion":
        s.find("omega")
        s.ask("c", "textDocument/completion")
        s.w.key(ENTER, delay=0.8)
    elif name == "definition":
        s.find("omega")
        s.ask("d", "textDocument/definition")
        s.w.key("Z", delay=0.3)
    elif name == "selection":
        s.find("omega")
        s.ask("v", "textDocument/selectionRange")
        s.w.key(CTRL_K, "y", delay=0.5)
    elif name == "problem":
        s.w._drain(1.0)
        s.w.key(ALT_Q, ".", delay=0.8)
        s.w.key("\033", delay=0.8)
        s.w.key("Z", delay=0.3)


CHANGED = {
    "rename": SEED.replace("omega", "sum"), "rename-and-type": SEED.replace("omega", "sumZ"), "format": SEED.replace("omega", "formed"),
    "format-block": SEED.replace("omega", "formed"), "action": SEED.replace("omega", "longer"),
    "completion": SEED.replace("omega", "omega2"), "definition": SEED.replace("int last", "Zint last"),
    "selection": SEED.replace("omega", ""), "problem": SEED.replace("omega", "Zomega"),
}
PROBLEM = {"line": LINE, "start": OMEGA, "end": OMEGA + 5}


@pytest.mark.parametrize("columns", [WIDE, WRAPPED], ids=["wide", "wrapped"])
@pytest.mark.parametrize("name", list(CHANGED))
def test_an_answer_lands_on_its_line_and_touches_no_other(tmp_path, name, columns):
    with Session(tmp_path / "s", columns, diag=PROBLEM) as s:
        _changes(s, name)
        assert s.saved().split("\n") == CHANGED[name].split("\n")


def _cells(s, word):
    """[(row, column)] of the letters of @word on the screen, once."""
    for y, line in enumerate(s.w.display(drain=0)):
        x = line.find(word)
        if x >= 0:
            return [(y, x + i) for i in range(len(word))]
    raise AssertionError("%s is not on the screen:\n%s" % (word, pos._screen(s.w)))


def _alike(s, cells):
    return {s.w.screen.buffer[y][x].fg + "/" + s.w.screen.buffer[y][x].bg for y, x in cells}


@pytest.mark.parametrize("columns", [WIDE, WRAPPED], ids=["wide", "wrapped"])
@pytest.mark.parametrize("mark", ["highlight", "problem", "semantic"])
def test_a_mark_is_on_its_word(tmp_path, mark, columns):
    """`omega` is painted, all its letters alike, and `int` before it is not."""
    with Session(tmp_path / "s", columns, diag=PROBLEM if mark == "problem" else None) as s:
        s.find("w023 */ int")              # the row of omega in view, and no found word on it
        if mark == "highlight":
            s.find("omega")
            s.ask("u", "textDocument/documentHighlight")
        elif mark == "semantic":
            s.ask("m", "textDocument/semanticTokens/full")
        s.w._drain(1.5)
        line = _cells(s, "omega =")
        painted, plain = _alike(s, line[:5]), _alike(s, line[5:])
        assert len(painted) == 1 and not painted & plain, (painted, plain, pos._screen(s.w))


def test_a_problem_over_the_wrap_is_marked_on_both_rows(tmp_path):
    diag = {"line": LINE, "start": OVER_WRAP[0], "end": OVER_WRAP[1]}
    with Session(tmp_path / "s", WRAPPED, diag=diag) as s:
        s.find("omega")
        s.w.key("\033[C", delay=0.5)
        s.w._drain(1.5)
        row, col = _cells(s, "omega")[0]
        before = [(row, x) for x in range(1, col)]           # this row, from its start
        marked = s.w.display(drain=0)[row - 1].index("w007 w008")
        above = [(row - 1, marked + i) for i in range(len("w007 w008"))]
        after = _cells(s, "= alpha")
        assert not (_alike(s, before) | _alike(s, above)) & _alike(s, after), pos._screen(s.w)


def test_a_hint_stands_at_the_end_of_its_line(tmp_path):
    with Session(tmp_path / "s", WRAPPED) as s:
        s.ask("y", "textDocument/inlayHint")
        s.find("last")
        s.w._drain(1.5)
        shown = [y for y, line in enumerate(s.w.display(drain=0)) if "HINT" in line]
        assert len(shown) == 1 and "int last" in s.w.display(drain=0)[shown[0] + 1], pos._screen(s.w)


def test_typing_in_a_wrapped_line_moves_no_mark_to_another_row(tmp_path):
    """Before the server hears of the change: the mark of a line below stays on its line."""
    diag = {"line": LAST_LINE, "start": 4, "end": 8}
    with Session(tmp_path / "s", WRAPPED, diag=diag) as s:
        s.find("omega")
        s.w._drain(1.0)
        s.w.key("Z", delay=0.2)
        word = _cells(s, "last = 3")
        assert not _alike(s, word[:4]) & _alike(s, word[4:]), pos._screen(s.w)


def test_a_rename_is_one_undo_and_leaves_the_other_long_line_on_its_rows(tmp_path):
    with Session(tmp_path / "s", WRAPPED) as s:
        _changes(s, "rename")
        s.w.key("\x15", delay=0.5)
        assert s.saved().split("\n") == LINES


def test_every_request_of_the_editor_has_a_row_here():
    with open(os.path.join(HERE, "we_debug.c"), encoding="utf-8", errors="replace") as fh:
        asked = set(re.findall(r"e_lsp_(\w+)_async\(g_lsp", fh.read()))
    assert asked == {
        "locate", "hover", "completion", "signature_help", "references", "call_hierarchy", "type_hierarchy",
        "selection_range", "document_highlight", "code_actions", "code_action_run", "rename", "format",
        "semantic_tokens", "inlay_hints",
        "code_lenses", "workspace_symbols",        # carry no place of the file: their answers name lines only
    }, asked
