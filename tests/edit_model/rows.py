#!/usr/bin/env python3
"""The row a shrunk disagreement becomes.

``shrink.py`` leaves a result: the shortest step list that shows a
disagreement, the option row nearest the defaults that still shows it, the
field that differed, the two values and the rule that predicted it.  This
module turns that result into the text of a row of
``tests/test_edit_model_rows.py``: a session with the row's options file and
its file, one ``send`` per step with the keys written out, and the assertion
on the field that differed, holding the value the classification says is the
right one (``--expect model`` for an editor that broke what the manual or the
chapter promises, ``--expect editor`` for a model that was wrong).

The row is independent of the model: it names keys and a value, so it runs
and means the same after the model changes.  Its ``@incoherence`` marker, for
a disagreement the editor has to answer for, is what ``pytest -rxX`` lists.

The text is printed for the editor to put in place; nothing here writes
inside the tree.  Printed with it are the row of the harness manifest that
carries the row's scenario id, and what there is to say about a case of
``tests/test_splice.c``: the owner's driver takes the rows and columns a
walk's steps do not carry, so a case is written by hand, and only where
every step of the walk is an operation the owner has.

Run as a script::

    tests/.venv/bin/python tests/edit_model/rows.py --result <run>/shrink-result.json \
        --name <what_the_user_sees> --scenario SC-edit-model-77 \
        --requirement "<one line>" --says "<what the user sees>" \
        --expect model --incoherence "<what the user sees>"
"""
import argparse
import json
import os
import re
import sys
import textwrap

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.dirname(HERE)
if TESTS not in sys.path:
    sys.path.insert(0, TESTS)

from edit_model import keymap, option_row, oracle, shrink  # noqa: E402

ROWS_FILE = "tests/test_edit_model_rows.py"
MANIFEST = "tests/harness/edit-model/manifest.json"
SPLICE_FILE = "tests/test_splice.c"
# Whose value the row asserts, by the classification of the disagreement.
EXPECT_MODEL = "model"
EXPECT_EDITOR = "editor"
# What a field of the dump is read through in a row.
FIELD_READ = {
    "marks": "(w.mb, w.me)",
    "cursor": "w.cursor",
    "anchor": "w.ks",
    "text": "w.lines",
    "save": "w.save",
    "steps": "(w.ud, w.rd)",
    "mode": "(w.ins, w.flg)",
    "eol": "w.eol",
    "breakpoints": "sorted(w.brp)",
}
# The fields whose value is one place, or a pair of places, in the text.
PLACE_FIELDS = ("cursor", "anchor")
PAIR_FIELDS = ("marks", "steps", "mode")
# The steps that leave a box the row has to close before the next key: the
# two dialogs a walk can open.
BOX_STEPS = ("replace_all", "option_set")
# The buffer owner's operations, as tests/edit_driver.c names them: a step of
# a walk is one of these when the C driver can run it.
DRIVER_OPS = frozenset(("splice", "delete", "blank", "split", "move", "copy",
                        "undo", "redo", "mark", "brp"))
# A seed of this many rows or fewer is written out in the row; a longer one is
# the array's, named by its level.
SEED_LITERAL_ROWS = 4
# The control byte of Ctrl-A, of Ctrl-Z, and what a letter is above them.
CTRL_A = 1
CTRL_Z = 26
CTRL_OFFSET = 64
INDENT = " " * 4
BODY = " " * 8
SESSION_OPEN = "with EditSession("
SESSION_CONT = " " * (len(INDENT) + len(SESSION_OPEN))
DOC_WIDTH = 78
# A row's line, and what starts the note that names the walk's step on it.
SEND_WIDTH = 88
COMMENT_MARK = "  #"
WORDS = re.compile(r"[^A-Za-z_0-9]+")


def key_names():
    """{key: the name the oracle gives it}, so a row writes ``SHIFT_RIGHT``
    and not the bytes a terminal sends."""
    out = {}
    for name in sorted(vars(oracle)):
        if not name.isupper():
            continue
        value = getattr(oracle, name)
        if isinstance(value, str) and value not in out:
            out[value] = name
    return out


KEY_NAMES = key_names()
# The names a key's source can use: the oracle's key constants and its two
# chord helpers.
KEY_WORDS = frozenset(KEY_NAMES.values()) | {"ctrl", "alt"}


def ctrl_source(key):
    """``ctrl("u")`` for a control byte, else None."""
    if len(key) == 1 and CTRL_A <= ord(key) <= CTRL_Z:
        return 'ctrl("%s")' % chr(ord(key) + CTRL_OFFSET).lower()
    return None


def key_source(key):
    """The source of one key: the oracle's name for it, the Alt or Ctrl chord
    it is made of, else the key's own literal."""
    if key in KEY_NAMES:
        return KEY_NAMES[key]
    if key.startswith(oracle.ESC):
        tail = key[len(oracle.ESC):]
        if len(tail) == 1 and tail.isprintable():
            return 'alt("%s")' % tail
        return "ESC + " + _tail_source(tail)
    chord = ctrl_source(key)
    if chord is not None:
        return chord
    return text_literal(key)


def _tail_source(tail):
    """The source of what follows a lone Esc in a key."""
    if tail in KEY_NAMES:
        return KEY_NAMES[tail]
    chord = ctrl_source(tail)
    if chord is not None:
        return chord
    return text_literal(tail)


# What a text's source escapes: the quotes and the blanks that a reader would
# not see, and every byte that is not printable.
TEXT_ESCAPES = {"\n": "\\n", "\r": "\\r", "\t": "\\t", '"': '\\"', "\\": "\\\\"}


def text_literal(text):
    """The source of @text in double quotes, as the rows beside it write
    theirs."""
    out = []
    for char in text:
        if char in TEXT_ESCAPES:
            out.append(TEXT_ESCAPES[char])
        elif char.isprintable():
            out.append(char)
        else:
            out.append("\\x%02x" % ord(char))
    return '"%s"' % "".join(out)


def bytes_literal(data):
    """The source of @data as the bytes a file holds."""
    return "b" + text_literal(data.decode("latin-1"))


def key_words(key):
    """The oracle names one key's source is written with."""
    return set(w for w in WORDS.split(key_source(key)) if w in KEY_WORDS)


def step_comment(step):
    """What the walk called this step, beside its keys."""
    name, arg = step
    if arg is None:
        return name
    return "%s %r" % (name, arg)


def send_lines(style, steps):
    """The body of the row: one ``send`` per step with its keys written out,
    the walk's name for the step beside them, and the closing of a box a
    dialog step leaves."""
    out = []
    for name, arg in steps:
        keys = [key_source(k) for k in keymap.keys_for(style, name, arg)]
        call = "s.send([%s])" % ", ".join(keys)
        says = step_comment((name, arg))
        if len(BODY) + len(call) + len(says) + len(COMMENT_MARK) <= SEND_WIDTH:
            out.append("%s%s%s %s" % (BODY, call, COMMENT_MARK, says))
        else:
            out.append("%s# %s" % (BODY, says))
            out.append(textwrap.fill(call, width=SEND_WIDTH, initial_indent=BODY,
                                     subsequent_indent=BODY + INDENT))
        if name in BOX_STEPS:
            out.append("%sleave_box(s, s.last)" % BODY)
    return out


def steps_of(result):
    """The step list of a result, as (name, argument)."""
    return shrink.steps_from_json(result["steps"])


def seed_source(result):
    """(the name of the seed's constant, its source): a short file is written
    out, a long one is the array's, named by its level."""
    kind = result["levels"]["file"].split(".")[0]
    text = option_row.FILE_TEXT[kind]
    name = "SEED_" + kind.upper()
    rows = text.split(b"\n")
    if len(rows) <= SEED_LITERAL_ROWS:
        return name, "%s = %s" % (name, bytes_literal(text))
    return name, ('# The array\'s "%s" file: %d rows, one of them near the '
                  "window's width.\n%s = option_row.FILE_TEXT[\"%s\"]"
                  % (kind, len(rows), name, kind))


def rc_source(result, name):
    """(the source of the options file's constant, what it holds in words):
    the levels the array's defaults do not have."""
    levels = result["levels"]
    odd = ["%s=%s" % (f, levels[f]) for f in sorted(levels)
           if levels[f] != option_row.FACTORS[f][0]]
    says = "the array's defaults" if not odd else ", ".join(odd)
    return "%s = %s" % (name, text_literal(result["xwperc"])), says


def place_source(value):
    """The source of a place in the text, ``(row, column)``."""
    return "(%d, %d)" % (value[0], value[1])


def value_source(field, value):
    """The source of the value a row asserts for @field."""
    if field in PLACE_FIELDS:
        return place_source(value)
    if field == "marks":
        return "(%s, %s)" % (place_source(value[0]), place_source(value[1]))
    if field in PAIR_FIELDS:
        return "(%r, %r)" % (value[0], value[1])
    if field == "text":
        rows = ['(%s, %s)' % (text_literal(end), bytes_literal(data.encode("latin-1")))
                for end, data in value]
        return "[" + ", ".join(rows) + "]"
    if field == "breakpoints":
        return repr(list(value))
    return repr(value)


def assertion(result, expect):
    """The assertion on the field that disagreed, holding the value @expect
    names: the model's for an editor that broke a promise, the editor's for a
    model that was wrong."""
    field = result["found"]["field"]
    if field not in FIELD_READ:
        raise ValueError("no row form for the field %r" % field)
    read = FIELD_READ[field]
    return "%sassert %s == %s, %s" % (INDENT, read,
                                      value_source(field, result["found"][expect]),
                                      read)


def docstring(says):
    """The row's docstring, wrapped as the rows beside it are."""
    text = textwrap.fill(says, width=DOC_WIDTH, initial_indent=INDENT + '"""',
                         subsequent_indent=INDENT)
    return text + '"""'


def leave_box_helper():
    """The helper a row uses to close a box a dialog step left open."""
    return ('def leave_box(session, dump):\n'
            '    """The dump of the editor reading keys in the text again: a\n'
            '    box the step left open (a Replace\'s "Replaced N") is closed\n'
            '    with Esc, sent on its own as the editor reads a lone Esc."""\n'
            '    if dump.ctx != "edit":\n'
            '        return session.send([ESC])\n'
            '    return dump')


def imports_needed(result, incoherence):
    """The import lines the row needs, which its file may not have yet."""
    names = set(["EditSession"])
    style = result["levels"]["keys"]
    for step in steps_of(result):
        for key in keymap.keys_for(style, step[0], step[1]):
            names.update(key_words(key))
    if incoherence or any(step[0] in BOX_STEPS for step in steps_of(result)):
        names.add("ESC")
    out = ["from edit_model.oracle import %s  # noqa: E402"
           % ", ".join(sorted(names))]
    if needs_seed_constant(result):
        out.append("from edit_model import option_row  # noqa: E402")
    if incoherence:
        out.append("from wpe_driver import incoherence  # noqa: E402")
    return out


def needs_seed_constant(result):
    """Is the row's file one of the array's long ones?"""
    kind = result["levels"]["file"].split(".")[0]
    return len(option_row.FILE_TEXT[kind].split(b"\n")) > SEED_LITERAL_ROWS


def row_source(result, name, scenario, says, expect, incoherence, rc_name):
    """(the constants the row needs, the row itself, the helpers it needs):
    the scenario id, the marker, what the user sees, the keys of the shrunk
    walk and the value the field must have."""
    rc_line, rc_says = rc_source(result, rc_name)
    seed_name, seed_line = seed_source(result)
    constants = ["# The shrunk walk's options file: %s." % rc_says, rc_line, "",
                 seed_line]
    helpers = []
    if any(step[0] in BOX_STEPS for step in steps_of(result)):
        helpers.append(leave_box_helper())
    out = ["# @scenario %s" % scenario]
    if incoherence:
        out.append('@incoherence("%s")' % incoherence)
    out.append("def test_%s(tmp_path):" % name)
    out.append(docstring(says))
    out.append(INDENT + SESSION_OPEN + "str(tmp_path), %s, filename=\"%s\","
               % (seed_name, result["filename"]))
    out.append("%sxwperc=%s) as s:" % (SESSION_CONT, rc_name))
    out.extend(send_lines(result["levels"]["keys"], steps_of(result)))
    out.append("%sw = s.last.win" % BODY)
    out.append(assertion(result, expect))
    return "\n".join(constants), "\n".join(out), helpers


def manifest_source(scenario, requirement, name, incoherence):
    """The manifest row for this row, in the manifest's own words."""
    entry = {"id": scenario, "requirement": requirement, "layer": "ncurses",
             "test": "%s::test_%s" % (ROWS_FILE, name), "status": "new"}
    if incoherence:
        entry["known"] = "INCOHERENCE: " + incoherence
    return json.dumps(entry, indent=1)[1:-1].strip("\n")


def driver_gaps(result):
    """The steps of the walk the buffer owner's driver has no command for:
    with any of them the disagreement lives in the editor's key loop, not in
    the owner, and no case of test_splice.c reproduces it."""
    return sorted(set(step[0] for step in steps_of(result)
                      if step[0] not in DRIVER_OPS))


def c_case_note(result):
    """What to say about a case of test_splice.c for this disagreement: the
    driver's commands take the coordinates of a row, which a walk's steps do
    not carry, so a case is written by hand and only when every step of the
    walk is an operation the owner has."""
    gaps = driver_gaps(result)
    if gaps:
        return ("no case in %s: the driver has no command for %s"
                % (SPLICE_FILE, ", ".join(gaps)))
    return ("%s: every step is an owner command, but the driver takes the rows "
            "and columns a walk does not carry, so the case is written by hand"
            % SPLICE_FILE)


def main(argv):
    """Print the row, its manifest entry and what there is to say about a C
    case, for the disagreement in the result file the arguments name."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--result", required=True, help="a shrink-result.json")
    ap.add_argument("--name", required=True,
                    help="what the user sees, in the row's own words (the row "
                         "is test_<name>)")
    ap.add_argument("--scenario", required=True, help="SC-edit-model-NN")
    ap.add_argument("--requirement", required=True,
                    help="the manifest's one line for the scenario")
    ap.add_argument("--says", required=True,
                    help="the row's docstring: what the user sees and what the "
                         "manual or the chapter promises")
    ap.add_argument("--expect", choices=(EXPECT_MODEL, EXPECT_EDITOR),
                    default=EXPECT_MODEL,
                    help="whose value the row asserts (default: the model's, "
                         "for an editor that broke a promise)")
    ap.add_argument("--incoherence", default=None,
                    help="the marker's words, for a disagreement the editor "
                         "has to answer for")
    ap.add_argument("--rc-name", default="ROW_RC",
                    help="the name of the options file's constant")
    args = ap.parse_args(argv)

    with open(args.result, encoding="utf-8") as fh:
        result = json.load(fh)
    constants, row, helpers = row_source(
        result, args.name, args.scenario, args.says, args.expect,
        args.incoherence, args.rc_name)
    print("## put in %s, after the last row" % ROWS_FILE)
    for line in imports_needed(result, args.incoherence):
        print("## its imports: %s" % line)
    print()
    print(constants)
    for helper in helpers:
        print()
        print(helper)
    print()
    print(row)
    print()
    print("## put in %s, after the last scenario" % MANIFEST)
    print("  {")
    print("  %s" % manifest_source(args.scenario, args.requirement, args.name,
                                    args.incoherence).replace("\n", "\n  "))
    print("  },")
    print()
    print("## %s" % c_case_note(result))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
