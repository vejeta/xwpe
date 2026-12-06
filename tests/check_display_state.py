#!/usr/bin/env python3
"""check_display_state.py -- synthetic input goes through the display owner.

A graphical row used to send its own input and start its own display
servers, so what the row before it left on the display (a button down, a
key down, a compositor with a shifted pointer, a dead server) reached the
next row unseen.  tests/display_state.py owns that state: its Door is the
one sender of input and its DisplayState the one starter of the suite's
servers.  This check keeps it that way.

The rules, each on the Python AST (a string constant is compared by its
VALUE; docstrings, bare strings and comments are never offences):

  D1  a string equal to the sender's name ("xdotool"), a path whose
      basename is it, or a command string whose first word is it, anywhere
      outside tests/display_state.py: no second sender, whether it is built
      into an argument vector or kept in a variable.
  D2  a string equal to one of the verbs only the door sends (mousedown,
      mouseup, keydown, keyup, windowsize), outside the owner: a verb that
      goes through a helper or a variable is seen too.
  D3  the string "--clearmodifiers" outside the owner: the door adds it, and
      only while no button is down.
  D4  a call of start_compositor or start_x_server outside the owner (the
      definitions in tests/gui_owner.py are not calls).
  D6  a fixture named xserver, display_row or x_session defined outside the
      two suite conftests, a call of serve_display outside them, or the name
      x_session used outside them and the two test_display_row.py files: a
      module that serves a display without the row's cycle, whether or not it
      starts a server of its own.
  D5  inside the owner itself: a button verb (mousedown, mouseup, click) in
      one argument list with "--window", which is how a button event is
      sent to a compositor's window and aborts it; and a "mousedown" outside
      Door.held_button and outside the refusal table OWNED_VERBS, because a
      press that is not inside held_button has no release in a `finally`.

What a scan cannot see (a verb built from pieces) is closed at run time:
the door is the only sender, Door.tool refuses the owned verbs, and the
cycle errors any row that ends with a button down.

The sites that remain are counted per file and rule in
tests/display-state.allow (`file rule count reason`), which --print-allow
writes from a scan of the tree; a count may only fall, and a line above the
measurement is stale and fails.  The files of tests/eval/ are not scanned:
that folder holds experiments of another session.  This file is not scanned
either: it holds the names.

  check_display_state.py [--srcdir DIR] [--allow FILE] [--selftest]
  check_display_state.py [--srcdir DIR] --print-allow

--selftest plants one offence per rule, a clean file with the same words in
a docstring, and a clean owner file, in a scratch folder, and fails unless
the scan names each offence and spares both clean files.  With no option the
self-test runs, then the tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import os
import sys
import tempfile

RULE_SENDER = "D1"
RULE_VERB = "D2"
RULE_RESET = "D3"
RULE_STARTER = "D4"
RULE_OWNER = "D5"
RULE_SKIP = "D6"
RULES = (RULE_SENDER, RULE_VERB, RULE_RESET, RULE_STARTER, RULE_OWNER,
         RULE_SKIP)

SENDER = "xdotool"
OWNED_VERBS = ("mousedown", "mouseup", "keydown", "keyup", "windowsize")
BUTTON_VERBS = ("mousedown", "mouseup", "click")
RESET_OPTION = "--clearmodifiers"
WINDOW_OPTION = "--window"
PRESS_VERB = "mousedown"
STARTERS = ("start_compositor", "start_x_server")
HELD_FUNCTIONS = ("held_button", "held_key")
VERB_TABLE_NAMES = ("OWNED_VERBS",)
# The fixtures that carry the row's cycle, the call that serves a display
# without it, and the files that may define or use them.
CYCLE_FIXTURES = ("xserver", "display_row", "x_session")
SERVE_CALL = "serve_display"
SESSION_NAME = "x_session"
CYCLE_HOMES = (os.path.join("tests", "x11", "conftest.py"),
               os.path.join("tests", "wayland", "conftest.py"))
CYCLE_USERS = CYCLE_HOMES + (
    os.path.join("tests", "x11", "test_display_row.py"),
    os.path.join("tests", "wayland", "test_display_row.py"))

OWNER_FILE = os.path.join("tests", "display_state.py")
SELF_FILE = os.path.join("tests", "check_display_state.py")
SKIPPED_FOLDERS = ("eval", ".venv", "__pycache__")

REASONS = {
    RULE_SENDER: "sends or names the sender itself, to move onto the door",
    RULE_VERB: "names a verb only the door sends, to move onto the door",
    RULE_RESET: "adds the modifier reset itself, to move onto the door",
    RULE_STARTER: "starts a display of its own or the suite's, counted",
    RULE_OWNER: "a press or a button event in the owner that is not allowed",
    RULE_SKIP: "serves a display of its own without the row's cycle, counted",
}
# Files whose sites are not senders to move: they name the tool for the tool
# gates, or press around the door on purpose to see the cycle name it.
FILE_REASONS = {
    "tests/host_tools.py": "names the tool for the layer gates, sends nothing",
    "tests/engine_guard.py": "names the tool in the tool farm's list, sends "
                             "nothing",
    "tests/check_test_real_tools.py": "names the tool in a list of tools "
                                      "that may run, sends nothing",
    "tests/test_harness_verdicts.py": "names the tool in a list of missing "
                                      "tools, sends nothing",
    "tests/test_display_state.py": "the guard rows press around the door on "
                                   "purpose, and one starts a server to end "
                                   "it",
}

# One offence per rule and clean files, planted by the self-test.  The text
# is a string, so this file holds no offence itself.  (name, text, rule,
# whether the text is scanned as the owner's own file)
CANARIES = (
    ("sender_argv.py", 'import subprocess\nsubprocess.run(["xdotool", "key", "a"])\n',
     RULE_SENDER, False),
    ("sender_path.py", 'BIN = "/usr/bin/xdotool"\n', RULE_SENDER, False),
    ("sender_command.py", 'CMD = "xdotool getmouselocation"\n', RULE_SENDER,
     False),
    ("sender_variable.py", 'tool = "xdotool"\nrun([tool, "click", "1"])\n',
     RULE_SENDER, False),
    ("verb_helper.py", 'def press():\n    return send("mousedown", "1")\n',
     RULE_VERB, False),
    ("verb_resize.py", 'VERB = "windowsize"\n', RULE_VERB, False),
    ("reset_option.py", 'ARGS = ["key", "--clearmodifiers", "a"]\n',
     RULE_RESET, False),
    ("starter_x.py", 'x = owner_api.start_x_server(owner, request, d)\n',
     RULE_STARTER, False),
    ("starter_wl.py", 'start_compositor(owner, request, x, d, 1, 1)\n',
     RULE_STARTER, False),
    ("shadow_fixture.py",
     'def xserver(x_session):\n    with serve_display(x_session.x_display):\n'
     '        yield 1\n', RULE_SKIP, False),
    ("shadow_serve.py", 'serve_display(display)\n', RULE_SKIP, False),
    ("shadow_session.py", 'def test_a(x_session):\n    return 1\n',
     RULE_SKIP, False),
    ("owner_button_window.py",
     'def f(door):\n    door.run("mouseup", "--window", w)\n', RULE_OWNER, True),
    ("owner_click_window.py",
     'ARGV = ["click", "--window", "1", "1"]\n', RULE_OWNER, True),
    ("owner_press_outside.py",
     'def press(door):\n    door.run("mousedown", "1")\n', RULE_OWNER, True),
)

CLEAN_DOCSTRING = (
    '"""xdotool mousedown --clearmodifiers --window start_x_server(): the\n'
    'words of the rules in a docstring."""\n'
    'import os\n'
    '# xdotool windowsize --clearmodifiers in a comment\n'
    'def f():\n'
    '    """mousedown in a function docstring."""\n'
    '    "a bare string statement: xdotool keydown"\n'
    '    return os.path.join("x", "y")\n'
    'start_x_server_name = "not a call"\n')

CLEAN_OWNER = (
    '"""The owner: xdotool, mousedown --window in a docstring."""\n'
    'OWNED_VERBS = ("mousedown", "mouseup", "keydown", "keyup", "windowsize")\n'
    'SENDER = "xdotool"\n'
    'RESET = "--clearmodifiers"\n'
    'class Door:\n'
    '    def held_button(self, button):\n'
    '        self._run("mousedown", str(button))\n'
    '        try:\n'
    '            yield\n'
    '        finally:\n'
    '            self._run("mouseup", str(button))\n'
    '    def tool(self, verb, *args):\n'
    '        return self._run(verb, "--window", "1")\n'
    '    def click(self, button):\n'
    '        self._run("click", "--repeat", "1", str(button))\n'
    'def start_x_server(owner):\n'
    '    return None\n')


def _docstring_nodes(tree):
    """The ids of the string nodes that are a docstring or a bare string
    statement: text for a reader, never an argument or a name."""
    ids = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant) \
                and isinstance(node.value.value, str):
            ids.add(id(node.value))
    return ids


def _first_word(text):
    """The first blank-separated word of @text, or ''."""
    words = text.split(None, 1)
    return words[0] if words else ""


def _names_sender(value):
    """True when the string @value is the sender, a path to it, or a command
    that starts with it."""
    if value == SENDER:
        return True
    if os.path.basename(value) == SENDER:
        return True
    return os.path.basename(_first_word(value)) == SENDER


def _call_name(node):
    """The name a call is made by (f or x.f), or ''."""
    func = node.func
    if isinstance(func, ast.Attribute):
        return func.attr
    return getattr(func, "id", "")


def _skips_the_cycle(node, name):
    """True when @node, in the file @name, defines a cycle fixture or serves
    a display where only the suite conftests may, or names the session
    fixture where only they and the guard rows may."""
    if name not in CYCLE_HOMES:
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) \
                and node.name in CYCLE_FIXTURES:
            return True
        if isinstance(node, ast.Call) and _call_name(node) == SERVE_CALL:
            return True
    if name not in CYCLE_USERS:
        if isinstance(node, ast.arg) and node.arg == SESSION_NAME:
            return True
        if isinstance(node, ast.Name) and node.id == SESSION_NAME:
            return True
    return False


def _outside_owner_hits(tree, docstrings, name=""):
    """{rule: [line]} of rules D1 to D4 and D6 in a file that is not the
    owner; @name is the file's path relative to the tree."""
    found = {rule: [] for rule in RULES}
    for node in ast.walk(tree):
        line = getattr(node, "lineno", None)
        if _skips_the_cycle(node, name):
            found[RULE_SKIP].append(line)
        if isinstance(node, ast.Call) and _call_name(node) in STARTERS:
            found[RULE_STARTER].append(line)
        if not (isinstance(node, ast.Constant) and isinstance(node.value, str)):
            continue
        if id(node) in docstrings:
            continue
        value = node.value
        if _names_sender(value):
            found[RULE_SENDER].append(line)
        if value in OWNED_VERBS:
            found[RULE_VERB].append(line)
        if value == RESET_OPTION:
            found[RULE_RESET].append(line)
    return found


def _exempt_in_owner(tree):
    """The ids of the string nodes the owner may hold a press verb in: the
    bodies of held_button and held_key and the table of refused verbs."""
    ids = set()
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) \
                and node.name in HELD_FUNCTIONS:
            ids.update(id(n) for n in ast.walk(node))
        if isinstance(node, ast.Assign) and any(
                isinstance(t, ast.Name) and t.id in VERB_TABLE_NAMES
                for t in node.targets):
            ids.update(id(n) for n in ast.walk(node.value))
    return ids


def _string_elements(node):
    """The string values among the direct arguments or elements of @node."""
    if isinstance(node, ast.Call):
        parts = list(node.args)
    else:
        parts = list(node.elts)
    return [p.value for p in parts
            if isinstance(p, ast.Constant) and isinstance(p.value, str)]


def _owner_hits(tree, docstrings):
    """{rule: [line]} of rule D5 in the owner's own file."""
    found = {rule: [] for rule in RULES}
    exempt = _exempt_in_owner(tree)
    for node in ast.walk(tree):
        line = getattr(node, "lineno", None)
        if isinstance(node, (ast.Call, ast.List, ast.Tuple)):
            strings = _string_elements(node)
            if WINDOW_OPTION in strings and set(strings) & set(BUTTON_VERBS):
                found[RULE_OWNER].append(line)
        if isinstance(node, ast.Constant) and node.value == PRESS_VERB \
                and id(node) not in docstrings and id(node) not in exempt:
            found[RULE_OWNER].append(line)
    return found


def offences(source, name="<source>", owner=False):
    """{rule: [line, ...]} for the Python @source; @owner says it is the
    owner's own file, which only rule D5 applies to."""
    tree = ast.parse(source, filename=name)
    docstrings = _docstring_nodes(tree)
    if owner:
        return _owner_hits(tree, docstrings)
    return _outside_owner_hits(tree, docstrings, name)


def _python_files(root):
    """Every .py file below @root/tests, skipping the folders of
    SKIPPED_FOLDERS, as paths relative to @root."""
    base = os.path.join(root, "tests")
    for folder, names, files in os.walk(base):
        names[:] = [n for n in names if n not in SKIPPED_FOLDERS]
        for name in files:
            if name.endswith(".py"):
                yield os.path.relpath(os.path.join(folder, name), root)


def scan(root):
    """{(file, rule): [line, ...]} of the offences of the tree."""
    found = {}
    for rel in sorted(_python_files(root)):
        if rel == SELF_FILE:
            continue
        with open(os.path.join(root, rel), encoding="utf-8",
                  errors="replace") as fh:
            hits = offences(fh.read(), rel, owner=rel == OWNER_FILE)
        for rule, lines in hits.items():
            if lines:
                found[(rel, rule)] = sorted(set(lines))
    return found


def read_allow(path):
    """{(file, rule): count} from the allow file; comments and blanks
    skipped."""
    allowed = {}
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            words = line.split(None, 3)
            allowed[(words[0], words[1])] = int(words[2])
    return allowed


def judge(found, allowed):
    """The messages that fail the check: a file with more offences than the
    allow file counts, and an allow line the tree no longer needs."""
    problems = []
    for (rel, rule), lines in sorted(found.items()):
        allowance = allowed.get((rel, rule), 0)
        if len(lines) > allowance:
            problems.append(
                "%s: %s: %d offence(s) at line(s) %s, allowed %d; send input "
                "through tests/display_state.py (Door) and take the display "
                "from DisplayState instead"
                % (rel, rule, len(lines),
                   ", ".join(str(n) for n in lines), allowance))
    for (rel, rule), count in sorted(allowed.items()):
        have = len(found.get((rel, rule), []))
        if rule in RULES and have < count:
            problems.append("%s: %s: allowed %d but the tree has %d; lower "
                            "the count in the allow file"
                            % (rel, rule, count, have))
    return problems


def allow_text(found):
    """The text of an allow file that counts exactly what @found holds."""
    lines = ["# file rule count reason",
             "# The test files that still send input or start a display "
             "themselves,",
             "# exact counts per rule (see tests/check_display_state.py); a "
             "count may only fall."]
    for (rel, rule), hits in sorted(found.items()):
        reason = FILE_REASONS.get(rel, REASONS[rule])
        lines.append("%s %s %d %s" % (rel, rule, len(hits), reason))
    return "\n".join(lines) + "\n"


def _plant(root, name, text):
    """Write one canary file under root/tests."""
    with open(os.path.join(root, "tests", name), "w", encoding="utf-8") as fh:
        fh.write(text)


def selftest():
    """Plant the canaries; the scan must name each offence under its rule and
    spare the clean files.  Returns the messages of a blind scanner."""
    blind = []
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        for name, text, _rule, owner in CANARIES:
            if not owner:
                _plant(root, name, text)
        _plant(root, "clean.py", CLEAN_DOCSTRING)
        _plant(root, "display_state.py", CLEAN_OWNER)
        found = scan(root)
        for name, text, rule, owner in CANARIES:
            if owner:
                if not offences(text, name, owner=True)[rule]:
                    blind.append("selftest: the owner scan did not name %s "
                                 "under %s" % (name, rule))
            elif (os.path.join("tests", name), rule) not in found:
                blind.append("selftest: the scan did not name %s under %s"
                             % (name, rule))
    for clean in ("clean.py",):
        if any(key[0] == os.path.join("tests", clean) for key in found):
            blind.append("selftest: the scan named the clean file %s" % clean)
    if any(True for hits in offences(CLEAN_OWNER, "owner", owner=True).values()
           if hits):
        blind.append("selftest: the owner scan named the clean owner file")
    return blind


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--srcdir", default=os.environ.get("srcdir", "."))
    parser.add_argument("--allow", default=None)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--print-allow", action="store_true")
    args = parser.parse_args(argv)
    if args.print_allow:
        sys.stdout.write(allow_text(scan(args.srcdir)))
        return 0
    blind = selftest()
    for message in blind:
        print("check-display-state: FAIL " + message)
    if blind or args.selftest:
        if not blind:
            print("check-display-state: selftest ok")
        return 1 if blind else 0
    allow = args.allow or os.path.join(args.srcdir, "tests",
                                       "display-state.allow")
    problems = judge(scan(args.srcdir), read_allow(allow))
    for message in problems:
        print("check-display-state: FAIL " + message)
    if problems:
        return 1
    print("check-display-state: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
