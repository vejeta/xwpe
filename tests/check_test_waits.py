#!/usr/bin/env python3
"""check_test_waits.py -- one owner decides how long a wait lasts.

A row waits for a screen or a trace line for a time it names.  On a slow or
loaded host that time is stretched by XWPE_TEST_WAIT_SCALE, and the stretch
is applied in one place: tests/gui_owner.py reads the variable (scaled()),
and tests/wpe_driver.py (wait_deadline, wait_screen) turns a row's seconds
into a deadline.  A row that reads the variable itself, loops on its own
clock, or stretches a time before it hands it to the owner makes the wait
too short next to a mock reply that is stretched (the late reply came after
the wait ended) or too long (stretched twice).

Rule WA: no Python file under tests/ except tests/gui_owner.py reads
XWPE_TEST_WAIT_SCALE from the environment (environ.get, environ[...],
getenv).  Writing it into the environment of a child is not a read.

Rule WB: no file except tests/wpe_driver.py and tests/gui_owner.py runs a
wait loop of its own: no function named wait_screen or _wait_screen (any
suffix).  A file asks wpe_driver.wait_screen or an owner wait; a deadline it
writes from a clock is rule WS, and a loop that waits is rule WL.

Rule WC: no call of one of the owner's waits (OWNER_WAITS: wait_screen,
wait_until, wait_for, holds_within, wait_trace, wait_box_keys, trace_order,
ended_within) passes a time that is already stretched (an argument that names
WAIT_SCALE or calls scaled(), or a name defined so, in the file or imported from
a file of the tree): the owner stretches it, so the wait would last the scale
twice.  A helper whose parameter reaches one of those waits, or that
multiplies its time by WAIT_SCALE or calls scaled() itself (WpeSession._drain),
is followed, so a stretched time handed to the helper is named at the call of
the helper.  A method call `x.name(...)` is read through the methods of that
name in the tree: if they all stretch, the call is rule WC; if some do and some
do not and the file does not say what x is (`x = Cls(...)`, `with Cls(...) as
x`, `self`), the call is rule WH, "ambiguous helper <name>: <files>", and is
named instead of skipped.

Rule WN: no file but the two owners waits for a line the waiting box writes
itself.  A slow command makes the editor write "<family> wait open ...",
"<family> wait ignored=..." and "keys hold <hold> ..."; a wait whose needle
is the start of one ("changeset", "changeset revert"), or holds a line of
one in more than one word, takes the box's line for the event the row wanted.
A row waits for the review on gui_owner.REVIEW_OPENED / REVIEW_SETTLED, for a
revert on REVERT_ALL_DONE, and for the box itself through gui_owner's
box_*_line functions.  The lines are derived from the product (we_ai_ws.c,
we_ai_wait.c, we_paint.c); the self-test fails when that finds nothing or
misses a family.  It is not swept: no site is allowed.
A wait_trace whose needle is also the shared start of more than one longer
trace format of the product ("changeset commit" starts "... verify same",
"... applied hook changes n=" and "... end") is a site too: the row reads
the result of the action on the first of those lines.  It waits for the last
line of the action instead.

Rule WM: a row does not derive a count or a lower bound from its own clock
against a limit, delay, pace or grace of the product.  In a function or at
module level, a name bound to a clock reading or to a span of two (by
assignment, tuple unpacking, annotated or augmented assignment) may not feed
a count (`expected = (held - REPEAT_DELAY_S) / REPEAT_PACE_S`, `int(held //
PACE_S)`, a clock call inline), and an assert may not hold such a span, a
clock call inline included, from below against an UPPER_CASE constant that
names a limit (`elapsed >= TOOL_TIMEOUT_S + CHILD_GRACE_S`, `LIMIT_S <=
elapsed < X`, `not elapsed < LIMIT_S`).  A
host that starts the editor or its command late stretches the span but not the
product's own limit, so the row fails on the host and not on the product.  The
row reads the editor's trace (tests/hold_rows.py check_repeat_pace) or the limit
it handed the editor (gui_owner.product_option_seconds).  A ceiling is not a
site.  Sites that are left are counted in the allow file.

Rule WG: no file but tests/gui_owner.py and tests/git_standin.py names the lines
the editor writes before each command the assistant starts (`agent tool start
n=<serial> family=<word>`, `agent tool pid=<pid> n=<serial>`): a string that holds
one (a literal, a regular expression), an import of a name bound to one, or a read
of the owner's name for one off its module.  A row that needs "the round's first
git" or "a start after Esc" asks the owner (tool_starts, family_started,
starts_after) and holds a family with the stand-in; it never counts the lines.
Swept: the sites left are counted in the allow file and the count may only fall.
The self-test fails when the product (we_ai.c) no longer writes the two formats or
the owner's words for the families that have no box are not the product's.

Rule WO: in tests/test_debugger_integration.py an assert whose test reads the
screen or Messages through a reader (_messages_hold, _messages_lines, _screen,
display) and is not the value of an owner wait is a one-shot read: it takes what
the screen holds now for what a wait for ANOTHER state promised.  It needs, on
the line above, either an owner wait whose predicate reads the same way for the
same needle, or a comment `# with <what>: <file> <function>` naming the editor
function that keeps the two in order; a promise whose file or function the tree
does not have is named at the comment's own line.  Swept, in its own allow file
(tests/one-shot-reads.allow): the sites left are counted and the count may only
fall.  The self-test plants a bare read, a read of another needle than the wait
above it, and two broken promises.

Rule WP: the C side has one reader of the scale in the product and one in
the tests.  we_dap_sync.c stretches a wait for an adapter's answer and
tests/test_watchdog.h every bound a C test arms; each is its owner's.  The
quoted name anywhere else in a top-level *.c or *.h, or in a *.c or *.h below
tests/, outside comments, is a second reader and fails: what it would stretch
is a bound the product keeps to itself, and moving one is a design and not a
patch.  Writing the name into a child's environment (setenv, unsetenv,
putenv) is not a read, as in rule WA.

Rule WR: no file but the two owners sleeps inside a wait loop (a loop that
leaves on a state, not on the clock).  A wait that sleeps reads nothing
from the terminal of the editor it waits for, and an editor whose pty fills
blocks in its own write before the line the row waits for.  The rule reads
every scope that holds statements (the module, class bodies, functions at any
depth) and counts a sleep once.  It is swept.  It does not see a sleep behind
a method of a class, a recursion in place of a loop, or a driver that reads
its own master in a loop of its own and neither sleeps nor calls the
session's reader.  A wait asks wpe_driver.wait_until, wait_screen or
wait_trace.

Rule WT: no file but the two owners calls a read primitive of the session
(READ_PRIMITIVES: _drain, _read_for) inside a wait loop of its own.  Such a
loop reads the terminal, but it takes the turn by hand: the owner's
wait_until / wait_trace / wait_screen also read the sources the owner holds
(a second session, a server's start box) and stretch the grain of looking
once.  It is swept.  The match is by attribute name, so a fake's own _drain
is counted too.  A call outside a wait loop (a settle read after a key) is
not WT.

Rule WU: no call of an owner wait that ends by returning a false value
(RETURNING_WAITS: wait_until, wait_screen, wait_pane_words, wait_trace,
holds_within, wait_question_keys, end_paste_until) drops
its value.  A wait that runs out returns False and the row goes on as if the
event had happened: it passes while the editor never did the thing.  A call
is a site when it stands alone as a statement (also behind `and` / `or` or
a conditional expression whose value is the statement's), is bound to a name
that nothing reads afterwards in that function or that a plain assignment of
the same block binds again before any read, or is bound to `_`.  A list, set
or dict of waits (a comprehension) is the value of its elements' waits.  A call of
a row's own function that returns one of these waits' value (`def _seen(s, n):
return wait_screen(s, n)`, to a fixed point), of a name bound to a lambda that
does, of an import alias (`from wpe_driver import wait_until as wu`) or a name
bound to a wait, or of `getattr(m, "wait_until")`, is one too, by its plain
name.  A call
in an assert, an if or while test, a return, an argument, an operand or a
name that is read later is read.  The waits that raise at the deadline
(wait_for, wait_box_keys, wait_text) cannot be dropped silently and are not
in the list; the self-test reads the two owners and fails unless the list is
their module-level wait_*, holds_* and *_until functions that return False,
or another such wait's value, or a computed value after a True, at their
deadline.  The match is by name or
attribute name, so `s.wait_screen(...)` is counted too.  It is swept.

Rule WL: outside the two owners no loop waits.  The loop is the unit, whatever
its body does: it is a site when its test, or a condition one of its exits sits
under, reads a clock (L1), or when it leaves on a state and lets time pass on a
path that reaches its next turn (L2), unless it types a key on every path of a
turn (L3, an act loop: page up until the top shows).  The details are in the
comment above WL_KEEPS.  Two files keep a loop and are checked instead of
counted (WL_KEEPS).  It is swept: the row states the event and its seconds,
the owner runs the loop.

Rule WV: in a file whose rows keep the editor's own second of silence
(gui_owner.KEEP_ANSWER_SILENCE, by that name, by its string, or by a name
imported from a file of the tree whose definition holds one) no key and no pause
is given less than that second through a wait that the scale stretches: a
`.key(..., delay=0.3)`, a `.burst(..., delay=0.3)` or a `_drain(0.3)`.  At scale 5
the key that was to come 0.3 s after the question came after 1.5 s, and the editor
took it for an answer, as it should.  Such a pause is wpe_driver.HisPace:
key_at_his_pace, pause_at_his_pace.  A pause of a second or more is a wait and
stays stretched.  Limits: a time that is a parameter or computed is not read, nor
is the pause of a helper in a file that does not keep the second.  Swept.

Rules WS, WD, WE, WF, WR, WK, WT, WU, WL, WO and WV are the swept ones: their sites
are counted per file in tests/test-waits.allow (WO in tests/one-shot-reads.allow)
and a count may only fall.  WF reads the text of a
program or of a stand-in script a row runs, and that text may hold no sleep
and read no clock: the program runs the same at every scale while the row's
wait stretches, so a program that times itself is a race no row can see.

Rule WS also reaches a delay helper, with no list of names:
  R-a  a name bound to a clock (`_real_sleep = time.sleep`) is a clock name
       of that file.
  R-b  a function of a file under tests/ that sleeps (a clock sleep, a
       select with a timeout, a call of a delay helper) outside a wait loop
       is a delay helper, whatever it is called, to a fixed point (a function
       that calls one is one).  A wait loop is a loop with an exit (break,
       return, raise, or a while test that is not a constant) whose
       condition reads something other than the clock and the loop's own
       counter.  So `while True: sleep`, `for _ in range(n): sleep` and
       `while time.time() < end: sleep` are delays, and a loop that leaves
       when a predicate holds is a wait.
  R-c  a call of a delay helper is a site of rule WS in the file of the
       call, however the name came (from-import, module attribute).
A method of a class (a session's focus()) is not reached: a sleep behind a
method is the owner's next sweep, with the `delay=` arguments.

The files of tests/eval/ are not scanned (another session's experiments);
nor is this file, which holds the names.

  check_test_waits.py [--srcdir DIR] [--selftest]

--selftest plants one offence per rule and clean files in a scratch folder
and fails unless the scan names the offences and not the clean files.  With
no option the self-test runs, then the tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import os
import re
import sys
import tempfile

# The rules walk the same trees again and again (ast.walk 91 million nodes for a tree of 1281 files, 70
# calls of it), which took 390 s on a slow machine.  What a walk gives depends on the tree alone and
# nothing here changes a tree, so each node is walked once: the answer is kept with the node it was made
# from (which keeps the node alive, so its id is never another node's) and dropped at the next source.
_WALKS = {}
_OWNS = {}


def _walked(node):
    """_walked(@node), made once for each node of the source being read."""
    entry = _WALKS.get(id(node))
    if entry is None or entry[0] is not node:
        entry = (node, list(ast.walk(node)))
        _WALKS[id(node)] = entry
    return entry[1]

RULE_READ = "WA"
RULE_LOOP = "WB"
RULE_DOUBLE = "WC"
RULE_CLOCK = "WS"
RULE_DURATION = "WD"
RULE_END = "WE"
RULE_PROGRAM = "WF"
RULE_PRODUCT = "WP"
RULE_WAIT_READS = "WR"
RULE_BOX_KEYS = "WK"
RULE_WAIT_TURN = "WT"
RULE_WAIT_VALUE = "WU"
RULE_WAIT_NEEDLE = "WN"
RULE_LOOP_WAIT = "WL"
# Rule WM: a count or a bound derived from a span of the row's own clock
# against a limit or delay of the product (see _derived_from_the_clock_sites).
RULE_DERIVED = "WM"
# The words of a product's limit or delay in an UPPER_CASE constant of a row.
PRODUCT_BOUND_NAME = re.compile(r"TIMEOUT|LIMIT|GRACE|DELAY|DEADLINE|PACE|BOUND")
# A stretched time handed to a method that some classes of the tree stretch and
# some do not, with a receiver the file does not name (see rule WH).
RULE_AMBIGUOUS = "WH"
# {(file, line): "ambiguous helper <name>: <files>"} for the sites of WH.
AMBIGUOUS_NOTES = {}
# Not a rule of a row: a name of WL_KEEPS that no longer holds a loop.
RULE_LOOP_KEEP = "WLK"
# Where the editor is is said by its start lines, read by one owner (see rule WG).
RULE_START_LINE = "WG"
# A read of the editor made once, after a wait for another state, says where
# the editor's promise is (see observe_sites).
RULE_OBSERVE = "WO"
# A row skips for a premise the editor decides: only the premise owner may.
RULE_SKIP = "WQ"
# A pause shorter than the editor's second, in a row that keeps that second, is
# made at the user's own pace (see his_pace_sites).
RULE_HIS_PACE = "WV"
RULES = (RULE_READ, RULE_LOOP, RULE_DOUBLE, RULE_CLOCK, RULE_DURATION, RULE_END,
         RULE_PROGRAM, RULE_PRODUCT, RULE_WAIT_READS, RULE_BOX_KEYS,
         RULE_WAIT_TURN, RULE_WAIT_VALUE, RULE_WAIT_NEEDLE, RULE_LOOP_WAIT,
         RULE_AMBIGUOUS, RULE_LOOP_KEEP, RULE_DERIVED, RULE_START_LINE,
         RULE_OBSERVE, RULE_SKIP, RULE_HIS_PACE)
# The owner waits that return a false value when their time runs out, instead
# of raising (rule WU).  The self-test fails unless this tuple is what the two
# owners' source does.
RETURNING_WAITS = ("end_paste_until", "holds_within", "wait_command", "wait_file_question", "wait_pane_words",
                   "wait_question_keys",
                   "wait_screen", "wait_trace", "wait_until")
# The private methods of WpeSession that read the editor's terminal: the
# session's own turn of a wait.  A loop of a row's own that calls one of them
# reads the terminal, but takes its turn by hand (rule WT).  The self-test
# fails unless this tuple is what the driver has.
READ_PRIMITIVES = ("_drain", "_press_alone", "_read_for", "_real_time")
# Rule WS: a reference to one of these of the time module is a clock of the
# row's own, whatever it is called (alias, from-import, getattr).
CLOCK_NAMES = ("sleep", "time", "monotonic", "perf_counter", "time_ns",
               "monotonic_ns", "perf_counter_ns", "clock_gettime",
               "clock_gettime_ns")
# The length a shell command's wait is given: a number, a field of the
# formatting the text goes through (%d, %(name)d, %s), a brace field of
# str.format ({} or {name}), or a variable of the shell ($X, ${X}, "$X").
# A program that fills its own length in is one the scan cannot measure, and
# it runs the same at every scale while the row's wait stretches.
PROGRAM_LENGTH = (r"(?:\d+"
                  r"|%\(\w+\)[#0\- +]?\d*(?:\.\d+)?[hlL]?[diouxXeEfFgGcrs]"
                  r"|%[#0\- +]?\d*(?:\.\d+)?[hlL]?[diouxXeEfFgGcrs]"
                  r"|\{[^{}]*\}"
                  r"|\"?\$\{?\w+\}?\"?)")
# Rule WF: a sleep of a known form inside the text of a program or of a
# stand-in script: a call in a language (time.sleep, Thread.sleep, usleep,
# nanosleep, sleep_for, from_secs) and the shell's `sleep N` at the start of
# a command, whatever spells N (PROGRAM_LENGTH).
PROGRAM_SLEEP = re.compile(
    r"\b(?:time\.sleep|time\.Sleep|Thread\.sleep|thread::sleep|nanosleep|usleep"
    r"|sleep_for|sleep)\s*\(|"
    r"\bfrom_secs\s*\(|"
    r"(?:^|;|&&|\|\||\||\bdo\b|\bthen\b|\bexec\b|\()[ \t]*sleep[ \t]+"
    + PROGRAM_LENGTH, re.M)
# Rule WF, the clocks: a program that times itself runs the same at every
# scale while the row's own wait stretches, so the moment it waits for and the
# moment the row looks are apart by the scale, and nothing shows it.  Each form
# is a spelling of a clock and not the English word:
#   Algol 68  `t0 := seconds`, `seconds - t0`, never the "seconds" of a message
#   C         clock(), gettimeofday(), clock_gettime(), and time() only as
#             time (NULL), time(0) or time(&t), never the "time (s)" of a
#             failure text
#   Java      currentTimeMillis(), nanoTime()
#   Rust      Instant::now()
#   Go        time.Now(), time.After(), time.Tick()
#   Python    time.time(), time.monotonic() in a program's own text
#   shell     date +%s, $SECONDS, timeout N, read -t
# `timeout` takes its length in any spelling of PROGRAM_LENGTH.  `read -t`
# needs none: the flag alone is a clock, with a length or without one.
PROGRAM_CLOCK = re.compile(
    r":=\s*seconds\b|\bseconds\s*-|"
    r"\bclock\s*\(|\bgettimeofday\s*\(|\bclock_gettime\s*\(|"
    r"\btime\s*\(\s*(?:NULL|0\s*\)|&)|"
    r"\bcurrentTimeMillis\b|\bnanoTime\b|\bInstant::now\b|"
    r"\btime\.(?:Now|After|Tick|time|monotonic)\b|"
    r"\bdate\s+\+%s|\$SECONDS\b|\btimeout[ \t]+" + PROGRAM_LENGTH + r"|"
    r"\bread\s+-t\b", re.M)
# Rule WF reads the text of a program or of a stand-in that the editor runs.
# These files hold none, each for its own reason:
#   program_gate.py       the gate owner writes every line it replaces a
#                         program's own sleep with
#   check_ci_tools.py     the CI tool checker's canaries for its foreign-cut
#                         rule, which is about the image's own cut program
#   test_engine_guard.py  the tool farm's row that refuses that same program
#   harness/skew.py       the skew run's planted rows, which no editor runs
PROGRAM_TEXT_EXEMPT = (
    os.path.join("tests", "program_gate.py"),
    os.path.join("tests", "check_ci_tools.py"),
    os.path.join("tests", "test_engine_guard.py"),
    os.path.join("tests", "harness", "skew.py"),
)
# The files that own a clock, an end or a duration: the two drivers.  A test
# file is never an owner; its own sites are counted in the allow file.
CLOCK_OWNERS = (os.path.join("tests", "gui_owner.py"), os.path.join("tests", "wpe_driver.py"))
# The allow file: the sites a sweep has not moved yet, counted per file and
# rule; a count may only fall.
ALLOW_FILE = os.path.join("tests", "test-waits.allow")
SCALE_VARIABLE = "XWPE_TEST_WAIT_SCALE"
SCALE_NAME = "WAIT_SCALE"
# Rule WP: the one file of the product that reads the scale (it stretches a
# wait for an adapter's answer), the one header every C test arms its bounds
# through, and that header's self-test, which starts its victim at a scale of
# its own.  A quoted name in any other C file is a second reader.
SCALE_READERS = ("we_dap_sync.c",
                 os.path.join("tests", "test_watchdog.h"),
                 os.path.join("tests", "test_watchdog.c"))
SCALE_LITERAL = '"%s"' % SCALE_VARIABLE
# Writing the name into a child's environment is not a read, as in rule WA.
SCALE_WRITE_CALL = re.compile(r"\b(?:setenv|unsetenv|putenv)\s*\(\s*$")
# A C comment is blanked and not cut out, so every line keeps its number.
C_COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
# The functions that stretch a time by the scale, or return the scale itself.
SCALING_CALLS = ("scaled", "wait_scale")
WAIT_SCREEN = "wait_screen"
# The owner's waits: each stretches the time it is given.
# {name: (parameters in call order, the ones that are the time)}.
OWNER_WAIT_TIMES = {
    WAIT_SCREEN: (["session", "needle", "tmo"], {"tmo"}),
    "wait_until": (["session", "ready", "tmo", "what"], {"tmo"}),
    "wait_deadline": (["tmo"], {"tmo"}),
    "wait_for": (["event_fn", "what", "timeout"], {"timeout"}),
    "holds_within": (["event_fn", "what", "timeout"], {"timeout"}),
    "wait_trace": (["session", "path", "needle", "tmo"], {"tmo"}),
    "wait_box_keys": (["session", "path", "line", "tmo"], {"tmo"}),
    "wait_question_keys": (["session", "tmo"], {"tmo"}),
    "trace_order": (["path", "first", "then", "tmo"], {"tmo"}),
    "ended_within": (["tmo"], {"tmo"}),
    "watch_for": (["session", "seconds", "look", "turn_s"], {"seconds"}),
    "read_for": (["seconds", "what"], {"seconds"}),
}
OWNER_WAITS = tuple(OWNER_WAIT_TIMES)
# A method of this name is the standard library's (Popen.wait(timeout=...),
# Event.wait), which takes real seconds, so a call of it is never followed as a
# helper even when a class of the tree has a method of the same name.
NOT_WAIT_HELPERS = ("wait",)
# wait_screen, _wait_screen and the "_text" copy of it; a name that merely
# starts with it (a wait for the screen to go quiet) is another wait.
WAIT_SCREEN_DEF = re.compile(r"^_?wait_screen(_text)?$")
# The names a row gives a wait of its own that is a copy of one of the owner's: `_seen_within`, `_traced_within`,
# `_pane_seen_within` and the like (rule WB).
WAIT_COPY_DEF = re.compile(r"^_?[a-z_]*(seen|traced)_within$")
TIMEOUT_NAME = "tmo"
SCALE_OWNER = os.path.join("tests", "gui_owner.py")
WAIT_OWNER = os.path.join("tests", "wpe_driver.py")
SELF_FILE = os.path.join("tests", "check_test_waits.py")
SKIPPED_FOLDERS = ("eval", ".venv", "__pycache__")

# One offence per rule and clean files, planted by the self-test.  The text
# is a string, so this file holds no offence itself.
CANARIES = {
    "read_get.py": ('import os\n'
                    'W = float(os.environ.get("XWPE_TEST_WAIT_SCALE", "1"))\n',
                    RULE_READ),
    "read_index.py": ('import os\n'
                      'W = os.environ["XWPE_TEST_WAIT_SCALE"]\n', RULE_READ),
    "read_getenv.py": ('import os\n'
                       'W = os.getenv("XWPE_TEST_WAIT_SCALE")\n', RULE_READ),
    "loop_def.py": ('def _wait_screen(s, needle, tmo=12):\n'
                    '    return True\n', RULE_LOOP),
    "loop_def_text.py": ('def wait_screen_text(s, needle):\n'
                         '    return True\n', RULE_LOOP),
    "loop_copy_within.py": ('def _seen_within(s, needle, timeout):\n'
                            '    return needle in s.display()\n', RULE_LOOP),
    "loop_copy_traced_within.py": ('def _traced_within(s, tmp_path, needle, timeout):\n'
                                   '    return needle in (tmp_path / "ai.trace").read_text()\n', RULE_LOOP),
    "loop_delegates_within.py": ('from wpe_driver import wait_screen, wait_trace\n'
                                 'def _seen_within(s, needle, timeout):\n'
                                 '    return wait_screen(s, needle, timeout)\n'
                                 'def _traced_within(s, tmp_path, needle, timeout):\n'
                                 '    return wait_trace(s, tmp_path / "ai.trace", needle, timeout)\n', None),
    "loop_deadline.py": ('import time\n'
                         'def f(tmo):\n'
                         '    end = time.time() + tmo\n', RULE_CLOCK),
    "loop_factor.py": ('import time\n'
                       'def f(tmo, W):\n'
                       '    end = time.time() + tmo * W\n', RULE_CLOCK),
    "loop_monotonic.py": ('import time\n'
                          'def f(seconds):\n'
                          '    deadline = time.monotonic() + seconds\n',
                          RULE_CLOCK),
    "loop_perf_counter.py": ('import time\n'
                             'def f(seconds):\n'
                             '    end = time.perf_counter() + seconds\n',
                             RULE_CLOCK),
    "loop_annotated.py": ('import time\n'
                          'def f(seconds):\n'
                          '    limit: float = seconds + time.time()\n',
                          RULE_CLOCK),
    "loop_returned.py": ('import time\n'
                         'def deadline_of(seconds):\n'
                         '    return time.monotonic() + seconds\n', RULE_CLOCK),
    "skip_row.py": ('import pytest\n'
                    'def test_a():\n'
                    '    pytest.skip("the editor refused")\n', RULE_SKIP),
    "skip_from.py": ('from pytest import skip as give_up\n'
                     'def test_a():\n'
                     '    give_up("a guess")\n', RULE_SKIP),
    "skip_alias.py": ('import pytest as pt\n'
                      'def test_a():\n'
                      '    pt.skip("a guess")\n', RULE_SKIP),
    "premise.py": ('import pytest\n'
                   'def skip_unless(holds, said):\n'
                   '    pytest.skip(said)\n', None),
    "skip_clean.py": ('import pytest\n'
                      'import premise\n'
                      '@pytest.mark.skip(reason="x")\n'
                      'def test_a():\n'
                      '    premise.skip_unless(False, "the editor said so")\n'
                      '    "pytest.skip(1) in a string"\n', None),
    "hold_sleep.py": ('import os, signal, time\n'
                      'def hold(w, seconds):\n'
                      '    os.kill(w.proc.pid, signal.SIGSTOP)\n'
                      '    time.sleep(seconds)\n', RULE_CLOCK),
    "hold_owner.py": ('import os, signal\n'
                      'import gui_owner\n'
                      'def hold(w, seconds):\n'
                      '    os.kill(w.proc.pid, signal.SIGSTOP)\n'
                      '    gui_owner.hold_for(seconds, "the editor stopped")\n',
                      None),
    "loop_clean_clock.py": ('import time\n'
                            'import gui_owner\n'
                            'from wpe_driver import WAIT_SCALE\n'
                            'def f(seconds, folder):\n'
                            '    later = time.time() + 3600\n'
                            '    deadline = time.monotonic() + gui_owner.scaled(seconds)\n'
                            '    end = time.monotonic() + seconds * WAIT_SCALE\n'
                            '    took = time.monotonic() - deadline\n',
                            RULE_CLOCK),
    "double_name.py": ('from wpe_driver import wait_screen, WAIT_SCALE\n'
                       'wait_screen(s, "x", 8 * WAIT_SCALE)\n', RULE_DOUBLE),
    "double_scaled.py": ('import gui_owner\n'
                         'wait_screen(s, "x", tmo=gui_owner.scaled(8))\n',
                         RULE_DOUBLE),
    "double_bare.py": ('wait_screen(s, "x", tmo=scaled(8))\n', RULE_DOUBLE),
    "double_constant.py": ('LIMIT_S = 10 * WAIT_SCALE\n'
                           'wait_screen(s, "x", LIMIT_S)\n', RULE_DOUBLE),
    "double_chained.py": ('A_S = 2 * WAIT_SCALE\n'
                          'B_S = A_S + 1\n'
                          'wait_until(s, ready, B_S)\n', RULE_DOUBLE),
    "double_wait_scale.py": ('import gui_owner\n'
                             'wait_screen(s, "x", 4 * gui_owner.wait_scale())\n',
                             RULE_DOUBLE),
    "double_wait_scale_bare.py": ('from gui_owner import wait_scale\n'
                                  'wait_until(s, ready, 4 * wait_scale())\n',
                                  RULE_DOUBLE),
    "double_alias_name.py": ('from wpe_driver import WAIT_SCALE as WS\n'
                             'wait_screen(s, "x", 4 * WS)\n', RULE_DOUBLE),
    "double_alias_scaled.py": ('from gui_owner import scaled as sc\n'
                               'wait_screen(s, "x", sc(4))\n', RULE_DOUBLE),
    "double_alias_wait_scale.py": ('from gui_owner import wait_scale as ws\n'
                                   'LIMIT_S = 3 * ws()\n'
                                   'wait_screen(s, "x", LIMIT_S)\n', RULE_DOUBLE),
    "double_deadline.py": ('A_S = scaled(2)\n'
                           'end = wait_deadline(A_S)\n', RULE_DOUBLE),
    # The other owner waits, the way each takes its time.
    "double_wait_for.py": ('LIMIT_S = 10 * WAIT_SCALE\n'
                           'wait_for(event, "x", LIMIT_S)\n', RULE_DOUBLE),
    "double_holds_within.py": ('from gui_owner import holds_within, scaled\n'
                               'holds_within(event, "x", timeout=scaled(10))\n',
                               RULE_DOUBLE),
    "double_wait_trace.py": ('wait_trace(s, path, "x", tmo=3 * WAIT_SCALE)\n',
                             RULE_DOUBLE),
    "double_wait_box_keys.py": ('B_S = 2 * WAIT_SCALE\n'
                                'wait_box_keys(s, path, line, B_S)\n', RULE_DOUBLE),
    "double_trace_order.py": ('trace_order(path, "a", "b", 5 * WAIT_SCALE)\n',
                              RULE_DOUBLE),
    "double_ended_within.py": ('s.ended_within(6 * WAIT_SCALE)\n', RULE_DOUBLE),
    # A helper that hands its parameter to an owner wait: the call of the
    # helper is named, also through a helper of a helper.
    "double_helper.py": ('G_S = 10 * WAIT_SCALE\n'
                         'def gone_canary(pid, limit):\n'
                         '    return holds_within(lambda: pid, "x", limit)\n'
                         'def gone_canary_twice(pid, limit):\n'
                         '    return gone_canary(pid, limit)\n'
                         'def row():\n'
                         '    gone_canary_twice(1, G_S)\n', RULE_DOUBLE),
    # A helper another file of the tree defines.
    "double_helper_defs.py": ('def far_canary(pid, limit):\n'
                              '    return holds_within(lambda: pid, "x", limit)\n',
                              None),
    "double_helper_use.py": ('from double_helper_defs import far_canary\n'
                             'FAR_S = 5 * WAIT_SCALE\n'
                             'far_canary(1, FAR_S)\n', RULE_DOUBLE),
    # A method that multiplies its time by the scale itself (the session's
    # _drain): a stretched time handed to it is stretched twice, also in a file
    # that defines a plain function of the same name.
    "double_method_defs.py": ('class Sess:\n'
                              '    def _drain_canary(self, timeout):\n'
                              '        self.read(timeout * WAIT_SCALE)\n', None),
    "double_method_own_def.py": ('def _drain_canary(fd, stream, timeout):\n'
                                 '    return timeout\n'
                                 'def row(w):\n'
                                 '    w._drain_canary(2 * WAIT_SCALE)\n',
                                 RULE_DOUBLE),
    # Two classes with a method of one name, one that stretches and one that
    # does not: a receiver the file does not name is named as ambiguous (WH); a
    # receiver it names decides, and a method that does not stretch is clean.
    "ambig_defs_scaling.py": ('class Quick:\n'
                              '    def _pace_canary(self, t):\n'
                              '        return scaled(t)\n'
                              '    def run(self, timeout):\n'
                              '        return scaled(timeout)\n', None),
    "ambig_defs_plain.py": ('class Fake:\n'
                            '    def _pace_canary(self, t):\n'
                            '        return t\n'
                            '    def run(self, timeout):\n'
                            '        return timeout\n', None),
    # A function imported from a file is read as that file defines it, not as
    # the merge of the functions of one name across the tree.
    "import_defs_plain.py": ('def sess_canary(x, more=None):\n'
                             '    return x\n', None),
    "import_defs_scaling.py": ('def sess_canary(x, more=None):\n'
                               '    return scaled(more)\n', None),
    "import_use_plain.py": ('from import_defs_plain import sess_canary\n'
                            'def row():\n'
                            '    sess_canary(1, more=3 * WAIT_SCALE)\n', None),
    "import_use_scaling.py": ('from import_defs_scaling import sess_canary\n'
                              'def row():\n'
                              '    sess_canary(1, more=3 * WAIT_SCALE)\n',
                              RULE_DOUBLE),
    # A module of the standard library is no receiver of a method of the tree.
    "ambig_stdlib_module.py": ('import subprocess\n'
                               'def row():\n'
                               '    subprocess.run(["x"], timeout=2 * WAIT_SCALE)\n',
                               None),
    "ambig_unknown.py": ('def row(x):\n'
                         '    x._pace_canary(2 * WAIT_SCALE)\n', RULE_AMBIGUOUS),
    "ambig_named_fake.py": ('def row():\n'
                            '    x = Fake()\n'
                            '    x._pace_canary(2 * WAIT_SCALE)\n', None),
    "ambig_named_quick.py": ('def row():\n'
                             '    x = Quick()\n'
                             '    x._pace_canary(2 * WAIT_SCALE)\n', RULE_DOUBLE),
    # A constant another file of the tree defines as stretched.
    "double_const_defs.py": ('CROSS_S = 10 * WAIT_SCALE\n', None),
    "double_const_use.py": ('from double_const_defs import CROSS_S\n'
                            'wait_for(event, "x", CROSS_S)\n', RULE_DOUBLE),
    # Clean: a stretched time handed to a helper that does not pass it to a
    # wait, a method named wait (the standard library's takes real seconds),
    # and unstretched seconds handed to the owner and to a helper.
    "clean_stretched_helper.py": ('S_S = 3 * WAIT_SCALE\n'
                                  'def plain_canary(pid, limit):\n'
                                  '    return limit + pid\n'
                                  'plain_canary(1, S_S)\n', None),
    "clean_popen_wait.py": ('class Gate:\n'
                            '    def wait(self, timeout):\n'
                            '        return wait_for(f, "x", timeout)\n'
                            'def row(proc):\n'
                            '    proc.wait(timeout=2 * WAIT_SCALE)\n', None),
    "clean_unstretched.py": ('def unit_canary(pid, limit):\n'
                             '    return holds_within(f, "x", limit)\n'
                             'unit_canary(1, 10)\n'
                             'wait_for(f, "x", 5)\n', None),
    # Clean: a helper of the file's own that waits on a clock of its own is
    # no helper, whatever a helper of the same name in another file does.
    "clean_own_loop_defs.py": ('def shared_canary(s, limit):\n'
                               '    return holds_within(f, "x", limit)\n', None),
    "clean_own_loop_use.py": ('LIM_S = 8 * WAIT_SCALE\n'
                              'def shared_canary(s, limit):\n'
                              '    return limit > 0\n'
                              'shared_canary(s, LIM_S)\n', None),
    "clock_alias.py": ('from time import monotonic as m\n'
                       'x = m()\n', RULE_CLOCK),
    "clock_module_alias.py": ('import time as t\n'
                              't.sleep(1)\n', RULE_CLOCK),
    "clock_getattr.py": ('import time\n'
                         'getattr(time, "sleep")(1)\n', RULE_CLOCK),
    "clock_subtraction.py": ('import time\n'
                             'def f(start):\n'
                             '    return time.monotonic() - start\n', RULE_CLOCK),
    "clock_select.py": ('import select\n'
                        'select.select([], [], [], 1)\n', RULE_CLOCK),
    "end_alive.py": ('def t(s):\n'
                     '    assert not s.alive()\n', RULE_END),
    "end_poll.py": ('def t(s):\n'
                    '    assert s.proc.poll() is not None\n', RULE_END),
    "end_exit_code.py": ('def t(s):\n'
                         '    assert s.exit_code() == 0\n', RULE_END),
    "clock_select_alias.py": ('import select as sl\n'
                              'sl.select([], [], [], 5)\n', RULE_CLOCK),
    "clock_select_from.py": ('from select import select as pick\n'
                             'pick([], [], [], 5)\n', RULE_CLOCK),
    "clock_import_by_name.py": ('__import__("time").sleep(1)\n', RULE_CLOCK),
    "clock_star_import.py": ('from time import *\n'
                             'sleep(1)\n', RULE_CLOCK),
    # A test file is never an owner of a clock.
    "test_wait_owner.py": ('import time\n'
                           'time.sleep(1)\n', RULE_CLOCK),
    "end_returncode.py": ('def t(s):\n'
                          '    assert s.proc.returncode is not None\n', RULE_END),
    "end_named.py": ('def t(s):\n'
                     '    ended = not s.alive()\n'
                     '    assert ended\n', RULE_END),
    "end_named_poll.py": ('def t(s):\n'
                          '    gone = s.proc.poll() is not None\n'
                          '    assert gone\n', RULE_END),
    "duration_literal.py": ('ENV = {"XWPE_AI_MOCK_DELAY_MS": "5000"}\n', RULE_DURATION),
    "duration_notice_env.py": ('ENV = {"XWPE_AI_STALL_NOTICE": "2"}\n', RULE_DURATION),
    "duration_notice_option.py": ('RC = ["AIStallNotice : 2"]\n', RULE_DURATION),
    "duration_xwperc_lines.py": ('RC = "Keys : borland\\nAIToolTimeout : 2\\n"\n', RULE_DURATION),
    "duration_option_tight.py": ('LINE = "AIToolTimeout: 2\\n"\n', RULE_DURATION),
    "duration_joined.py": ('NAME = "XWPE_AI_MOCK" + "_DELAY_MS"\n', RULE_DURATION),
    "duration_keyword.py": ('import os\n'
                            'os.environ.update(XWPE_AI_MOCK_DELAY_MS="5000")\n', RULE_DURATION),
    "duration_option.py": ('LINE = "AIToolTimeout : 2\\n"\n', RULE_DURATION),
    "duration_fstring.py": ('kind = "AI"\n'
                            'name = f"XWPE_{kind}_TIMEOUT"\n', RULE_DURATION),
    "duration_concat.py": ('kind = "AI"\n'
                           'name = "XWPE_" + kind + "_MS"\n', RULE_DURATION),
    # Rule WM: a count or a lower bound derived from the row's own clock
    # against the product's pace, limit or grace, in every spelling of it.
    "derived_two_reads.py": ('import time\n'
                             'def row():\n'
                             '    began = time.monotonic()\n'
                             '    ended = time.monotonic()\n'
                             '    expected = (ended - began - REPEAT_DELAY_S) / REPEAT_PACE_S\n',
                             RULE_DERIVED),
    "derived_inline_clock.py": ('import time\n'
                                'def row(began):\n'
                                '    expected = (time.monotonic() - began - REPEAT_DELAY_S) / REPEAT_PACE_S\n',
                                RULE_DERIVED),
    "derived_inline_assert.py": ('import time\n'
                                 'def row(t0):\n'
                                 '    assert time.time() - t0 >= TOOL_TIMEOUT_S\n', RULE_DERIVED),
    "derived_chained.py": ('import time\n'
                           'def row(t0):\n'
                           '    elapsed = time.time() - t0\n'
                           '    assert TOOL_TIMEOUT_S <= elapsed < 99\n', RULE_DERIVED),
    "derived_not_less.py": ('import time\n'
                            'def row(t0):\n'
                            '    elapsed = time.time() - t0\n'
                            '    assert not elapsed < TOOL_TIMEOUT_S\n', RULE_DERIVED),
    "derived_int_wrap.py": ('import time\n'
                            'def row(began):\n'
                            '    held = time.monotonic() - began\n'
                            '    steps = int(held // REPEAT_PACE_S)\n', RULE_DERIVED),
    "derived_annotated.py": ('import time\n'
                             'def row(began):\n'
                             '    held: float = time.monotonic() - began\n'
                             '    steps = held / REPEAT_PACE_S\n', RULE_DERIVED),
    "derived_augmented.py": ('import time\n'
                             'def row(began):\n'
                             '    held = 0.0\n'
                             '    held += time.monotonic() - began\n'
                             '    steps = held / REPEAT_PACE_S\n', RULE_DERIVED),
    "derived_unpacked.py": ('import time\n'
                            'def row(began):\n'
                            '    held, other = time.monotonic() - began, 1\n'
                            '    steps = held / REPEAT_PACE_S\n', RULE_DERIVED),
    "derived_lowercase_limit.py": ('import time\n'
                                   'def row(t0):\n'
                                   '    limit = TOOL_TIMEOUT_S + CHILD_GRACE_S\n'
                                   '    elapsed = time.time() - t0\n'
                                   '    assert elapsed >= limit - 0.5\n', RULE_DERIVED),
    "derived_lowercase_pace.py": ('import time\n'
                                  'def row(began):\n'
                                  '    pace = REPEAT_PACE_S\n'
                                  '    held = time.monotonic() - began\n'
                                  '    expected = held / pace\n', RULE_DERIVED),
    "derived_module_level.py": ('import time\n'
                                'began = time.monotonic()\n'
                                'held = time.monotonic() - began\n'
                                'steps = held / REPEAT_PACE_S\n', RULE_DERIVED),
    "derived_expected.py": ('import time\n'
                            'def row():\n'
                            '    began = time.monotonic()\n'
                            '    held = time.monotonic() - began\n'
                            '    expected = (held - REPEAT_DELAY_S) / REPEAT_PACE_S\n', RULE_DERIVED),
    "derived_lower_bound.py": ('import time\n'
                               'def row():\n'
                               '    t0 = time.time()\n'
                               '    elapsed = time.time() - t0\n'
                               '    assert elapsed >= TOOL_TIMEOUT_S + CHILD_GRACE_S - 0.5\n',
                               RULE_DERIVED),
    "derived_bound_on_the_left.py": ('import time\n'
                                     'def row():\n'
                                     '    t0 = time.time()\n'
                                     '    spent = time.time() - t0\n'
                                     '    assert KILL_BOUND_S <= spent\n', RULE_DERIVED),
    "clean_editor_span.py": ('def row(trace):\n'
                             '    held_ms = release - press\n'
                             '    expected = (held_ms - DELAY_MS) / PACE_MS\n', None),
    "program_percent.py": ('PROG = "while True:\\n    time.sleep(%d)\\n" % 2\n', RULE_PROGRAM),
    "program_fstring.py": ('n = 2\n'
                           'PROG = f"  Thread.sleep({n});"\n', RULE_PROGRAM),
    "program_rust.py": ('PROG = "std::thread::sleep(std::time::Duration::from_secs(8));"\n',
                        RULE_PROGRAM),
    "program_sleeping_call.py": ('import program_gate\n'
                                 'PROG = program_gate.sleeping_program(\n'
                                 '    "while True:\\n    time.sleep(2)\\n", "the interrupt lands in it")\n',
                                 None),
    "program_sleeping_name.py": ('import program_gate\n'
                                 'PROG = (\n'
                                 '    "#include <unistd.h>\\n"\n'
                                 '    "int main(void) { sleep(3); }\\n"\n'
                                 ')\n'
                                 'PROG = program_gate.sleeping_program(PROG, "a Pause interrupts the sleep")\n',
                                 None),
    "program_sleeping_other.py": ('import program_gate\n'
                                  'ONE = "sleep 1\\n"\n'
                                  'ONE = program_gate.sleeping_program(ONE, "why")\n'
                                  'TWO = "while :; do sleep 5; done\\n"\n',
                                  RULE_PROGRAM),
    "program_shell.py": ('SCRIPT = "#!/bin/sh\\necho up\\nsleep 30\\n"\n', RULE_PROGRAM),
    "program_shell_chained.py": ('SCRIPT = "trap : TERM; while :; do sleep $N; done"\n',
                                 RULE_PROGRAM),
    "program_shell_exec.py": ('SCRIPT = "#!/bin/sh\\nexec sleep 20\\n"\n', RULE_PROGRAM),
    "program_nanosleep.py": ('PROG = "struct timespec t = {1, 0}; nanosleep(&t, 0);"\n',
                             RULE_PROGRAM),
    "program_sleep_for.py": ('PROG = "std::this_thread::sleep_for(std::chrono::seconds(8));"\n',
                             RULE_PROGRAM),
    # One canary per clock a program text may not read (PROGRAM_CLOCK).
    "program_a68_seconds.py": ('PROG = "REAL t0 := seconds;\\n"\n'
                               'LOOP = "WHILE seconds - t0 < 9.0 DO SKIP OD\\n"\n',
                               RULE_PROGRAM),
    "program_c_clock.py": ('PROG = "double c = (double)clock() / CLOCKS_PER_SEC;"\n',
                           RULE_PROGRAM),
    "program_c_time.py": ('PROG = "unsigned long t = time(NULL);"\n', RULE_PROGRAM),
    "program_c_time_ref.py": ('PROG = "time(&t);"\n', RULE_PROGRAM),
    "program_c_gettimeofday.py": ('PROG = "gettimeofday(&tv, 0);"\n', RULE_PROGRAM),
    "program_c_clock_gettime.py": ('PROG = "clock_gettime(CLOCK_MONOTONIC, &ts);"\n',
                                   RULE_PROGRAM),
    "program_java_millis.py": ('PROG = "long t = System.currentTimeMillis();"\n',
                               RULE_PROGRAM),
    "program_java_nanos.py": ('PROG = "long t = System.nanoTime();"\n', RULE_PROGRAM),
    "program_rust_instant.py": ('PROG = "let start = Instant::now();"\n', RULE_PROGRAM),
    "program_go_now.py": ('PROG = "start := time.Now()"\n', RULE_PROGRAM),
    "program_go_after.py": ('PROG = "<-time.After(2 * time.Second)"\n', RULE_PROGRAM),
    "program_go_tick.py": ('PROG = "tick := time.Tick(100 * time.Millisecond)"\n',
                           RULE_PROGRAM),
    "program_python_time.py": ('PROG = "import time\\nprint(time.time())\\n"\n',
                               RULE_PROGRAM),
    "program_python_monotonic.py": ('PROG = "end = time.monotonic() + 5\\n"\n',
                                    RULE_PROGRAM),
    "program_shell_date.py": ('SCRIPT = "#!/bin/sh\\nstart=$(date +%s)\\n"\n',
                              RULE_PROGRAM),
    "program_shell_seconds.py": ('SCRIPT = "#!/bin/sh\\nSECONDS=0\\n"\n'
                                 'WAIT = "while [ $SECONDS -lt 30 ]; do :; done\\n"\n',
                                 RULE_PROGRAM),
    "program_shell_timeout.py": ('SCRIPT = "#!/bin/sh\\ntimeout 30 ./prog\\n"\n',
                                 RULE_PROGRAM),
    "program_shell_read.py": ('SCRIPT = "#!/bin/sh\\nread -t 5 line\\n"\n',
                              RULE_PROGRAM),
    # The lengths a program's text does not spell out: a field of the
    # formatting it goes through, a brace field, a variable of the shell.
    "program_shell_percent_d.py": ('SCRIPT = "#!/bin/sh\\nsleep %d\\n" % 3\n',
                                   RULE_PROGRAM),
    "program_shell_percent_named.py": (
        'SCRIPT = "#!/bin/sh\\nsleep %(lives)d\\n" % {"lives": 20}\n',
        RULE_PROGRAM),
    "program_shell_percent_string.py": (
        'SCRIPT = "#!/bin/sh\\nsleep %(wait)s\\n" % {"wait": "20"}\n',
        RULE_PROGRAM),
    "program_shell_brace.py": ('SCRIPT = "#!/bin/sh\\nsleep {}\\n".format(20)\n',
                               RULE_PROGRAM),
    "program_shell_brace_named.py": (
        'SCRIPT = "#!/bin/sh\\nsleep {lives}\\n".format(lives=20)\n',
        RULE_PROGRAM),
    "program_shell_variable.py": ('SCRIPT = "#!/bin/sh\\nsleep $X\\n"\n',
                                  RULE_PROGRAM),
    "program_shell_variable_braced.py": (
        'SCRIPT = "#!/bin/sh\\nsleep ${X}\\n"\n', RULE_PROGRAM),
    "program_shell_variable_quoted.py": (
        'SCRIPT = \'#!/bin/sh\\nsleep "${X}"\\n\'\n', RULE_PROGRAM),
    "program_shell_timeout_variable.py": (
        'SCRIPT = "#!/bin/sh\\ntimeout $X ./prog\\n"\n', RULE_PROGRAM),
    "program_shell_timeout_percent.py": (
        'SCRIPT = "#!/bin/sh\\ntimeout %(wait)d ./prog\\n" % {"wait": 3}\n',
        RULE_PROGRAM),
    "program_shell_timeout_brace.py": (
        'SCRIPT = "#!/bin/sh\\ntimeout {} ./prog\\n".format(3)\n', RULE_PROGRAM),
    # `read -t` is a clock with a length or without one: the widening above
    # may not lose either spelling.
    "program_shell_read_variable.py": (
        'SCRIPT = "#!/bin/sh\\nread -t $X line\\n"\n', RULE_PROGRAM),
    "program_shell_read_bare.py": ('SCRIPT = "#!/bin/sh\\nread -t line\\n"\n',
                                   RULE_PROGRAM),
    # A language's own sleep call is a sleep whatever fills its argument.
    "program_python_percent_d.py": ('PROG = "time.sleep(%d)" % 3\n', RULE_PROGRAM),
    "program_python_brace.py": ('PROG = "time.sleep({})".format(3)\n', RULE_PROGRAM),
    "program_python_brace_named.py": (
        'PROG = "time.sleep({wait})".format(wait=3)\n', RULE_PROGRAM),
    # The negative side of the widening: a sleep in the row's own code is the
    # row's clock, so this file is named for WS and must not be named for WF.
    "row_code_sleep.py": ('import time\n'
                          'def f():\n'
                          '    time.sleep(1)\n', RULE_CLOCK),
    "clean_still_running.py": ('def t(s):\n'
                               '    assert s.alive()\n'
                               '    assert s.proc.poll() is None\n'
                               '    assert s.proc.returncode is None\n', None),
    "clean_prose.py": ('MSG = "the row should sleep for a while, then go on"\n'
                       'OPT = "AIToolTimeoutNote : none"\n', None),
    # The narrowed spellings: English prose and a duration's type name are not
    # a clock a program reads.
    "clean_prose_seconds.py": ('MSG = "the waiting line should count the seconds:"\n'
                               'DIFF = "the seconds did not advance: %s -> %s"\n', None),
    "clean_chrono_seconds.py": ('PROG = "auto span = std::chrono::seconds(8);"\n', None),
    "clean_prose_time.py": ('MSG = "the menu is drawn whole after the stop time (missing)"\n'
                            'UNIT = "time (s) since the start"\n'
                            'NOTE = "the adapter answers after a timeout of 5 s"\n', None),
    "clean_shell_no_clock.py": ('SCRIPT = "#!/bin/sh\\necho up\\nread line\\n"\n', None),
    "clean_api.py": ('from gui_owner import product_duration, product_option_line\n'
                     'v = product_duration("XWPE_AI_MOCK_DELAY_MS", 5000)\n'
                     'e = {"XWPE_UI_TRACE": "t", **product_env("XWPE_AI_MOCK_DELAY_MS", 5000)}\n'
                     'o = product_option_line("AIToolTimeout", 2)\n'
                     'n = product_env("XWPE_AI_STALL_NOTICE", 2)\n'
                     'l = product_option_line("AIStallNotice", 2)\n'
                     's = product_option_seconds("AIToolTimeout", 2)\n'
                     '"""a docstring that says time.sleep(1) and XWPE_AI_TIMEOUT"""\n',
                     None),
    "clean.py": ('"""XWPE_TEST_WAIT_SCALE and _wait_screen in a docstring."""\n'
                 'import os, time\n'
                 '# time.time() + tmo in a comment\n'
                 'env = {"XWPE_TEST_WAIT_SCALE": "3"}\n'
                 'os.environ["XWPE_TEST_WAIT_SCALE"] = "3"\n'
                 'def f(s, tmo, delay_ms):\n'
                 '    end = wait_deadline(tmo)\n'
                 '    stop = 5\n'
                 '    mock = 5000 * WAIT_SCALE\n'
                 '    return wait_screen(s, "x", 10)\n'
                 'MOCK_MS = int(5000 * WAIT_SCALE)\n'
                 'PLAIN_S = 12\n'
                 'wait_screen(s, "x", PLAIN_S)\n', None),
}

# Rule WS, R-a to R-c: delay helpers.  Each file is planted below tests/ and
# the self-test wants exactly the lines named (a clock of the file's own and a
# call of a delay helper), so a call that must not be named is in the list by
# its absence.
HELPER_CANARIES = {
    # A helper file: nap is a delay, wait_flag is a wait (its loop tests flag).
    "helper_wrapper.py": ('import time\n'
                          'def nap(s):\n'
                          '    time.sleep(s)\n'
                          'def wait_flag(flag):\n'
                          '    while not flag():\n'
                          '        time.sleep(0.1)\n', [3, 6]),
    "uses_helper.py": ('from helper_wrapper import nap, wait_flag\n'
                       'def t(f):\n'
                       '    nap(1)\n'
                       '    wait_flag(f)\n', [3]),
    "uses_helper_module.py": ('import helper_wrapper as hw\n'
                              'def t():\n'
                              '    hw.nap(1)\n', [3]),
    # The shape of the suites' conftest: a name bound to the clock (R-a), a
    # function that calls it (R-b), a row that imports that (R-c).
    os.path.join("x11", "conftest.py"): ('import time\n'
                                         '_real_sleep = time.sleep\n'
                                         'def _sleep(seconds):\n'
                                         '    _real_sleep(seconds * 2)\n', [2, 4]),
    os.path.join("x11", "test_uses_conftest.py"): ('from conftest import _sleep\n'
                                                   'def t():\n'
                                                   '    _sleep(1)\n', [3]),
    "shape_bound_name.py": ('import time\n'
                            'snooze = time.sleep\n'
                            'def f():\n'
                            '    snooze(1)\n', [2, 4]),
    # Delays: a constant test, a counter, a clock test, a clock-only exit.
    "shape_while_true.py": ('import time\n'
                            'def spin(n):\n'
                            '    while True:\n'
                            '        time.sleep(n)\n'
                            'def t():\n'
                            '    spin(1)\n', [4, 6]),
    "shape_for_range.py": ('import time\n'
                           'def spin():\n'
                           '    for _ in range(3):\n'
                           '        time.sleep(1)\n'
                           'def t():\n'
                           '    spin()\n', [4, 6]),
    "shape_counter_loop.py": ('import time\n'
                              'def spin():\n'
                              '    n = 0\n'
                              '    while n < 3:\n'
                              '        n += 1\n'
                              '        time.sleep(1)\n'
                              'def t():\n'
                              '    spin()\n', [6, 8]),
    "shape_clock_loop.py": ('import time\n'
                            'def spin(end):\n'
                            '    while time.time() < end:\n'
                            '        time.sleep(0.1)\n'
                            'def t():\n'
                            '    spin(5)\n', [3, 4, 6]),
    "shape_clock_exit.py": ('import time\n'
                            'def spin(end):\n'
                            '    while True:\n'
                            '        if time.time() > end:\n'
                            '            raise TimeoutError\n'
                            '        time.sleep(0.1)\n'
                            'def t():\n'
                            '    spin(5)\n', [4, 6, 8]),
    "shape_try_delay.py": ('import time\n'
                           'def spin():\n'
                           '    for _ in range(3):\n'
                           '        try:\n'
                           '            time.sleep(1)\n'
                           '            break\n'
                           '        except OSError:\n'
                           '            pass\n'
                           'def t():\n'
                           '    spin()\n', [5, 10]),
    "shape_chain.py": ('import time\n'
                       'def a():\n'
                       '    time.sleep(1)\n'
                       'def b():\n'
                       '    a()\n'
                       'def t():\n'
                       '    b()\n', [3, 5, 7]),
    # Waits: the loop leaves on a predicate, and its call is not named.
    "shape_wait_exit.py": ('import time\n'
                           'def poll(pred):\n'
                           '    while True:\n'
                           '        if pred():\n'
                           '            return True\n'
                           '        time.sleep(0.1)\n'
                           'def t(f):\n'
                           '    poll(f)\n', [6]),
    "shape_wait_test.py": ('import time\n'
                           'def poll(pred):\n'
                           '    while not pred():\n'
                           '        time.sleep(0.1)\n'
                           'def t(f):\n'
                           '    poll(f)\n', [4]),
    "shape_wait_break.py": ('import time\n'
                            'def poll(pred):\n'
                            '    for _ in range(40):\n'
                            '        if pred():\n'
                            '            break\n'
                            '        time.sleep(0.1)\n'
                            'def t(f):\n'
                            '    poll(f)\n', [6]),
    "shape_wait_and_clock.py": ('import time\n'
                                'def poll(flag, end):\n'
                                '    while time.time() < end and not flag():\n'
                                '        time.sleep(0.1)\n'
                                'def t(f):\n'
                                '    poll(f, 3)\n', [3, 4]),
    # A select on no descriptor is a sleep, on a descriptor it is a wait.
    "shape_select_sleep.py": ('import select\n'
                              'def nap():\n'
                              '    select.select([], [], [], 1)\n'
                              'def t():\n'
                              '    nap()\n', [3, 5]),
    "shape_select_wait.py": ('import select\n'
                             'def wait_fd(fd):\n'
                             '    select.select([fd], [], [], 1)\n'
                             'def t(fd):\n'
                             '    wait_fd(fd)\n', [3]),
    # A method is not reached: a session's focus() is the next sweep's.
    "shape_method.py": ('import time\n'
                        'class S:\n'
                        '    def focus(self):\n'
                        '        time.sleep(1)\n'
                        'def t(s):\n'
                        '    s.focus()\n', [4]),
}

# Rule WP: a reader of the scale that is not one of SCALE_READERS, and the
# clean side of the rule (the two owners, a write into a child's environment,
# a comment, a failure message).  Planted by the self-test in a scratch tree.
SCALE_CANARIES = {
    "we_x.c": ('#include <stdlib.h>\n'
               'static double f(void)\n'
               '{\n'
               '\treturn atof(getenv("XWPE_TEST_WAIT_SCALE"));\n'
               '}\n',
               RULE_PRODUCT),
    "we_x_env.h": ('#define OTHER_SCALE_ENV "XWPE_TEST_WAIT_SCALE"\n', RULE_PRODUCT),
    os.path.join("tests", "test_x.c"):
        ('const char *e = getenv("XWPE_TEST_WAIT_SCALE");\n', RULE_PRODUCT),
    # The product's one reader, as the #define it reads through.
    "we_dap_sync.c": ('#define SYNC_SCALE_ENV "XWPE_TEST_WAIT_SCALE"\n', None),
    # The C tests' one reader, and its self-test, which is exempt by name.
    os.path.join("tests", "test_watchdog.h"):
        ('static inline double test_wait_scale(void)\n'
         '{\n\tconst char *e = getenv("XWPE_TEST_WAIT_SCALE");\n\treturn 1.0;\n}\n',
         None),
    os.path.join("tests", "test_watchdog.c"):
        ('\tconst char *e = getenv("XWPE_TEST_WAIT_SCALE");\n', None),
    # A write into a child's environment is not a read.
    os.path.join("tests", "test_y.c"):
        ('setenv("XWPE_TEST_WAIT_SCALE", scale, 1);\n'
         'unsetenv("XWPE_TEST_WAIT_SCALE");\n', None),
    # A comment is blanked before the scan, and a failure message that carries
    # the name is not the quoted name.
    "we_y.c": ('/* getenv("XWPE_TEST_WAIT_SCALE") belongs to we_dap_sync.c */\n'
               '// getenv("XWPE_TEST_WAIT_SCALE") in a line comment too\n'
               'static const char m[] = "XWPE_TEST_WAIT_SCALE=3 did not finish";\n',
               None),
}

# Rule WR: a clock sleep inside a wait loop, in any scope that holds
# statements.  Planted below tests/; the self-test wants WR named for the
# first group (a WS site too, which is allowed) and not named for the second,
# which is WS's alone or clean.
WAIT_READ_CANARIES = {
    "wr_while.py": ('import time\n'
                    'def f(end, needle, read):\n'
                    '    while time.time() < end:\n'
                    '        if needle in read():\n'
                    '            return True\n'
                    '        time.sleep(0.2)\n', RULE_WAIT_READS),
    "wr_alias.py": ('from time import sleep as nap\n'
                    'def f(done):\n'
                    '    while not done():\n'
                    '        nap(0.2)\n', RULE_WAIT_READS),
    "wr_for.py": ('import time\n'
                  'def f(done):\n'
                  '    for _ in range(50):\n'
                  '        if done():\n'
                  '            break\n'
                  '        time.sleep(0.1)\n', RULE_WAIT_READS),
    "wr_select.py": ('import select\n'
                     'def f(done):\n'
                     '    while not done():\n'
                     '        select.select([], [], [], 0.1)\n', RULE_WAIT_READS),
    "wr_method.py": ('import time\n'
                     'class C:\n'
                     '    def f(self, done):\n'
                     '        while not done():\n'
                     '            time.sleep(0.1)\n', RULE_WAIT_READS),
    "wr_nested.py": ('import time\n'
                     'def outer():\n'
                     '    def inner(done):\n'
                     '        while not done():\n'
                     '            time.sleep(0.1)\n'
                     '    return inner\n', RULE_WAIT_READS),
    "wr_module.py": ('import time\n'
                     'while not done():\n'
                     '    time.sleep(0.1)\n', RULE_WAIT_READS),
    "wr_class_body.py": ('import time\n'
                         'class C:\n'
                         '    while not done():\n'
                         '        time.sleep(0.1)\n', RULE_WAIT_READS),
    # Not WR: a sleep outside any loop, and a delay loop with no exit on a
    # state, are WS's alone; a wait the owner makes is neither.
    "nowr_plain.py": ('import time\n'
                      'def f():\n'
                      '    time.sleep(1)\n', RULE_CLOCK),
    "nowr_delay.py": ('import time\n'
                      'def f():\n'
                      '    for _ in range(3):\n'
                      '        time.sleep(1)\n', RULE_CLOCK),
    "nowr_owner.py": ('from wpe_driver import wait_until\n'
                      'def f(s, needle, read):\n'
                      '    return wait_until(s, lambda: needle in read(), 12)\n',
                      None),
}


# Rule WK: a wait on an open line, then a key, with no settle wait between.
# The first group is named for WK; the second is clean.
BOX_KEY_CANARIES = {
    "wk_review.py": ('def f(s, trace):\n'
                     '    wait_trace(s, trace, "changeset n=", 60)\n'
                     '    s.key("r")\n', RULE_BOX_KEYS),
    "wk_box.py": ('def f(s, trace):\n'
                  '    assert wait_trace(s, trace, "box diff-box open", 30)\n'
                  '    s.burst("n")\n', RULE_BOX_KEYS),
    "wk_name.py": ('BOX_OPEN = "box review-hook-apply open"\n'
                   'def f(s, trace):\n'
                   '    wait_until(s, lambda: BOX_OPEN in text(trace), 60)\n'
                   '    s.key("a")\n', RULE_BOX_KEYS),
    "wk_opened.py": ('REVIEW_OPENED = ("changeset n=", "changeset empty")\n'
                     'def f(s, trace):\n'
                     '    wait_until(s, lambda: any(t in text(trace)\n'
                     '                              for t in REVIEW_OPENED), 60)\n'
                     '    s.key("a")\n', RULE_BOX_KEYS),
    "wk_helper.py": ('def press(s):\n'
                     '    s.key("c")\n'
                     'def f(s, trace):\n'
                     '    wait_trace(s, trace, "changeset n=", 60)\n'
                     '    press(s)\n', RULE_BOX_KEYS),
    "wk_yield.py": ('def f(s, trace):\n'
                    '    wait_trace(s, trace, "changeset n=", 60)\n'
                    '    yield s\n', RULE_BOX_KEYS),
    "wk_nested.py": ('def outer():\n'
                     '    def inner(s, trace):\n'
                     '        wait_trace(s, trace, "changeset n=", 60)\n'
                     '        s.key("r")\n'
                     '    return inner\n', RULE_BOX_KEYS),
    "nowk_box_keys.py": ('def f(s, trace):\n'
                         '    wait_trace(s, trace, "changeset n=", 60)\n'
                         '    wait_box_keys(s, trace, REVIEW_SETTLED)\n'
                         '    s.key("r")\n', None),
    "nowk_settle_line.py": ('def f(s, trace):\n'
                            '    wait_trace(s, trace, "box diff-box open", 30)\n'
                            '    wait_until(s, lambda: "box diff-box settled" in text(trace), 30)\n'
                            '    s.key("n")\n', None),
    "nowk_asked.py": ('def f(s, ui):\n'
                      '    wait_trace(s, ui, "box x open", 30)\n'
                      '    wait_trace(s, ui, asked("x"), 30)\n'
                      '    s.key("n")\n', None),
    "wk_spaced.py": ('def f(s, trace):\n'
                     '    wait_trace(s, trace, "box error box open", 30)\n'
                     '    s.key("n")\n', RULE_BOX_KEYS),
    "nowk_spaced.py": ('def f(s, ui):\n'
                       '    wait_trace(s, ui, "box error box open", 30)\n'
                       '    wait_trace(s, ui, "ask error box dropped=", 30)\n'
                       '    s.key("n")\n', None),
    "nowk_settler.py": ('def settled(s, trace):\n'
                        '    wait_box_keys(s, trace, REVIEW_SETTLED)\n'
                        'def f(s, trace):\n'
                        '    wait_trace(s, trace, "changeset n=", 60)\n'
                        '    settled(s, trace)\n'
                        '    s.key("r")\n', None),
    "wk_not_settler.py": ('def looks(s, trace):\n'
                          '    return wait_trace(s, trace, "changeset revert", 60)\n'
                          'def f(s, trace):\n'
                          '    wait_trace(s, trace, "changeset n=", 60)\n'
                          '    looks(s, trace)\n'
                          '    s.key("r")\n', RULE_BOX_KEYS),
    "nowk_no_key.py": ('def f(s, trace):\n'
                       '    return wait_trace(s, trace, "changeset n=", 60)\n', None),
    "nowk_key_first.py": ('def f(s, trace):\n'
                          '    s.key("r")\n'
                          '    wait_trace(s, trace, "changeset n=", 60)\n', None),
    "nowk_other_line.py": ('def f(s, trace):\n'
                           '    wait_trace(s, trace, "changeset revert", 30)\n'
                           '    s.key("r")\n', None),
}


# Rule WT: a call of a read primitive inside a wait loop, in any scope that
# holds statements.  The first group is named for WT; the second is clean.
WAIT_TURN_CANARIES = {
    "wt_while.py": ('def f(s, done):\n'
                    '    while not done():\n'
                    '        s._drain(0.2)\n', RULE_WAIT_TURN),
    "wt_clock.py": ('import time\n'
                    'def f(s, end, needle):\n'
                    '    while time.time() < end:\n'
                    '        if needle in s.text():\n'
                    '            return True\n'
                    '        s._drain(0.2)\n', RULE_WAIT_TURN),
    "wt_read_for.py": ('def f(s, done):\n'
                       '    while not done():\n'
                       '        s._read_for(0.2, 0)\n', RULE_WAIT_TURN),
    "wt_for.py": ('def f(s, done):\n'
                  '    for _ in range(50):\n'
                  '        if done():\n'
                  '            break\n'
                  '        s._drain(0.1)\n', RULE_WAIT_TURN),
    "wt_self.py": ('class C:\n'
                   '    def f(self, done):\n'
                   '        while not done():\n'
                   '            self._drain(0.1)\n', RULE_WAIT_TURN),
    "wt_nested.py": ('def outer():\n'
                     '    def inner(s, done):\n'
                     '        while not done():\n'
                     '            s._drain(0.1)\n'
                     '    return inner\n', RULE_WAIT_TURN),
    "wt_module.py": ('while not done():\n'
                     '    s._drain(0.1)\n', RULE_WAIT_TURN),
    # Not WT: one settle read outside any loop, a delay loop with no exit on
    # a state, another method of the session in a wait loop, and a wait the
    # owner makes.
    "nowt_outside.py": ('def f(s):\n'
                        '    s.key("x")\n'
                        '    s._drain(0.5)\n', None),
    "nowt_delay.py": ('def f(s):\n'
                      '    for _ in range(3):\n'
                      '        s._drain(1)\n', None),
    "nowt_server_box.py": ('def f(self, done):\n'
                           '    while not done():\n'
                           '        self._answer_server_box()\n', None),
    "nowt_owner.py": ('from wpe_driver import wait_until\n'
                      'def f(s, needle):\n'
                      '    return wait_until(s, lambda: needle in s.text(), 12)\n',
                      None),
}


# Rule WU: the value of a wait that returns False at its deadline is dropped.
# The first group is named for WU; the second is clean.
WAIT_VALUE_CANARIES = {
    "wu_bare.py": ('from wpe_driver import wait_until\n'
                   'def f(s):\n'
                   '    wait_until(s, lambda: True, 5)\n', RULE_WAIT_VALUE),
    "wu_bound.py": ('from wpe_driver import wait_screen\n'
                    'def f(s):\n'
                    '    ok = wait_screen(s, "x")\n'
                    '    s.key("y")\n', RULE_WAIT_VALUE),
    "wu_underscore.py": ('import wpe_driver\n'
                         'def f(s):\n'
                         '    _ = wpe_driver.wait_trace(s, "p", "n")\n',
                         RULE_WAIT_VALUE),
    "wu_method.py": ('def f(s):\n'
                     '    s.wait_screen("x")\n', RULE_WAIT_VALUE),
    "wu_attr.py": ('import wpe_driver\n'
                   'def f(s):\n'
                   '    wpe_driver.wait_until(s, lambda: True)\n',
                   RULE_WAIT_VALUE),
    "wu_holds.py": ('import gui_owner\n'
                    'def f(e):\n'
                    '    gui_owner.holds_within(e, "event", 5)\n',
                    RULE_WAIT_VALUE),
    "wu_nested.py": ('def outer(s):\n'
                     '    def inner():\n'
                     '        wait_screen(s, "x")\n'
                     '    return inner\n', RULE_WAIT_VALUE),
    "wu_and.py": ('def f(s, go):\n'
                  '    go and wait_screen(s, "x")\n', RULE_WAIT_VALUE),
    "wu_unread_early.py": ('def f(s):\n'
                           '    ok = True\n'
                           '    assert ok\n'
                           '    ok = wait_screen(s, "x")\n', RULE_WAIT_VALUE),
    # Not WU: a value that is asserted, tested, returned, passed, read later,
    # a wait that raises left bare, and a name that only looks like a wait.
    "nowu_assert.py": ('def f(s):\n'
                       '    assert wait_screen(s, "x")\n', None),
    "nowu_if.py": ('def f(s):\n'
                   '    if not wait_until(s, lambda: True):\n'
                   '        return 1\n', None),
    "nowu_while.py": ('def f(s):\n'
                      '    while wait_until(s, lambda: True):\n'
                      '        break\n', None),
    "nowu_return.py": ('def f(s):\n'
                       '    return wait_trace(s, "p", "n")\n', None),
    "nowu_read_later.py": ('def f(s):\n'
                           '    ok = wait_screen(s, "x")\n'
                           '    assert ok, "never"\n', None),
    "nowu_argument.py": ('def f(s):\n'
                         '    check(wait_screen(s, "x"))\n', None),
    # The settling waits return nothing, so no value is dropped: the row says
    # that it goes on whichever way the wait ended.
    "nowu_settled.py": ('def f(s):\n'
                        '    wait_settled(s, lambda: True, 5)\n'
                        '    wait_settled_screen(s, "x")\n', None),
    "nowu_raising.py": ('import gui_owner\n'
                        'def f(e):\n'
                        '    gui_owner.wait_for(lambda: 1, "event", 5)\n'
                        '    wait_box_keys(e, "p", "line")\n', None),
    "nowu_lambda.py": ('def f(s):\n'
                       '    return lambda: wait_screen(s, "x")\n', None),
    "nowu_tuple.py": ('def f(s):\n'
                      '    seen[0] = wait_screen(s, "x")\n', None),
    # A function of the file that returns a wait's value is one too.
    "wu_wrapper.py": ('def _seen(s, n):\n'
                      '    return wait_screen(s, n)\n'
                      'def f(s):\n'
                      '    _seen(s, "x")\n', RULE_WAIT_VALUE),
    "wu_wrapper_or.py": ('def _seen(s, p):\n'
                         '    return wait_until(s, p) or p()\n'
                         'def f(s, p):\n'
                         '    _seen(s, p)\n', RULE_WAIT_VALUE),
    "nowu_wrapper_read.py": ('def _seen(s, n):\n'
                             '    return wait_screen(s, n)\n'
                             'def f(s):\n'
                             '    assert _seen(s, "x")\n', None),
    # The ways a call can go by another spelling than the wait's own name.
    "wu_import_alias.py": ('from wpe_driver import wait_until as wu\n'
                           'def f(s):\n'
                           '    wu(s, lambda: True)\n', RULE_WAIT_VALUE),
    "wu_bound_alias.py": ('import wpe_driver\n'
                          'w = wpe_driver.wait_until\n'
                          'def f(s):\n'
                          '    w(s, lambda: True)\n', RULE_WAIT_VALUE),
    "wu_comprehension.py": ('def f(s, needles):\n'
                            '    [wait_screen(s, n) for n in needles]\n',
                            RULE_WAIT_VALUE),
    "wu_comprehension_bound.py": ('def f(s, needles):\n'
                                  '    shown = [wait_screen(s, n) for n in needles]\n'
                                  '    s.key("y")\n', RULE_WAIT_VALUE),
    "wu_getattr.py": ('import wpe_driver\n'
                      'def f(s):\n'
                      '    getattr(wpe_driver, "wait_until")(s, lambda: True)\n',
                      RULE_WAIT_VALUE),
    "wu_stored_lambda.py": ('def f(s):\n'
                            '    ready = lambda: wait_screen(s, "x")\n'
                            '    ready()\n', RULE_WAIT_VALUE),
    "wu_rebound.py": ('def f(s):\n'
                      '    ok = wait_screen(s, "x")\n'
                      '    ok = True\n'
                      '    assert ok\n', RULE_WAIT_VALUE),
    "wu_end_paste.py": ('from wpe_driver import end_paste_until\n'
                        'def f(s, counted):\n'
                        '    end_paste_until(s, counted, 5)\n', RULE_WAIT_VALUE),
    "nowu_import_alias.py": ('from wpe_driver import wait_until as wu\n'
                             'def f(s):\n'
                             '    assert wu(s, lambda: True)\n', None),
    "nowu_comprehension.py": ('def f(s, needles):\n'
                              '    shown = [wait_screen(s, n) for n in needles]\n'
                              '    assert all(shown)\n'
                              '    assert all([wait_screen(s, n) for n in needles])\n',
                              None),
    "nowu_getattr.py": ('import wpe_driver\n'
                        'def f(s):\n'
                        '    assert getattr(wpe_driver, "wait_until")(s, lambda: True)\n',
                        None),
    "nowu_stored_lambda.py": ('def f(s):\n'
                              '    ready = lambda: wait_screen(s, "x")\n'
                              '    assert ready()\n', None),
    "nowu_rebound_read.py": ('def f(s, go):\n'
                             '    ok = wait_screen(s, "x")\n'
                             '    assert ok\n'
                             '    ok = True\n'
                             '    done = wait_screen(s, "y")\n'
                             '    if go:\n'
                             '        done = True\n'
                             '    assert done\n', None),
    "nowu_end_paste.py": ('from wpe_driver import end_paste_until\n'
                          'def f(s, counted):\n'
                          '    assert end_paste_until(s, counted, 5)\n', None),
}


def _is_environ(node):
    """True for os.environ, or a bare environ."""
    if isinstance(node, ast.Attribute):
        return node.attr == "environ"
    return isinstance(node, ast.Name) and node.id == "environ"


def _is_variable(node):
    return isinstance(node, ast.Constant) and node.value == SCALE_VARIABLE


def _reads_variable(node):
    """True when @node reads XWPE_TEST_WAIT_SCALE: environ.get("..."),
    getenv("..."), environ["..."] used as a value (a store is not a read)."""
    if isinstance(node, ast.Call):
        func = node.func
        named = isinstance(func, ast.Attribute) and func.attr in ("get", "getenv")
        named = named or (isinstance(func, ast.Name) and func.id == "getenv")
        if named and node.args and _is_variable(node.args[0]):
            if isinstance(func, ast.Attribute) and func.attr == "get":
                return _is_environ(func.value)
            return True
    if isinstance(node, ast.Subscript) and isinstance(node.ctx, ast.Load):
        return _is_environ(node.value) and _is_variable(node.slice)
    return False


def _is_time_call(node):
    """True for time.time()."""
    return (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
            and node.func.attr == "time"
            and isinstance(node.func.value, ast.Name)
            and node.func.value.id == "time")


def _names_in(node):
    return {n.id for n in _walked(node) if isinstance(n, ast.Name)}


# The clocks a deadline is made from, the words a deadline's name holds, and the
# calls that take a deadline from the owner's own scale.
# CPU time (process_time) is a burn, not a wait, and is not a clock here.
CLOCK_ATTRIBUTES = ("time", "monotonic", "perf_counter")
DEADLINE_NAME = re.compile(r"(?:^|_)(?:end|deadline|until|limit|stop|expire\w*|"
                           r"give_?up|budget|cut_?off)(?:_|$)", re.IGNORECASE)
OWNER_SCALE_CALLS = ("scaled", "wait_deadline", "wait_scale", "deadline_in")


# The canaries that must not be named for rule WB, whatever else they are.
NOT_DEADLINE_CANARIES = (os.path.join("tests", "loop_clean_clock.py"),)


def _is_clock_reading(node):
    """True for time.time(), time.monotonic(), time.perf_counter() and
    time.process_time()."""
    return (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
            and node.func.attr in CLOCK_ATTRIBUTES
            and isinstance(node.func.value, ast.Name)
            and node.func.value.id == "time")


def _is_clock_sum(node):
    """True for a clock reading plus something the owner does not stretch: a
    deadline of the row's own clock (time.monotonic() + seconds).  A sum that
    takes its time from scaled(), wait_deadline() or WAIT_SCALE is stretched
    by the owner and is not one."""
    if not (isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add)):
        return False
    if not (_is_clock_reading(node.left) or _is_clock_reading(node.right)):
        return False
    for part in ast.walk(node):
        if isinstance(part, ast.Call) and _called_name(part) in OWNER_SCALE_CALLS:
            return False
        if isinstance(part, ast.Name) and part.id == SCALE_NAME:
            return False
    return True


def _target_names(node):
    """The plain names an assignment binds."""
    if isinstance(node, ast.Assign):
        targets = node.targets
    elif isinstance(node, (ast.AnnAssign, ast.AugAssign)):
        targets = [node.target]
    else:
        return []
    return [t.id for t in targets if isinstance(t, ast.Name)]


# The files that may skip: they decide a premise of the machine or of the
# build, or hold the premise owner itself; the conftests skip for a layer.
SKIP_OWNER_FILES = (os.path.join("tests", "host_tools.py"),
                    os.path.join("tests", "build_config.py"),
                    os.path.join("tests", "premise.py"))
SKIP_CALLS = ("pytest.skip",)


def _is_row_skip(node, rel, aliases):
    """True for a call of pytest.skip(...) in a file that is not a premise
    owner or a conftest: a row that skips for what the editor decides, or for
    a premise it guessed.  It asks tests/premise.py (skip_unless) with the
    editor's own line, or the host's owner (needs), and the sites that are
    left are counted in tests/row-skips.allow."""
    if rel in SKIP_OWNER_FILES or os.path.basename(rel) == "conftest.py":
        return False
    return (isinstance(node, ast.Call)
            and _dotted_resolved(node.func, aliases) in SKIP_CALLS)


def _pytest_aliases(tree):
    """{local name: dotted target} for the imports of pytest in @tree:
    `import pytest as pt` gives pt -> pytest, `from pytest import skip as s`
    gives s -> pytest.skip."""
    aliases = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for item in node.names:
                if item.name == "pytest":
                    aliases[item.asname or "pytest"] = "pytest"
        elif isinstance(node, ast.ImportFrom) and node.module == "pytest":
            for item in node.names:
                aliases[item.asname or item.name] = "pytest." + item.name
    return aliases


def _dotted_resolved(node, aliases):
    """The dotted name of @node with its first part resolved through the
    imports of the file (`from pytest import skip as s` gives pytest.skip)."""
    parts = []
    while isinstance(node, ast.Attribute):
        parts.append(node.attr)
        node = node.value
    if not isinstance(node, ast.Name):
        return ""
    parts.append(node.id)
    name = ".".join(reversed(parts))
    head, _, rest = name.partition(".")
    target = aliases.get(head)
    if target:
        return "%s.%s" % (target, rest) if rest else target
    return name


def _is_wait_screen_def(node):
    if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
        return False
    if WAIT_SCREEN_DEF.match(node.name) is not None:
        return True
    # A helper a row calls to wait "within" a time (`_seen_within`, `_traced_within`) is the owner's wait under
    # another name: its body hands the wait to one of the owner's waits.  One that does not is a copy of the owner.
    if WAIT_COPY_DEF.match(node.name) is None:
        return False
    return not any(isinstance(n, ast.Call) and _called_name(n) in OWNER_WAITS for n in ast.walk(node))


def _called_name(node):
    func = node.func
    if isinstance(func, ast.Attribute):
        return func.attr
    return getattr(func, "id", "")


def _import_aliases(tree):
    """(local names of WAIT_SCALE, local names of the functions that stretch a
    time) a file gets by `from x import WAIT_SCALE as W` and the like."""
    names = {SCALE_NAME}
    calls = set(SCALING_CALLS)
    for node in _walked(tree):
        if isinstance(node, ast.ImportFrom):
            for alias in node.names:
                if alias.asname and alias.name == SCALE_NAME:
                    names.add(alias.asname)
                if alias.asname and alias.name in SCALING_CALLS:
                    calls.add(alias.asname)
    return names, calls


def _is_scaling(node, stretched, aliases):
    """True when @node is the name WAIT_SCALE (or an alias of it), a call of
    scaled() or wait_scale() (or an alias, or a method of a module such as
    gui_owner.wait_scale()), or a name of the file that is already a
    stretched time (@stretched)."""
    names, calls = aliases
    if isinstance(node, ast.Name):
        return node.id in names or node.id in stretched
    if isinstance(node, ast.Attribute):
        return node.attr == SCALE_NAME
    return isinstance(node, ast.Call) and _called_name(node) in calls


def _stretched_names(tree, aliases, imported=frozenset()):
    """The names the file gives a time it has already multiplied by the
    scale (`LIMIT_S = 10 * WAIT_SCALE`, and a name built from one, and the
    @imported names that another file of the tree defines so): handing one to
    the owner stretches it twice."""
    assigned = {}
    for node in _walked(tree):
        if isinstance(node, ast.Assign) and len(node.targets) == 1 \
                and isinstance(node.targets[0], ast.Name):
            assigned[node.targets[0].id] = node.value
    stretched = set(imported)
    grew = True
    while grew:
        grew = False
        for name, value in assigned.items():
            if name not in stretched and any(
                    _is_scaling(sub, stretched, aliases) for sub in _walked(value)):
                stretched.add(name)
                grew = True
    return stretched


def _own_params(func):
    """The names of the parameters of @func in call order, without self and
    cls."""
    names = [a.arg for a in func.args.posonlyargs + func.args.args]
    return [n for n in names if n not in ("self", "cls")]


def _stretched_arguments(node, spec):
    """The argument expressions of the call @node that land in a time
    parameter of @spec, (parameters in call order, time parameters)."""
    params, times = spec
    args = [arg for i, arg in enumerate(node.args)
            if i < len(params) and params[i] in times]
    return args + [kw.value for kw in node.keywords if kw.arg in times]


def _scaled_params(func, aliases):
    """The parameters of @func that the function multiplies by the scale
    itself (`timeout * WAIT_SCALE`, `scaled(seconds)`): a time handed to @func
    is stretched by @func, so a stretched one is stretched twice."""
    cached = getattr(func, "scaled_params", None)
    if cached is not None:
        return cached
    reaching = set()
    func.scaled_params = reaching
    params = set(_own_params(func)) | {a.arg for a in func.args.kwonlyargs}
    for node in _walked(func):
        if isinstance(node, ast.Call) and _is_scaling(node, set(), aliases):
            for arg in node.args + [kw.value for kw in node.keywords]:
                reaching |= _names_in(arg) & params
        elif isinstance(node, ast.BinOp) and isinstance(node.op, (ast.Mult, ast.Div)):
            if _is_scaling(node.left, set(), aliases):
                reaching |= _names_in(node.right) & params
            if _is_scaling(node.right, set(), aliases):
                reaching |= _names_in(node.left) & params
    return reaching


def _forwarded_params(func, table, aliases=None):
    """The parameters of @func that appear in the time argument of a call, in
    @func, of a name of @table, or (given the @aliases of its file) that @func
    multiplies by the scale itself: where a time handed to @func ends up."""
    reaching = set()
    params = set(_own_params(func)) | {a.arg for a in func.args.kwonlyargs}
    for node in _walked(func):
        if isinstance(node, ast.Call) and _called_name(node) in table:
            for arg in _stretched_arguments(node, table[_called_name(node)]):
                reaching |= _names_in(arg) & params
    if aliases is not None:
        reaching |= _scaled_params(func, aliases)
    return reaching


def _is_wait_helper_candidate(func):
    """True for a function that may be a wait helper: not an owner wait, not
    the standard library's wait, not a row, and not the scale's own readers."""
    return (isinstance(func, (ast.FunctionDef, ast.AsyncFunctionDef))
            and func.name not in OWNER_WAIT_TIMES
            and func.name not in NOT_WAIT_HELPERS
            and func.name not in SCALING_CALLS
            and not func.name.startswith("test_"))


class WaitTable(dict):
    """wait_helper_index's answer: {name: spec} of the functions (plain or
    method) that hand a time on, and in .methods {name: [(file, class, spec or
    None)]} for every method of a class of the tree, whether it hands a time
    on or not.  A call `x.name(...)` is read through .methods, because the
    receiver can be any class that has the method."""

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.methods = {}


class _FileView:
    """The wait helpers as a file's own functions see them while the index is
    built: a name the file defines is read as the file's definition (.own, which
    holds only the ones that hand a time on), any other name as the table of
    the tree.  So a helper of another file that has the same name and other
    parameters does not stand in for the file's own."""

    def __init__(self, facts, table):
        self.facts = facts
        self.table = table
        self.aliases = _import_aliases(facts.tree)
        self.funcs = [f for f in _walked(facts.tree) if _is_wait_helper_candidate(f)]
        self.defined = {f.name for f in self.funcs}
        self.own = {}

    def __contains__(self, name):
        return name in (self.own if name in self.defined else self.table)

    def __getitem__(self, name):
        return (self.own if name in self.defined else self.table)[name]


def _method_defs(views):
    """{name: [(file, class name, spec or None)]} for every method of a class
    of the files (@views, {rel: _FileView}), its spec being how its file reads
    the method's time (None when it hands none on)."""
    methods = {}
    for rel, view in views.items():
        for func in view.funcs:
            owner = view.facts.parents.get(id(func))
            if not isinstance(owner, ast.ClassDef):
                continue
            reaching = _forwarded_params(func, view, view.aliases)
            spec = (_own_params(func), reaching) if reaching else None
            methods.setdefault(func.name, []).append((rel, owner.name, spec))
    return methods


def wait_helper_index(files):
    """{name: (parameters in call order, time parameters)}: OWNER_WAITS, and
    every function of {rel: _Facts} that passes one of its parameters on as
    the time of one of those, or of another such function, or multiplies it by
    the scale itself, to a fixed point.  Calls are matched by name, as the rest
    of the scan does; .methods of the answer tells a method call apart."""
    table = WaitTable(OWNER_WAIT_TIMES)
    views = {rel: _FileView(facts, table) for rel, facts in files.items()}
    changed = True
    while changed:
        changed = False
        for view in views.values():
            for func in view.funcs:
                reaching = _forwarded_params(func, view, view.aliases)
                known = view.own.get(func.name)
                if reaching and (known is None or not reaching <= known[1]):
                    spec = (_own_params(func),
                            reaching | (known[1] if known else set()))
                    view.own[func.name] = spec
                    merged = table.get(func.name)
                    table[func.name] = (spec[0], spec[1] | (merged[1] if merged else set()))
                    changed = True
    table.methods = _method_defs(views)
    table.defs = _module_defs(views)
    table.stems = {_file_stem(rel) for rel in files}
    return table


class FileWaitHelpers:
    """The wait helpers as one file reads them: .names for a call by plain
    name (the file's own definitions win over another file's of the same
    name), .tree and .methods for a call `x.name(...)`, and the file's facts
    to find what the receiver is."""

    def __init__(self, facts, names, table):
        self.facts = facts
        self.names = names
        self.tree = table
        self.methods = getattr(table, "methods", {})
        self.stems = getattr(table, "stems", set())


def _read_imported_helpers(facts, local, defs):
    """In @local, a function the file imports from a file of the tree
    (`from x import name`) is read as that file's own definition (@defs,
    {stem: {name: spec or None}}), not as the merge of every function of the
    tree that has the same name."""
    for node in _walked(facts.tree):
        if not isinstance(node, ast.ImportFrom):
            continue
        module = defs.get((node.module or "").split(".")[-1], {})
        for alias in node.names:
            if alias.name not in module or alias.name in OWNER_WAIT_TIMES:
                continue
            spec = module[alias.name]
            if spec is None:
                local.pop(alias.asname or alias.name, None)
            else:
                local[alias.asname or alias.name] = spec


def _module_defs(views):
    """{file stem: {name: spec or None}} for the functions at the top of each
    file (@views, {rel: _FileView}): how the file reads its own function, None
    when it hands no time on."""
    defs = {}
    for rel, view in views.items():
        for func in view.facts.tree.body:
            if _is_wait_helper_candidate(func):
                defs.setdefault(_file_stem(rel), {})[func.name] = \
                    view.own.get(func.name)
    return defs


def file_wait_helpers(facts, table):
    """@table (wait_helper_index) as @facts reads it: a function the file
    defines itself is read by its own body, so another file's helper of the
    same name does not stand in for it, and a local one that has a loop of its
    own (its time is a clock, not a parameter handed on) is no helper.  A
    method call is not decided here: the receiver decides (see
    _method_spec)."""
    local = dict(table)
    aliases = _import_aliases(facts.tree)
    _read_imported_helpers(facts, local, getattr(table, "defs", {}))
    funcs = [f for f in _walked(facts.tree)
             if isinstance(f, (ast.FunctionDef, ast.AsyncFunctionDef))
             and f.name not in OWNER_WAIT_TIMES and f.name not in NOT_WAIT_HELPERS
             and f.name not in SCALING_CALLS]
    for func in funcs:
        local.pop(func.name, None)
    for _ in range(2):
        for func in funcs:
            reaching = _forwarded_params(func, local, aliases)
            if reaching:
                local[func.name] = (_own_params(func), reaching)
    return FileWaitHelpers(facts, local, table)


def _receiver_classes(node, facts):
    """The names of the classes the receiver of the method call @node may be,
    as far as the file says: `self` in a class is that class, and a name the
    file binds by `x = Cls(...)`, `with Cls(...) as x` or `x: Cls` is Cls.
    Empty when the file does not say."""
    receiver = node.func.value
    if not isinstance(receiver, ast.Name):
        return set()
    classes = set(_bound_classes(facts).get(receiver.id, ()))
    if receiver.id == "self":
        up = facts.parents.get(id(node))
        while up is not None:
            if isinstance(up, ast.ClassDef):
                classes.add(up.name)
                break
            up = facts.parents.get(id(up))
    return classes


def _bound_classes(facts):
    """{name: {class names}} of what the file binds by `x = Cls(...)`, `with
    Cls(...) as x` and `x: Cls`, read once per file."""
    cached = getattr(facts, "bound_classes", None)
    if cached is not None:
        return cached
    bound_to = {}
    for sub in _walked(facts.tree):
        bound, value = None, None
        if isinstance(sub, ast.Assign) and len(sub.targets) == 1:
            bound, value = sub.targets[0], sub.value
        elif isinstance(sub, ast.withitem):
            bound, value = sub.optional_vars, sub.context_expr
        elif isinstance(sub, ast.AnnAssign):
            bound, value = sub.target, sub.annotation
        if isinstance(value, ast.Call):
            value = value.func
        if isinstance(bound, ast.Name) and isinstance(value, ast.Name):
            bound_to.setdefault(bound.id, set()).add(value.id)
    facts.bound_classes = bound_to
    return bound_to


def _is_foreign_module(receiver, helpers):
    """True when @receiver is a name the file imports as a module that is not
    a file of the tree (`subprocess.run`): a call of it is no method of a
    class of the tree."""
    if not isinstance(receiver, ast.Name):
        return False
    facts = helpers.facts
    modules = getattr(facts, "imported_modules", None)
    if modules is None:
        modules = {}
        for node in _walked(facts.tree):
            if isinstance(node, ast.Import):
                for alias in node.names:
                    modules[alias.asname or alias.name.split(".")[0]] = \
                        alias.name.split(".")[0]
        facts.imported_modules = modules
    return receiver.id in modules and modules[receiver.id] not in helpers.stems


def _method_spec(node, helpers):
    """(spec, ambiguous): how the method call @node reads a time, and the
    files of the methods of that name when it cannot be told.  The methods of
    the tree named so are narrowed by what the receiver is; when they still
    split between ones that hand a time on and ones that do not, the call is
    ambiguous."""
    name = _called_name(node)
    if _is_foreign_module(node.func.value, helpers):
        return None, []
    candidates = helpers.methods.get(name, [])
    if not candidates:
        return helpers.tree.get(name), []
    if len({spec is None for _rel, _cls, spec in candidates}) > 1:
        classes = _receiver_classes(node, helpers.facts)
        narrowed = [c for c in candidates if c[1] in classes]
        candidates = narrowed or candidates
    specs = [spec for _rel, _cls, spec in candidates if spec is not None]
    if not specs:
        return None, []
    if len(specs) < len(candidates):
        return None, sorted({rel for rel, _cls, _spec in candidates})
    times = set().union(*(spec[1] for spec in specs))
    return (specs[0][0], times), []


def _helper_spec(node, helpers):
    """(spec, ambiguous files) of the call @node: an owner wait is read as the
    owner reads it, a method call through _method_spec, any other call by its
    name."""
    name = _called_name(node)
    if name in OWNER_WAIT_TIMES or helpers is None:
        return OWNER_WAIT_TIMES.get(name), []
    if isinstance(helpers, dict):
        return helpers.get(name), []
    if isinstance(node.func, ast.Attribute):
        return _method_spec(node, helpers)
    return helpers.names.get(name), []


def _has_stretched_time(node, spec, stretched, aliases):
    """True when an argument of the call @node that lands in a time parameter
    of @spec holds a time already stretched."""
    return any(_is_scaling(sub, stretched, aliases)
               for arg in _stretched_arguments(node, spec) for sub in _walked(arg))


def _passes_stretched_time(node, stretched, aliases, helpers=None):
    """True for a call of one of OWNER_WAITS, or of a helper (@helpers,
    file_wait_helpers), with a stretched time in the argument that is its
    time."""
    if not isinstance(node, ast.Call):
        return False
    spec, _ambiguous = _helper_spec(node, helpers)
    return spec is not None and _has_stretched_time(node, spec, stretched, aliases)


def ambiguous_helper(node, stretched, aliases, helpers):
    """The files that define a method named as the call @node, when the call
    hands a stretched time to a method that some of them stretch and some do
    not, and the receiver does not say which (rule WH); else []."""
    if not isinstance(node, ast.Call) or helpers is None \
            or isinstance(helpers, dict) \
            or not isinstance(node.func, ast.Attribute) \
            or _called_name(node) in OWNER_WAIT_TIMES:
        return []
    spec, files = _method_spec(node, helpers)
    if not files:
        return []
    candidates = helpers.methods.get(_called_name(node), [])
    for _rel, _cls, known in candidates:
        if known is not None and _has_stretched_time(node, known, stretched, aliases):
            return files
    return []


def stretched_index(files):
    """{rel: names of the file that hold a time already stretched by the
    scale} for {rel: _Facts}, a name another file imports included."""
    by_stem = {}
    for rel in files:
        by_stem.setdefault(_file_stem(rel), []).append(rel)
    index = {rel: set() for rel in files}
    changed = True
    while changed:
        changed = False
        for rel, facts in files.items():
            imported = set()
            for node in _walked(facts.tree):
                if isinstance(node, ast.ImportFrom):
                    stem = (node.module or "").split(".")[-1]
                    for alias in node.names:
                        if any(alias.name in index[r] for r in by_stem.get(stem, ())):
                            imported.add(alias.asname or alias.name)
            have = _stretched_names(facts.tree, _import_aliases(facts.tree), imported)
            if not have <= index[rel]:
                index[rel] |= have
                changed = True
    return index


def _time_aliases(tree):
    """(local names of the time module, {local name: clock name}) a file
    binds by `import time as t` and `from time import sleep as z`."""
    modules, names = set(), {}
    for node in _walked(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name == "time":
                    modules.add(alias.asname or "time")
        elif isinstance(node, ast.ImportFrom) and node.module == "time":
            for alias in node.names:
                if alias.name == "*":
                    names.update({clock: clock for clock in CLOCK_NAMES})
                elif alias.name in CLOCK_NAMES:
                    names[alias.asname or alias.name] = alias.name
    _bind_clock_names(tree, modules, names)
    return modules, names


def _clock_bound_by(value, modules, names):
    """The clock name @value stands for (`time.sleep`, a name already bound
    to one, `__import__("time").sleep`), or None."""
    if isinstance(value, ast.Attribute) and value.attr in CLOCK_NAMES:
        if isinstance(value.value, ast.Name) and value.value.id in modules:
            return value.attr
        if _imports_time_by_name(value.value):
            return value.attr
    if isinstance(value, ast.Name):
        return names.get(value.id)
    return None


def _bind_clock_names(tree, modules, names):
    """Rule R-a: add to @names every name the file binds to a clock
    (`_real_sleep = time.sleep`, and a name bound to such a name), whatever
    it is called, until no new name is found."""
    grew = True
    while grew:
        grew = False
        for node in _walked(tree):
            if not (isinstance(node, ast.Assign) and len(node.targets) == 1
                    and isinstance(node.targets[0], ast.Name)):
                continue
            clock = _clock_bound_by(node.value, modules, names)
            target = node.targets[0].id
            if clock is not None and names.get(target) != clock:
                names[target] = clock
                grew = True


def _select_aliases(tree):
    """(local names of the select module, local names of select.select) a
    file binds by `import select as sl` and `from select import select as
    pick`."""
    modules, functions = {"select"}, set()
    for node in _walked(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name == "select":
                    modules.add(alias.asname or "select")
        elif isinstance(node, ast.ImportFrom) and node.module == "select":
            for alias in node.names:
                if alias.name == "select":
                    functions.add(alias.asname or "select")
    return modules, functions


def _is_star_time_import(node):
    """True for `from time import *`: every clock of the module, unnamed."""
    return (isinstance(node, ast.ImportFrom) and node.module == "time"
            and any(alias.name == "*" for alias in node.names))


def _imports_time_by_name(node):
    """True for __import__("time") and importlib.import_module("time"): the
    module reached with no import statement to read."""
    if not isinstance(node, ast.Call) or not node.args:
        return False
    first = node.args[0]
    if not (isinstance(first, ast.Constant) and first.value == "time"):
        return False
    func = node.func
    return (isinstance(func, ast.Name) and func.id == "__import__") or (
        isinstance(func, ast.Attribute) and func.attr == "import_module")


def _has_timeout(node):
    """True when a select call carries a timeout (a fourth argument or the
    keyword)."""
    return len(node.args) >= 4 or any(k.arg == "timeout" for k in node.keywords)


def _is_clock_reference(node, modules, names, selects=({"select"}, set())):
    """True for time.sleep (any alias of time, or the module reached by
    __import__), a clock name taken from the module (from-import, star
    import), getattr(time, ...), and a select.select with a timeout (any
    alias of the module or of the function)."""
    select_modules, select_functions = selects
    if isinstance(node, ast.Attribute):
        if isinstance(node.value, ast.Name) and node.value.id in modules \
                and node.attr in CLOCK_NAMES:
            return True
        if _imports_time_by_name(node.value) and node.attr in CLOCK_NAMES:
            return True
    if _is_star_time_import(node):
        return True
    if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Load) and node.id in names:
        return True
    if isinstance(node, ast.Call):
        func = node.func
        if isinstance(func, ast.Name) and func.id == "getattr" and node.args \
                and isinstance(node.args[0], ast.Name) and node.args[0].id in modules:
            return True
        if isinstance(func, ast.Attribute) and func.attr == "select" \
                and isinstance(func.value, ast.Name) and func.value.id in select_modules:
            return _has_timeout(node)
        if isinstance(func, ast.Name) and func.id in select_functions:
            return _has_timeout(node)
    return False


def _docstring_nodes(tree):
    """The string constants that are docstrings or lone expression strings."""
    return {id(n.value) for n in _walked(tree)
            if isinstance(n, ast.Expr) and isinstance(n.value, ast.Constant)
            and isinstance(n.value.value, str)}


_DURATIONS = []

# The pieces of gui_owner.py that decide which names are durations.
_OWNER_ASSIGNS = ("PRODUCT_NAME_SUFFIXES", "PRODUCT_OPTION_SUFFIXES", "_PRODUCT_NAMES")
_OWNER_FUNCTIONS = ("_scan_names", "product_duration_names")
_OWNER_OPTION_SUFFIXES = []


def _owner_duration_names():
    """The duration names of gui_owner.product_duration_names, computed from
    the owner's source without importing it: gui_owner imports the test
    framework, and a check script must run where only the standard library
    is installed.  Only the owner's own definitions are run, so the rule
    stays written in one place."""
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "gui_owner.py"), encoding="utf-8") as fh:
        tree = ast.parse(fh.read())
    keep = []
    for node in tree.body:
        if isinstance(node, ast.FunctionDef) and node.name in _OWNER_FUNCTIONS:
            keep.append(node)
        elif (isinstance(node, ast.Assign) and len(node.targets) == 1
              and isinstance(node.targets[0], ast.Name)
              and node.targets[0].id in _OWNER_ASSIGNS):
            keep.append(node)
    scope = {"os": os, "re": re, "HERE": here, "TOP": os.path.dirname(here)}
    exec(compile(ast.Module(body=keep, type_ignores=[]), "gui_owner.py", "exec"), scope)
    _OWNER_OPTION_SUFFIXES[:] = [scope["PRODUCT_OPTION_SUFFIXES"]]
    return scope["product_duration_names"]()


def _duration_names():
    """The environment variables and options of the product that hold a
    duration, read from the sources by the owner (gui_owner), once."""
    if _DURATIONS:
        return _DURATIONS[0]
    names = set(_owner_duration_names())
    top = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(top, "we_opt.c"), encoding="utf-8", errors="replace") as fh:
        text = fh.read()
    for suffix in _OWNER_OPTION_SUFFIXES[0]:
        names.update(re.findall(r'"(\w*%s)"' % suffix, text))
    _DURATIONS.append(names)
    return names


SLEEPING_PROGRAM = "sleeping_program"


def _sleeping_names(tree):
    """The names a module hands to sleeping_program(NAME, "why") and binds
    again (`NAME = program_gate.sleeping_program(NAME, "why")`): the program
    texts that say their sleep is what the row proves."""
    names = set()
    for node in ast.walk(tree):
        if (isinstance(node, ast.Assign) and isinstance(node.value, ast.Call)
                and _called_name(node.value) == SLEEPING_PROGRAM
                and len(node.value.args) == 2
                and isinstance(node.value.args[0], ast.Name)):
            for target in node.targets:
                if isinstance(target, ast.Name) and \
                        target.id == node.value.args[0].id:
                    names.add(target.id)
    return names


def _is_sleeping_text(node, parents, sleeping_names):
    """True when the string @node is an argument of sleeping_program(...), or
    the text assigned to a name that is handed to it."""
    parent = parents.get(id(node))
    while parent is not None and not isinstance(parent, ast.stmt):
        if isinstance(parent, ast.Call) and _called_name(parent) == SLEEPING_PROGRAM:
            return True
        parent = parents.get(id(parent))
    if isinstance(parent, ast.Assign):
        return any(isinstance(t, ast.Name) and t.id in sleeping_names
                   for t in parent.targets)
    return False


def _is_duration_api_argument(node, parents):
    """True when @node is the first argument of product_duration,
    product_env, product_option_line or product_option_seconds."""
    parent = parents.get(id(node))
    return (isinstance(parent, ast.Call) and parent.args and parent.args[0] is node
            and _called_name(parent) in ("product_duration", "product_env",
                                         "product_option_line",
                                         "product_option_seconds",
                                         "product_option_malformed"))


def _folded_string(node):
    """The text of a string made only of literals joined with + (`"XWPE_AI_MOCK"
    + "_DELAY_MS"`), or None."""
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
        left, right = _folded_string(node.left), _folded_string(node.right)
        if left is not None and right is not None:
            return left + right
    return None


def _builds_a_product_name(node, durations):
    """True for an f-string or a concatenation or %-format whose literal part
    starts a name with the XWPE_ prefix, and for literals joined into the name
    of a duration: no alias route around WD."""
    if isinstance(node, ast.JoinedStr):
        first = node.values[0] if node.values else None
        return isinstance(first, ast.Constant) and str(first.value).startswith("XWPE_")
    if isinstance(node, ast.BinOp) and isinstance(node.op, (ast.Add, ast.Mod)):
        if _folded_string(node) in durations:
            return True
        left = node.left
        return (isinstance(left, ast.Constant) and isinstance(left.value, str)
                and left.value.startswith("XWPE_") and left.value.endswith("_"))
    return False


def _names_an_option_line(text, durations):
    """True when a line of @text starts with the name of a duration option and
    a colon (`AIToolTimeout : 2`, `AIToolTimeout: 2`), in a text of any number
    of lines (a whole xwperc)."""
    options = [n for n in durations if n.endswith(_OWNER_OPTION_SUFFIXES[0])]
    return any(re.match(r"\s*%s\s*:" % re.escape(option), line)
               for line in text.splitlines() for option in options)


def _is_duration_keyword(node, durations):
    """True for a keyword argument spelt as the name of a duration
    (`os.environ.update(XWPE_AI_MOCK_DELAY_MS="5000")`, `dict(...)`)."""
    return isinstance(node, ast.keyword) and node.arg in durations


def _is_method_call(node, name):
    """True for `x.<name>(...)`."""
    return (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
            and node.func.attr == name)


def _is_none(node):
    return isinstance(node, ast.Constant) and node.value is None


def _reads_the_end(node):
    """True when the expression @node reads the END of a session once: `not
    s.alive()`, `s.proc.poll() is not None`, `x.returncode is not None`, or
    any use of exit_code().  A "still running" check (`s.alive()`, `poll() is
    None`) is not a read of the end: the row has not moved past it."""
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.Not):
        return _is_method_call(node.operand, "alive")
    if isinstance(node, ast.Compare) and len(node.ops) == 1 \
            and isinstance(node.ops[0], ast.IsNot) and _is_none(node.comparators[0]):
        left = node.left
        return _is_method_call(left, "poll") or (
            isinstance(left, ast.Attribute) and left.attr == "returncode")
    return _is_method_call(node, "exit_code")


def _ended_names(tree):
    """The names a file gives a read of the end (`ended = not s.alive()`):
    asserting one is the same single read."""
    return {node.targets[0].id for node in _walked(tree)
            if isinstance(node, ast.Assign) and len(node.targets) == 1
            and isinstance(node.targets[0], ast.Name)
            and any(_reads_the_end(sub) for sub in _walked(node.value))}


def _is_end_read_assert(node, ended=frozenset()):
    """True for an assert whose test reads the end of a session once (see
    _reads_the_end), directly or through a name set from such a read."""
    if not isinstance(node, ast.Assert):
        return False
    if isinstance(node.test, ast.Name) and node.test.id in ended:
        return True
    return any(_reads_the_end(sub) for sub in _walked(node.test))


# ---- Rule WS, R-b and R-c: the delay helpers -----------------------------

_SCOPES = (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef, ast.Lambda)
# What a function's own names read as, apart from the state a loop waits on.
_PLAIN_NAMES = frozenset({"range", "len", "True", "False", "None"})


class _Facts:
    """What one parsed file tells the helper rules: its tree, the clock
    names it binds, the parent of each node."""

    def __init__(self, rel, tree):
        self.rel = rel
        self.tree = tree
        self.modules, self.names = _time_aliases(tree)
        self.selects = _select_aliases(tree)
        self.parents = {id(child): parent for parent in _walked(tree)
                        for child in ast.iter_child_nodes(parent)}


def _own_nodes(func):
    """Every node of @func's body that is not inside a nested function, class
    or lambda: what the function itself does.  Made once for each function of the source
    being read (see _walked)."""
    entry = _OWNS.get(id(func))
    if entry is None or entry[0] is not func:
        found = []
        pending = list(ast.iter_child_nodes(func))
        while pending:
            node = pending.pop()
            if isinstance(node, _SCOPES):
                continue
            found.append(node)
            pending.extend(ast.iter_child_nodes(node))
        entry = (func, found)
        _OWNS[id(func)] = entry
    return entry[1]


def _mentions_clock(node, facts, clockish):
    """True when @node reads a clock or a name that holds a time read."""
    for sub in _walked(node):
        if _is_clock_reference(sub, facts.modules, facts.names, facts.selects):
            return True
        if isinstance(sub, ast.Name) and sub.id in clockish:
            return True
    return False


def _counters_and_clock_names(func, facts):
    """(names that only count, names that hold a time read) of @func: a name
    set from a number or stepped by `+=`, or the target of a `for`, only
    counts; a name set from an expression that reads a clock holds a time."""
    counters, clockish = set(), set()
    for node in _own_nodes(func):
        if isinstance(node, ast.Assign) and len(node.targets) == 1 \
                and isinstance(node.targets[0], ast.Name):
            name = node.targets[0].id
            if isinstance(node.value, ast.Constant) \
                    and isinstance(node.value.value, (int, float)):
                counters.add(name)
            if _mentions_clock(node.value, facts, set()):
                clockish.add(name)
        elif isinstance(node, ast.AugAssign) and isinstance(node.target, ast.Name):
            counters.add(node.target.id)
        elif isinstance(node, ast.For):
            counters.update(_names_in(node.target))
    return counters, clockish


def _reads_state(test, facts, counters, clockish):
    """True when the condition @test reads something other than a clock and a
    counter of the loop: a name outside the comparisons that read a clock
    and outside the clock's own names."""
    skip = set()
    for sub in _walked(test):
        if isinstance(sub, ast.Compare) and _mentions_clock(sub, facts, clockish):
            skip.update(id(n) for n in _walked(sub))
    plain = (set(facts.modules) | set(facts.names) | counters | clockish
             | _PLAIN_NAMES)
    return any(isinstance(sub, ast.Name) and id(sub) not in skip
               and sub.id not in plain for sub in _walked(test))


def _exit_guards(loop):
    """For each exit of @loop (return, raise, and a break of this loop), the
    conditions it sits under inside the loop: the `if` tests."""
    exits = []

    def walk(node, guards, inner):
        if isinstance(node, ast.If):
            groups = [(node.body + node.orelse, guards + [node.test])]
        else:
            groups = [(list(ast.iter_child_nodes(node)), guards)]
        for children, under in groups:
            for child in children:
                if isinstance(child, _SCOPES):
                    continue
                if isinstance(child, (ast.Return, ast.Raise)) or (
                        isinstance(child, ast.Break) and not inner):
                    exits.append(under)
                walk(child, under, inner or isinstance(child, (ast.For, ast.While)))

    walk(loop, [], False)
    return exits


def _is_wait_loop(loop, facts, counters, clockish):
    """True when @loop leaves on a condition that reads something other than
    the clock and the loop's own counter (rule R-b)."""
    if isinstance(loop, ast.While) and not isinstance(loop.test, ast.Constant) \
            and _reads_state(loop.test, facts, counters, clockish):
        return True
    for guards in _exit_guards(loop):
        if any(_reads_state(g, facts, counters, clockish) for g in guards):
            return True
    return False


def _in_wait_loop(call, func, facts, counters, clockish):
    """True when @call sits in a loop of @func that is a wait loop."""
    node = facts.parents.get(id(call))
    while node is not None and node is not func:
        if isinstance(node, (ast.While, ast.For)) \
                and _is_wait_loop(node, facts, counters, clockish):
            return True
        node = facts.parents.get(id(node))
    return False


def _is_clock_sleep(node, facts):
    """True for a call of time.sleep (any alias, any name bound to it) and
    for a select that waits on no descriptor (a sleep by another name)."""
    if not isinstance(node, ast.Call):
        return False
    func = node.func
    if isinstance(func, ast.Attribute) and func.attr == "sleep":
        if isinstance(func.value, ast.Name) and func.value.id in facts.modules:
            return True
        if _imports_time_by_name(func.value):
            return True
    if isinstance(func, ast.Name) and facts.names.get(func.id) == "sleep":
        return True
    if isinstance(func, ast.Name) and func.id == "getattr":
        return False
    return _is_clock_reference(node, facts.modules, facts.names,
                               facts.selects) and _waits_on_nothing(node)


def _waits_on_nothing(select_call):
    """True for a select whose three descriptor lists are empty literals: it
    waits for no descriptor and only lets the timeout pass.  A select on a
    descriptor (a pidfd, a pipe) waits for that event, and a timeout of 0 is
    a look."""
    lists = select_call.args[:3]
    return len(lists) == 3 and all(
        isinstance(item, (ast.List, ast.Tuple)) and not item.elts for item in lists)


def _file_stem(rel):
    return os.path.splitext(os.path.basename(rel))[0]


def _imports_of(facts):
    """The import statements of the file, found once."""
    if not hasattr(facts, "imports"):
        facts.imports = [n for n in _walked(facts.tree)
                         if isinstance(n, (ast.Import, ast.ImportFrom))]
    return facts.imports


def _helper_names(facts, index, by_stem):
    """(names the file calls as delay helpers, {module alias: helper names
    of that module}): its own, and those it imports from a file of the tree
    by `from m import f`, `import m as x` or `from pkg import m`."""
    plain = set(index.get(facts.rel, ()))
    modules = {}
    for node in _imports_of(facts):
        if isinstance(node, ast.ImportFrom):
            stem = (node.module or "").split(".")[-1]
            for alias in node.names:
                local = alias.asname or alias.name
                if any(alias.name in index.get(r, ()) for r in by_stem.get(stem, ())):
                    plain.add(local)
                found = set()
                for rel in by_stem.get(alias.name, ()):
                    found |= index.get(rel, set())
                if found:
                    modules.setdefault(local, set()).update(found)
        elif isinstance(node, ast.Import):
            for alias in node.names:
                if not alias.asname:
                    continue
                found = set()
                for rel in by_stem.get(alias.name.split(".")[-1], ()):
                    found |= index.get(rel, set())
                if found:
                    modules.setdefault(alias.asname, set()).update(found)
    return plain, modules


def _is_helper_call(node, helpers):
    """True for a call of a delay helper: by name, or `module.name`."""
    if not isinstance(node, ast.Call):
        return False
    plain, modules = helpers
    func = node.func
    if isinstance(func, ast.Name):
        return func.id in plain
    return (isinstance(func, ast.Attribute) and isinstance(func.value, ast.Name)
            and func.attr in modules.get(func.value.id, ()))


def _sleeps_blind(func, facts, helpers):
    """True when @func sleeps, or calls a delay helper, outside a wait loop."""
    counters, clockish = _counters_and_clock_names(func, facts)
    for node in _own_nodes(func):
        if (_is_clock_sleep(node, facts) or _is_helper_call(node, helpers)) \
                and not _in_wait_loop(node, func, facts, counters, clockish):
            return True
    return False


def helper_index(files):
    """Rule R-b over {rel: _Facts}: ({rel: names of its delay helpers},
    {file stem: [rel, ...]}), to a fixed point."""
    by_stem = {}
    for rel in files:
        by_stem.setdefault(_file_stem(rel), []).append(rel)
    index = {rel: set() for rel in files}
    changed = True
    while changed:
        changed = False
        for rel, facts in files.items():
            helpers = _helper_names(facts, index, by_stem)
            for func in facts.tree.body:
                if isinstance(func, (ast.FunctionDef, ast.AsyncFunctionDef)) \
                        and func.name not in index[rel] \
                        and _sleeps_blind(func, facts, helpers):
                    index[rel].add(func.name)
                    changed = True
    return index, by_stem


_STATEMENT_SCOPES = (ast.Module, ast.ClassDef, ast.FunctionDef,
                     ast.AsyncFunctionDef)


def _statement_scopes(tree):
    """The module, every class body and every function of @tree at any
    depth: each scope that holds statements."""
    return [node for node in _walked(tree)
            if isinstance(node, _STATEMENT_SCOPES)]


def _sleeps_in_wait_loops(facts):
    """The lines of the clock sleeps of @facts that sit inside a wait loop
    (rule WR).  Every scope is read through _own_nodes, so a sleep is counted
    once, in the scope that holds it."""
    lines = []
    for scope in _statement_scopes(facts.tree):
        counters, clockish = _counters_and_clock_names(scope, facts)
        for node in _own_nodes(scope):
            if _is_clock_sleep(node, facts) and _in_wait_loop(
                    node, scope, facts, counters, clockish):
                lines.append(node.lineno)
    return lines


def _is_read_primitive_call(node):
    """True for a call of a method of READ_PRIMITIVES (`s._drain(0.5)`,
    `self._read_for(...)`), matched by the attribute name."""
    return (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
            and node.func.attr in READ_PRIMITIVES)


def _reads_in_wait_loops(facts):
    """The lines of the calls of a read primitive of @facts that sit inside a
    wait loop (rule WT).  Every scope is read through _own_nodes, so a call is
    counted once, in the scope that holds it."""
    lines = []
    for scope in _statement_scopes(facts.tree):
        counters, clockish = _counters_and_clock_names(scope, facts)
        for node in _own_nodes(scope):
            if _is_read_primitive_call(node) and _in_wait_loop(
                    node, scope, facts, counters, clockish):
                lines.append(node.lineno)
    return lines


# Rule WU: the value of a wait that returns False at its deadline is dropped.
# A site is read in one function (each scope through _own_nodes):
#   - the call stands alone as a statement, or is the last operand of a
#     `and` / `or` or a branch of a conditional expression that does;
#   - the call is bound to `_`, or to names none of which is read (a Load of
#     the name, in the function or in a function nested in it) on a later line.
# A call stored in an attribute or an item, or bound by a tuple, is read: the
# value went somewhere.  Limits: a name read only on an earlier line of a
# loop body; a value handed on to a function that drops it.
def _is_returning_wait_call(node, wrappers=frozenset()):
    """True for a call of a wait of RETURNING_WAITS, by name or attribute, or
    for a call by plain name of one of @wrappers (a function of the file that
    returns a wait's value).  Plain names only for the wrappers, so a file's
    own `_wait_for` never matches gui_owner.wait_for."""
    if not isinstance(node, ast.Call):
        return False
    name = _wait_name_of_call(node)
    if name in RETURNING_WAITS or name in wrappers:
        return True
    return False


def _wait_name_of_call(node):
    """The name a call goes by: `f(...)` and `m.f(...)` are f, and
    `getattr(m, "f")(...)` is f too, so a wait fetched by name is the wait."""
    func = node.func
    if (isinstance(func, ast.Call) and _called_name(func) == "getattr"
            and len(func.args) >= 2 and isinstance(func.args[1], ast.Constant)
            and isinstance(func.args[1].value, str)):
        return func.args[1].value
    return _called_name(node)


_COMPREHENSIONS = (ast.ListComp, ast.SetComp, ast.GeneratorExp, ast.DictComp)


def _comprehension_holds(parent, node):
    """True when @node is what the comprehension @parent collects: a
    list or a set of waits is a list or a set of the values."""
    if isinstance(parent, ast.DictComp):
        return parent.value is node
    return isinstance(parent, _COMPREHENSIONS) and parent.elt is node


def _climb_to_the_value(node, parents):
    """The outermost expression whose value is @node's: through the last
    operand of a BoolOp, the branches of an IfExp and the element of a
    comprehension (rule WU: what the statement does with that one decides)."""
    parent = parents.get(id(node))
    while True:
        if isinstance(parent, ast.BoolOp) and parent.values[-1] is node:
            pass
        elif isinstance(parent, ast.IfExp) and node is not parent.test:
            pass
        elif _comprehension_holds(parent, node):
            pass
        else:
            return node
        node, parent = parent, parents.get(id(parent))


def _value_goes_unused(node, parents):
    """True when the value of the expression @node is the value of a
    statement that drops it: an expression statement, reached through the last
    operand of a BoolOp, the branches of an IfExp and the element of a
    comprehension."""
    top = _climb_to_the_value(node, parents)
    return isinstance(parents.get(id(top)), ast.Expr)


def _bound_names(call, parents):
    """The names a call's value is bound to when the call (or the
    comprehension that collects it) is the whole value of an assignment whose
    targets are all plain names, else None."""
    top = call
    while _comprehension_holds(parents.get(id(top)), top):
        top = parents.get(id(top))
    parent = parents.get(id(top))
    if isinstance(parent, ast.Assign) and parent.value is top:
        targets = parent.targets
    elif isinstance(parent, (ast.AnnAssign, ast.AugAssign)) and parent.value is top:
        targets = [parent.target]
    else:
        return None
    if not all(isinstance(t, ast.Name) for t in targets):
        return None
    return {t.id for t in targets}


def _loads(node, name):
    """True when @node holds a read of @name (a Load, at any depth)."""
    return any(isinstance(n, ast.Name) and isinstance(n.ctx, ast.Load)
               and n.id == name for n in _walked(node))


def _rebinds(statement, name):
    """True when @statement is a plain assignment whose targets are names
    and one of them is @name."""
    return (isinstance(statement, ast.Assign)
            and all(isinstance(t, ast.Name) for t in statement.targets)
            and any(t.id == name for t in statement.targets))


def _is_rebound_before_read(call, name, parents):
    """True when the statement that binds @name to the wait's value is
    followed, in the same block, by a plain assignment of @name that comes
    before any read of it: the wait's value is thrown away by the second
    binding, so a later read reads the other one (rule WU)."""
    statement = parents.get(id(call))
    while statement is not None and not isinstance(statement, ast.stmt):
        statement = parents.get(id(statement))
    block = None
    holder = parents.get(id(statement))
    for field in ("body", "orelse", "finalbody"):
        group = getattr(holder, field, None)
        if isinstance(group, list) and any(s is statement for s in group):
            block = group
    if block is None:
        return False
    for later in block[[s is statement for s in block].index(True) + 1:]:
        if _loads(later, name):
            return False
        if _rebinds(later, name):
            return True
    return False


def _is_read_after(scope, names, call, parents):
    """True when one of @names is read (a Load) after the line of @call in
    @scope, and not first thrown away by a second binding."""
    for name in names:
        if _is_rebound_before_read(call, name, parents):
            continue
        if any(isinstance(n, ast.Name) and isinstance(n.ctx, ast.Load)
               and n.id == name and n.lineno > call.lineno
               for n in _walked(scope)):
            return True
    return False


def _returns_a_wait(func, waits):
    """True when @func returns the value of a call of @waits, alone or as an
    operand of an `or` / `and` (`return wait_until(s, p) or p()`)."""
    for node in _own_nodes(func):
        if not isinstance(node, ast.Return) or node.value is None:
            continue
        if _hands_a_wait_back(node.value, waits):
            return True
    return False


def _hands_a_wait_back(value, waits):
    """True when the expression @value is a call of @waits, or an operand of
    an `and` / `or` is."""
    operands = value.values if isinstance(value, ast.BoolOp) else [value]
    return any(isinstance(o, ast.Call) and _wait_name_of_call(o) in waits
               for o in operands)


def _alias_names_of_waits(tree):
    """The local names a wait of RETURNING_WAITS goes by in @tree besides its
    own: `from wpe_driver import wait_until as wu`, and a name bound to the
    function (`w = wpe_driver.wait_until`)."""
    names = set()
    for node in _walked(tree):
        if isinstance(node, ast.ImportFrom):
            names.update(a.asname for a in node.names
                         if a.asname and a.name in RETURNING_WAITS)
        elif isinstance(node, ast.Assign) and len(node.targets) == 1 \
                and isinstance(node.targets[0], ast.Name):
            value = node.value
            held = value.attr if isinstance(value, ast.Attribute) \
                else getattr(value, "id", "")
            if held in RETURNING_WAITS:
                names.add(node.targets[0].id)
    return names


def _wrapping_waits(tree):
    """The names, in @tree, of what hands a wait's value back besides the
    waits themselves: an alias of a wait, a row's own `_seen(s, n)` that
    returns wait_screen(...), and a name bound to a lambda that does, to a
    fixed point (what returns one's value is one too)."""
    funcs = [n for n in _walked(tree)
             if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef))]
    lambdas = [(n.targets[0].id, n.value) for n in _walked(tree)
               if isinstance(n, ast.Assign) and len(n.targets) == 1
               and isinstance(n.targets[0], ast.Name)
               and isinstance(n.value, ast.Lambda)]
    waits = set(RETURNING_WAITS) | _alias_names_of_waits(tree)
    changed = True
    while changed:
        changed = False
        for func in funcs:
            if func.name not in waits and _returns_a_wait(func, waits):
                waits.add(func.name)
                changed = True
        for name, lam in lambdas:
            if name not in waits and _hands_a_wait_back(lam.body, waits):
                waits.add(name)
                changed = True
    return waits - set(RETURNING_WAITS)


def _unread_waits(facts):
    """The lines of the calls of a returning owner wait of @facts, or of a
    function of the file that returns one's value, whose value is not read
    (rule WU)."""
    lines = []
    wrappers = _wrapping_waits(facts.tree)
    for scope in _statement_scopes(facts.tree):
        for node in _own_nodes(scope):
            if not _is_returning_wait_call(node, wrappers):
                continue
            names = _bound_names(node, facts.parents)
            if names is None:
                if _value_goes_unused(node, facts.parents):
                    lines.append(node.lineno)
            elif names == {"_"} or not _is_read_after(scope, names, node,
                                                      facts.parents):
                lines.append(node.lineno)
    return lines


def _returns_false_value(func, known):
    """True when @func hands a false value back at its deadline: it returns a
    constant False, or returns the call of a wait of @known, or returns True
    when the event came and a computed value (the last look at it) when the
    time ran out."""
    returned = [n.value for n in _own_nodes(func)
                if isinstance(n, ast.Return) and n.value is not None]
    says_true = any(isinstance(v, ast.Constant) and v.value is True
                    for v in returned)
    for value in returned:
        if isinstance(value, ast.Constant) and value.value is False:
            return True
        if isinstance(value, ast.Call) and _called_name(value) in known:
            return True
        if says_true and isinstance(value, ast.Call):
            return True
    return False


def _waits_in(func, waits):
    """True when @func loops or calls a wait of @waits: a function that waits
    (as against one that only says how long, wait_deadline)."""
    return any(isinstance(n, (ast.While, ast.For))
               or (isinstance(n, ast.Call) and _called_name(n) in waits)
               for n in _own_nodes(func))


def _returning_waits(source):
    """The module-level waits of the owner @source that return a false value
    at their deadline: a function named wait_*, holds_* or *_until that waits
    and returns False, or returns the call of one that does, or returns True
    and else a computed value, to a fixed point."""
    funcs = [f for f in ast.parse(source).body
             if isinstance(f, ast.FunctionDef)
             and (f.name.startswith(("wait_", "holds_"))
                  or f.name.endswith("_until"))]
    waiting = set()
    changed = True
    while changed:
        changed = False
        for func in funcs:
            if func.name not in waiting and _waits_in(func, waiting):
                waiting.add(func.name)
                changed = True
    returning = set()
    changed = True
    while changed:
        changed = False
        for func in funcs:
            if (func.name in waiting and func.name not in returning
                    and _returns_false_value(func, returning)):
                returning.add(func.name)
                changed = True
    return returning


# Rule WK: a wait for the line that says a box is open, then a key, with no
# wait for the box to settle between them.  The open line is written before
# the question settles and a key sent in between is dropped, correctly: it
# was typed before the question.  The settle waits are wpe_driver.wait_box_keys
# (or a wait on a line of gui_owner's vocabulary).
#
# A site is read in one function (each function at any depth, the module, each
# class body, through _own_nodes) in source order:
#   1  a wait (a call whose name holds "wait", or trace_order) whose arguments
#      hold an open line: a string `changeset n=...` or `box <what> open`, or
#      a name or module attribute bound to one at the top of a file of the tree
#      (a tuple of lines too: the REVIEW_OPENED of a review that may be empty);
#   2  later, a key: a call of a method that types (KEY_METHODS) or of a
#      function of the tree that calls one, to a fixed point, or a `yield` (a
#      fixture hands the session to keys it cannot see);
#   3  no settle wait between: a call of wait_box_keys, or a wait whose
#      arguments hold a settle line (`changeset review settled`,
#      `box <what> settled`, `ask <what> dropped=`; a name may hold spaces) or
#      call box_settled or asked; or a call of a function of the tree that
#      holds such a wait, by its plain name (to a fixed point).
# Limits: a needle built at run time; a key typed by another function than the
# one that waited (a callback handed to a helper); a function of the tree
# called by a name that another function shares.
KEY_METHODS = ("burst", "key", "key_at_his_pace", "paste", "paste_all")
SEND_READING = "send_reading"   # the driver's write that reads meanwhile: (fd, data, the reader)
# A question's name may hold spaces ("error box"), so the names are `.+`.
OPEN_LINE = re.compile(r"changeset n=|box .+? open\b")
SETTLE_LINE = re.compile(r"changeset review settled|box .+ settled|ask .+ dropped=")
SETTLE_CALLS = ("wait_box_keys", "box_settled", "asked")
TYPING_DRIVER = os.path.join("tests", "wpe_driver.py")


def _constant_strings(value):
    """The strings of a constant: a str, or a tuple, list or set of them."""
    if isinstance(value, ast.Constant) and isinstance(value.value, str):
        return [value.value]
    if isinstance(value, (ast.Tuple, ast.List, ast.Set)):
        return [e.value for e in value.elts
                if isinstance(e, ast.Constant) and isinstance(e.value, str)]
    return []


def _module_constants(tree):
    """{name: [strings]} of the top-level `NAME = <str or tuple of str>`."""
    found = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 \
                and isinstance(node.targets[0], ast.Name):
            strings = _constant_strings(node.value)
            if strings:
                found[node.targets[0].id] = strings
    return found


def _session_functions(source):
    """The methods of class WpeSession in @source, those of its bases of the
    same file included."""
    classes = {cls.name: cls for cls in ast.parse(source).body
               if isinstance(cls, ast.ClassDef)}
    session = classes.get("WpeSession")
    if session is None:
        return []
    bases = [classes[b.id] for b in session.bases
             if isinstance(b, ast.Name) and b.id in classes]
    return [func for cls in [session] + bases for func in cls.body
            if isinstance(func, ast.FunctionDef)]


def _names_an_attribute(func, wanted):
    """True when the body of @func reads an attribute whose name is in @wanted."""
    return any(isinstance(n, ast.Attribute) and n.attr in wanted
               for n in _walked(func))


def _is_terminal_write(call):
    """True for a call of a write method, or of the driver's send_reading."""
    if isinstance(call.func, ast.Attribute):
        return call.func.attr == "write"
    return _called_name(call) == SEND_READING


def _writes_to_the_editor(func):
    """True when the body of @func calls a write with self.input_fd."""
    return any(isinstance(n, ast.Call) and _is_terminal_write(n)
               and any(isinstance(a, ast.Attribute) and a.attr == "input_fd" for a in n.args)
               for n in _walked(func))


def _typing_methods(source):
    """The public methods of class WpeSession in @source that write to
    self.input_fd, by themselves or through a private method that does: the
    calls that type into the editor."""
    funcs = _session_functions(source)
    writers = {f.name for f in funcs
               if f.name.startswith("_") and not f.name.startswith("__")
               and _writes_to_the_editor(f)}
    return tuple(sorted(f.name for f in funcs
                        if not f.name.startswith("_")
                        and _names_an_attribute(f, writers | {"input_fd"})))


def _calls_a_key(func, keyers):
    """True when @func's own nodes type a key (a call of a method of
    KEY_METHODS) or call, by its plain name, a function of @keyers."""
    return any(_is_key_call(node, keyers) for node in _own_nodes(func))


def _is_key_call(node, keyers):
    """True for a call that types: a method of KEY_METHODS, or a function of
    the tree by its plain name (a method of another class is not one)."""
    if not isinstance(node, ast.Call):
        return False
    if isinstance(node.func, ast.Attribute):
        return node.func.attr in KEY_METHODS
    return _called_name(node) in keyers


def _key_functions(files):
    """The names of the functions of the tree that type a key, to a fixed
    point: one that calls a typing method, or one that calls such a function."""
    keyers = set()
    changed = True
    while changed:
        changed = False
        for facts in files.values():
            for scope in facts.tree.body:
                if isinstance(scope, (ast.FunctionDef, ast.AsyncFunctionDef)) \
                        and scope.name not in keyers \
                        and _calls_a_key(scope, keyers):
                    keyers.add(scope.name)
                    changed = True
    return keyers


def _settle_functions(files, constants, by_stem):
    """The names of the functions of the tree that wait for a box to settle,
    to a fixed point: one whose own nodes hold a settle wait, or call such a
    function by its plain name.  A row may call it where it would write the
    wait."""
    settlers = set()
    known = {rel: _imported_constants(facts, constants, by_stem)
             for rel, facts in files.items()}
    changed = True
    while changed:
        changed = False
        for rel, facts in files.items():
            for scope in facts.tree.body:
                if isinstance(scope, (ast.FunctionDef, ast.AsyncFunctionDef)) \
                        and scope.name not in settlers \
                        and any(_is_settle_wait(n, known[rel], settlers)
                                for n in _own_nodes(scope)):
                    settlers.add(scope.name)
                    changed = True
    return settlers


def _box_index(files, by_stem):
    """What rule WK needs of the whole tree: ({rel: {name: [strings]}} of the
    top-level constants, the names of the functions that type a key, the names
    of the functions that wait for a settle)."""
    constants = {rel: _module_constants(facts.tree) for rel, facts in files.items()}
    return (constants, _key_functions(files),
            _settle_functions(files, constants, by_stem))


def _imported_constants(facts, constants, by_stem):
    """{name as the file spells it: [strings]}: its own top-level constants,
    those it imports by `from m import NAME`, and `alias.NAME` for a module it
    imports as a name (the key is "alias.NAME")."""
    known = dict(constants.get(facts.rel, {}))
    for node in _walked(facts.tree):
        if isinstance(node, ast.ImportFrom):
            stem = (node.module or "").split(".")[-1]
            for alias in node.names:
                local = alias.asname or alias.name
                for rel in by_stem.get(stem, ()):
                    if alias.name in constants.get(rel, {}):
                        known[local] = constants[rel][alias.name]
                for rel in by_stem.get(alias.name, ()):
                    for name, strings in constants.get(rel, {}).items():
                        known["%s.%s" % (local, name)] = strings
        elif isinstance(node, ast.Import):
            for alias in node.names:
                local = alias.asname or alias.name
                for rel in by_stem.get(alias.name.split(".")[-1], ()):
                    for name, strings in constants.get(rel, {}).items():
                        known["%s.%s" % (local, name)] = strings
    return known


def _strings_in(node, known):
    """Every string a node's subtree holds, a name or `module.NAME` that the
    file binds to a constant counted as its strings."""
    found = []
    for sub in _walked(node):
        if isinstance(sub, ast.Constant) and isinstance(sub.value, str):
            found.append(sub.value)
        elif isinstance(sub, ast.Name) and sub.id in known:
            found.extend(known[sub.id])
        elif isinstance(sub, ast.Attribute) and isinstance(sub.value, ast.Name):
            found.extend(known.get("%s.%s" % (sub.value.id, sub.attr), ()))
    return found


def _is_wait_call(node):
    """True for a call of a wait: a name that holds "wait", or trace_order."""
    if not isinstance(node, ast.Call):
        return False
    name = _called_name(node)
    return bool(name) and ("wait" in name.lower() or name == "trace_order")


def _calls_named(node, names):
    """True when @node's subtree calls one of @names."""
    return any(isinstance(sub, ast.Call) and _called_name(sub) in names
               for sub in _walked(node))


def _is_settle_wait(node, known, settlers=frozenset()):
    """True for a wait that ends on a settle line (rule WK, step 3), or for a
    call, by its plain name, of a function of the tree that holds one."""
    if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) \
            and node.func.id in settlers:
        return True
    if not _is_wait_call(node):
        return False
    if _called_name(node) in SETTLE_CALLS or _calls_named(node, SETTLE_CALLS):
        return True
    return any(SETTLE_LINE.fullmatch(s) for s in _strings_in(node, known))


def _is_open_wait(node, known, settlers=frozenset()):
    """True for a wait whose arguments hold an open line (rule WK, step 1)."""
    if not _is_wait_call(node) or _is_settle_wait(node, known, settlers):
        return False
    return any(OPEN_LINE.match(s) for s in _strings_in(node, known))


def _position(node):
    return (node.lineno, node.col_offset)


def _box_key_sites(facts, constants, keyers, settlers, by_stem):
    """The lines of the waits of @facts that end on an open line and are
    followed by a key before any settle wait (rule WK)."""
    known = _imported_constants(facts, constants, by_stem)
    lines = []
    for scope in _statement_scopes(facts.tree):
        nodes = [n for n in _own_nodes(scope) if hasattr(n, "lineno")]
        opens = [n for n in nodes if _is_open_wait(n, known, settlers)]
        if not opens:
            continue
        settles = [_position(n) for n in nodes
                   if _is_settle_wait(n, known, settlers)]
        keys = [_position(n) for n in nodes
                if isinstance(n, (ast.Yield, ast.YieldFrom))
                or _is_key_call(n, keyers)]
        for wait in opens:
            at = _position(wait)
            later = [k for k in keys if k > at]
            if later and not any(at < s < min(later) for s in settles):
                lines.append(wait.lineno)
    return lines


# Rule WN: a wait whose needle is a line the waiting box writes itself.
# Since a slow command makes the editor open a box ("changeset round wait
# open after=...", "changeset round wait ignored=...", "keys hold round-wait
# ..."), a row that waits for a bare family word ("changeset") takes the
# box's line for the event it wanted and types its answer under the review.
# A needle is a site when a line of the box starts with it, or holds it and
# is more than one word, and it has at least WAIT_NEEDLE_MIN characters.  The wait is a call
# whose name holds "wait" (or a returning wait, or trace_order) and the test
# of a `while`; the needle is any string the call's arguments hold, a name
# bound to a constant of the tree counted as its strings.  The lines come
# from the product: the families' words are the initialisers of
# WpeAiWaitWords in we_ai_ws.c (the trace prefix and the hold name), and the
# shapes of the lines are the trace formats of we_ai_wait.c and the hold's
# line of we_paint.c.  Nothing is listed here; the self-test fails when the
# derivation is empty or misses a family of the source.
# Limits: a needle built at run time; a wait on the screen's words (the box's
# title and body are not in the vocabulary, only its trace lines).
WAIT_NEEDLE_MIN = 4
FAMILY_SOURCE = "we_ai_ws.c"
BOX_LINE_SOURCES = ("we_ai_wait.c",)
HOLD_LINE_SOURCE = "we_paint.c"
_WORDS_DECL = re.compile(r"WpeAiWaitWords\s+(\w+)(?:\[\])?\s*=\s*\{.*?\n\};", re.S)
_WORDS_ENTRY = re.compile(r"\{([^{}]*)\}")
_C_TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|\w+')
_C_DEFINE = re.compile(r'^#define\s+(\w+)\s+("(?:[^"\\]|\\.)*")', re.M)
_WORDS_FIELDS = 6
_WORDS_TRACE = 4
_WORDS_HOLD = 5
_FORMAT_ARG = re.compile(r"%[-+ #0-9.]*l*[a-zA-Z]")
_LOOK_MARK = re.compile(r"/\*\s*WPE_CONTAIN_LOOK_\w+\s*\*/")


def _read_text(root, rel):
    """The text of @root/@rel, or "" when it is not there."""
    try:
        with open(os.path.join(root, rel), encoding="utf-8",
                  errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def _c_value(token, defines):
    """The string a C token stands for: a literal, or a #define of one."""
    if token.startswith('"'):
        return token[1:-1]
    return defines.get(token)


def box_families(source):
    """[(name, trace prefix, hold name)] of the WpeAiWaitWords the C @source
    holds: the initialisers (a single one, or each row of an array) and the
    fields a function sets (`out->trace = NAME`)."""
    defines = {name: lit[1:-1] for name, lit in _C_DEFINE.findall(source)}
    text = C_COMMENT.sub(_blank, source)
    found = []
    for decl in _WORDS_DECL.finditer(text):
        for number, entry in enumerate(_WORDS_ENTRY.findall(decl.group(0))):
            tokens = _C_TOKEN.findall(entry)
            if len(tokens) != _WORDS_FIELDS:
                continue
            trace = _c_value(tokens[_WORDS_TRACE], defines)
            hold = _c_value(tokens[_WORDS_HOLD], defines)
            if trace and hold:
                found.append(("%s#%d" % (decl.group(1), number), trace, hold))
    set_trace = re.search(r"->trace\s*=\s*(\w+|\"[^\"]*\")", text)
    set_hold = re.search(r"->hold\s*=\s*(\w+|\"[^\"]*\")", text)
    if set_trace and set_hold:
        trace = _c_value(set_trace.group(1), defines)
        hold = _c_value(set_hold.group(1), defines)
        if trace and hold:
            found.append(("hooks", trace, hold))
    return found


def _line_suffixes(source, lead):
    """The text after the leading `%s` of each trace format of the C @source
    that starts with @lead and a `%s`, the other conversions as "0"."""
    text = C_COMMENT.sub(_blank, source)
    found = []
    for fmt in re.findall(r'wpe_(?:ai|paint)_trace\(\s*"([^"]*)"', text):
        if fmt.startswith(lead + "%s"):
            found.append(_FORMAT_ARG.sub("0", fmt[len(lead) + 2:]))
    return found


def box_lines(root):
    """The lines a waiting box writes, from the product at @root: for every
    family of we_ai_ws.c, each trace format of we_ai_wait.c with the family's
    trace prefix, and the hold's line of we_paint.c with its hold name."""
    families = box_families(_read_text(root, FAMILY_SOURCE))
    suffixes = []
    for rel in BOX_LINE_SOURCES:
        suffixes.extend(_line_suffixes(_read_text(root, rel), ""))
    held = _line_suffixes(_read_text(root, HOLD_LINE_SOURCE), "keys hold ")
    lines = set()
    for _name, trace, hold in families:
        lines.update("%s%s" % (trace, tail) for tail in suffixes)
        lines.update("keys hold %s%s" % (hold, tail) for tail in held)
    return sorted(lines)


def _needle_matches(needle, lines):
    """True when a line of the box starts with @needle, or holds it and the
    needle is more than one word.  The needle is long enough to name
    something (a letter or two is a key or a word of a screen, not a trace
    line), and one word that is no start of a line ("wait", "open") is a
    word of anything."""
    if len(needle) < WAIT_NEEDLE_MIN:
        return False
    if any(line.startswith(needle) for line in lines):
        return True
    return " " in needle.strip() and any(needle in line for line in lines)


def _is_needle_wait(node):
    """True for a call of a wait: a name that holds "wait", a returning wait,
    or trace_order."""
    if isinstance(node, ast.Call):
        name = _called_name(node)
        return bool(name) and ("wait" in name.lower() or name == "trace_order"
                               or name in RETURNING_WAITS)
    return False


NEEDLE_METHODS = ("startswith", "endswith", "find", "count", "index")
NEEDLE_COMPARES = (ast.In, ast.NotIn, ast.Eq, ast.NotEq)


def _loop_needle_strings(loop, known):
    """The strings a `while` loop uses as a needle: an operand of `in`,
    `not in`, `==` or `!=`, the argument of .startswith/.endswith/.find/
    .count/.index, or an argument of a wait.  A string that is only appended
    to a list, or printed, is not one."""
    found = []
    for sub in _walked(loop):
        if isinstance(sub, ast.Compare) and any(isinstance(op, NEEDLE_COMPARES) for op in sub.ops):
            found.extend(_strings_in(sub, known))
        elif isinstance(sub, ast.Call) and (_is_needle_wait(sub) or (
                isinstance(sub.func, ast.Attribute) and sub.func.attr in NEEDLE_METHODS)):
            for arg in list(sub.args) + [k.value for k in sub.keywords]:
                found.extend(_strings_in(arg, known))
    return found


def _box_needle_sites(facts, known, lines):
    """The lines of the waits of @facts that have a needle that a line of the
    box satisfies (rule WN)."""
    sites = []
    for node in _walked(facts.tree):
        if _is_needle_wait(node):
            strings = _strings_in(node, known)
        elif isinstance(node, ast.While):
            strings = _loop_needle_strings(node, known)
        else:
            continue
        if any(_needle_matches(s, lines) for s in strings):
            sites.append(node.lineno)
    return sites


# Rule WN, the second kind of site: a wait_trace whose needle is the shared
# start of more than one line of the product.  The editor writes the lines of
# one action under one word ("changeset commit verify same", "... applied hook
# changes n=1", "... end"); a row that waits for the word reads the result of
# the action on the first of them, long before the last.  The needle must be
# one full trace format, or the start of at most one.
# The needles kept: each is one line per way an event can end, and the row
# waits for whichever comes, so the lines are alternatives and not steps.
PREFIX_ALTERNATIVES = {
    "checkpoint refused": "one line per reason a checkpoint is refused",
}
_TRACE_CALL = re.compile(
    r'wpe_(?:ai|paint|ui|buffer)_trace\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)')


def product_trace_formats(root):
    """The sorted distinct trace formats of the top-level *.c of @root that
    are written through wpe_ai_trace, wpe_paint_trace, wpe_ui_trace and
    wpe_buffer_trace (the writers of the one trace file the rows read), every
    conversion written "@" and adjacent literals joined.  Other writers of
    that file (a module's own trace function) and the box's wait lines
    ("%s wait open after=") are not read."""
    formats = set()
    for name in sorted(os.listdir(root)):
        if not name.endswith(".c"):
            continue
        text = C_COMMENT.sub(_blank, _read_text(root, name))
        for call in _TRACE_CALL.finditer(text):
            parts = re.findall(r'"((?:[^"\\]|\\.)*)"', call.group(1))
            formats.add(_FORMAT_ARG.sub("@", "".join(parts)))
    return sorted(formats)


def _shared_prefix(needle, formats):
    """True when @needle starts more than one of @formats and is the whole of
    none of them but possibly one: it is the shared start of a run of lines."""
    if len(needle) < WAIT_NEEDLE_MIN or needle in PREFIX_ALTERNATIVES:
        return False
    longer = [f for f in formats if f.startswith(needle) and f != needle]
    return len(longer) > 1


def _prefix_needle_sites(facts, known, formats):
    """The lines of the wait_trace calls of @facts whose needle is the shared
    start of more than one trace format of the product (rule WN)."""
    sites = []
    for node in _walked(facts.tree):
        if not (isinstance(node, ast.Call) and _called_name(node) == "wait_trace"):
            continue
        needle = None
        if len(node.args) > 2:
            needle = node.args[2]
        for keyword in node.keywords:
            if keyword.arg == "needle":
                needle = keyword.value
        if needle is not None and any(
                _shared_prefix(s, formats) for s in _strings_in(needle, known)):
            sites.append(node.lineno)
    return sites


BOX_FAMILY_FIELDS = ("trace", "hold")


def _is_str_constant(node):
    return isinstance(node, ast.Constant) and isinstance(node.value, str)


def _boxfamily_calls(text):
    """([(trace, hold)], [problem]) of the BoxFamily calls in the Python
    @text, their arguments read positionally or by keyword.  A call whose
    arguments are not exactly the two string constants is a problem."""
    named, problems = [], []
    for node in _walked(ast.parse(text)):
        if not (isinstance(node, ast.Call) and _called_name(node) == "BoxFamily"):
            continue
        values = dict(zip(BOX_FAMILY_FIELDS, node.args))
        values.update({k.arg: k.value for k in node.keywords if k.arg})
        ok = (len(node.args) + len(node.keywords) == len(BOX_FAMILY_FIELDS)
              and set(values) == set(BOX_FAMILY_FIELDS)
              and all(_is_str_constant(v) for v in values.values()))
        if ok:
            named.append(tuple(values[f].value for f in BOX_FAMILY_FIELDS))
        else:
            problems.append("BoxFamily at line %d is not two string constants "
                            "(trace, hold)" % node.lineno)
    return named, problems


def _owner_family_problems_of(text, families):
    """What is wrong with the BoxFamily values in @text (the words a row
    names a box by): none, an argument that is not a string constant, or one
    that is no family of the product (@families, box_families' answer)."""
    named, problems = _boxfamily_calls(text)
    known = {(trace, hold) for _name, trace, hold in families}
    if not named and not problems:
        problems.append("gui_owner.py names no BoxFamily")
    for trace, hold in named:
        if (trace, hold) not in known:
            problems.append("gui_owner.py BoxFamily(%r, %r) is no family of %s"
                            % (trace, hold, FAMILY_SOURCE))
    for trace, hold in sorted(known - set(named)):
        problems.append("the family (%r, %r) of %s is no BoxFamily of gui_owner.py"
                        % (trace, hold, FAMILY_SOURCE))
    return problems


def _owner_family_problems(root, families):
    """_owner_family_problems_of for tests/gui_owner.py at @root."""
    return _owner_family_problems_of(
        _read_text(root, os.path.join("tests", "gui_owner.py")), families)


# Rule WN, the owner's families: a keyword form with a wrong hold name, and
# one with a name that is not a constant, are named; both forms of a right
# family are not.
OWNER_FAMILY_CANARIES = (
    ('X = BoxFamily(trace="changeset round", hold="wrong-wait")\n', True),
    ('X = BoxFamily("changeset round", hold="wrong-wait")\n', True),
    ('X = BoxFamily("changeset round", HOLD)\n', True),
    ('X = BoxFamily(hold="round-wait", trace="changeset round")\n', False),
    ('X = BoxFamily("changeset round", "round-wait")\n', False),
)


def _owner_family_canaries_ok():
    """True when OWNER_FAMILY_CANARIES are named or not as listed."""
    families = [("round", "changeset round", "round-wait")]
    ok = True
    for text, red in OWNER_FAMILY_CANARIES:
        named = bool(_owner_family_problems_of(text, families))
        if named != red:
            sys.stderr.write("check_test_waits: owner family canary %r %s\n"
                             % (text.strip(), "not named" if red else "named"))
            ok = False
    # A family of the product that the owner has no BoxFamily for is named (a
    # row could not hold it); the owner that has both is not.
    two = families + [("revert", "changeset revert", "revert-wait")]
    for text, red in ((OWNER_FAMILY_CANARIES[-1][0], True),
                      (OWNER_FAMILY_CANARIES[-1][0]
                       + 'Y = BoxFamily("changeset revert", "revert-wait")\n', False)):
        named = bool(_owner_family_problems_of(text, two))
        if named != red:
            sys.stderr.write("check_test_waits: owner missing-family canary %s\n"
                             % ("not named" if red else "named"))
            ok = False
    return ok


def _needle_vocabulary_problems(root):
    """What is wrong with the vocabulary derived from the product at @root:
    nothing derived, a family of the source that is missing, a missing shape
    of line."""
    source = _read_text(root, FAMILY_SOURCE)
    problems = []
    families = box_families(source)
    names = {name.split("#")[0] for name, _t, _h in families}
    if not families or not box_lines(root):
        problems.append("derived no box line from %s and %s"
                        % (FAMILY_SOURCE, ", ".join(BOX_LINE_SOURCES)))
    for declared in set(re.findall(r"WpeAiWaitWords\s+(\w+)(?:\[\])?\s*=", source)):
        if declared not in names:
            problems.append("family %s of %s is not in the vocabulary"
                            % (declared, FAMILY_SOURCE))
    looks = len(_LOOK_MARK.findall(source))
    have = len([n for n, _t, _h in families if n.startswith("ws_look_words#")])
    if looks != have:
        problems.append("%d look families in %s, the vocabulary has %d"
                        % (looks, FAMILY_SOURCE, have))
    if "hooks" not in names:
        problems.append("the hooks' family of %s is not in the vocabulary"
                        % FAMILY_SOURCE)
    problems.extend(_owner_family_problems(root, families))
    for rel in BOX_LINE_SOURCES:
        if not _line_suffixes(_read_text(root, rel), ""):
            problems.append("no `%%s ...` trace format found in %s" % rel)
    if not _line_suffixes(_read_text(root, HOLD_LINE_SOURCE), "keys hold "):
        problems.append("no `keys hold %%s` trace format found in %s"
                        % HOLD_LINE_SOURCE)
    return problems


def _needle_vocabulary_ok():
    """True when the vocabulary derived from the product is whole."""
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    problems = _needle_vocabulary_problems(root)
    for text in problems:
        sys.stderr.write("check_test_waits: rule %s vocabulary: %s\n"
                         % (RULE_WAIT_NEEDLE, text))
    return not problems


# Rule WN: the first group is named for WN; the second is clean.
NEEDLE_CANARIES = {
    "wn_bare.py": ('def f(s, trace):\n'
                   '    assert wait_trace(s, trace, "changeset", 60)\n', RULE_WAIT_NEEDLE),
    "wn_lambda.py": ('def f(s, trace):\n'
                     '    assert wait_until(s, lambda: "changeset" in text(trace), 60)\n',
                     RULE_WAIT_NEEDLE),
    "wn_stage.py": ('def f(s, trace):\n'
                    '    assert wait_trace(s, trace, "changeset stage", 60)\n',
                    RULE_WAIT_NEEDLE),
    "wn_wait_line.py": ('def f(s, trace):\n'
                        '    assert wait_trace(s, trace, "changeset round wait", 60)\n',
                        RULE_WAIT_NEEDLE),
    "wn_look.py": ('def f(s, trace):\n'
                   '    assert wait_trace(s, trace, "look before wait open", 60)\n',
                   RULE_WAIT_NEEDLE),
    "wn_hold.py": ('def f(s, trace):\n'
                   '    assert wait_trace(s, trace, "keys hold round-wait", 60)\n',
                   RULE_WAIT_NEEDLE),
    "wn_name.py": ('FAMILY = "changeset revert"\n'
                   'def f(s, trace):\n'
                   '    assert wait_trace(s, trace, FAMILY, 60)\n', RULE_WAIT_NEEDLE),
    "wn_while.py": ('def f(s, trace):\n'
                    '    while "changeset" not in text(trace):\n'
                    '        pass\n', RULE_WAIT_NEEDLE),
    "wn_shared_start.py": ('def f(s, trace):\n'
                           '    assert wait_trace(s, trace, "changeset commit", 30)\n',
                           RULE_WAIT_NEEDLE),
    "wn_shared_start_name.py": ('ENDS = "changeset commit"\n'
                                'def f(s, trace):\n'
                                '    assert wait_trace(s, trace, needle=ENDS, tmo=30)\n',
                                RULE_WAIT_NEEDLE),
    "nown_last_line.py": ('def f(s, trace):\n'
                          '    assert wait_trace(s, trace, "changeset commit end", 30)\n'
                          '    assert wait_trace(s, trace, "changeset commit applied hook changes n=", 30)\n'
                          '    assert wait_trace(s, trace, "changeset empty", 30)\n'
                          '    assert wait_trace(s, trace, "checkpoint refused", 30)\n',
                          None),
    "nown_loop_append.py": ('def f(s, events):\n'
                            '    while s.alive():\n'
                            '        events.append("changeset")\n'
                            '        if len(events) == 3:\n'
                            '            break\n', None),
    "nown_opened.py": ('def f(s, trace):\n'
                       '    assert wait_until(s, lambda: gui_owner.review_opened(text(trace)), 60)\n'
                       '    assert wait_trace(s, trace, gui_owner.REVIEW_OPENED, 60)\n', None),
    "nown_review_lines.py": ('def f(s, trace):\n'
                             '    assert wait_trace(s, trace, "changeset n=", 60)\n'
                             '    assert wait_trace(s, trace, "changeset empty", 60)\n'
                             '    assert wait_trace(s, trace, "changeset revert all failed=", 60)\n'
                             '    assert wait_trace(s, trace, "changeset review settled", 60)\n',
                             None),
    "nown_other_text.py": ('def f(s, trace):\n'
                           '    assert wait_trace(s, trace, "policy set edits", 60)\n'
                           '    assert text(trace).count("changeset") == 1\n', None),
}


# ---- Rule WL: the loop is the unit ---------------------------------------
#
# Outside the two owners no loop waits: a row states the event and its
# seconds and the owner runs the loop.  A loop is a site when (L1 or L2) and
# not L3.
#   L1  its `while` test, or a condition one of its exits sits under, reads a
#       clock: a clock reference, a name set from one, or a call of a function
#       of the tree that returns one (to a fixed point, nested functions too).
#       A select with the constant 0 is a look and reads none.
#   L2  it leaves on a state and lets time pass on a path that reaches its next
#       turn.  Only a `while`, or a `for` over range / count / repeat, turns
#       on time; a `for` over a collection is a data loop, and the iterator of
#       a `for` is evaluated once, so it is not a turn.  Time passes in a
#       clock sleep, a select or poll with a timeout that is not the constant
#       0, a read primitive, a call with a keyword timeout, tmo, drain or
#       delay that is not 0, an owner wait, a delay helper, a call of a function
#       of the tree that does one of these, and a method of the driver whose
#       signature has such a parameter with a default that is not 0 (the
#       tables are read from the signatures, never written twice).  It leaves
#       on a state also when an exit sits in a `try` whose handler goes on
#       (`p.wait(timeout=1)` retried under `except TimeoutExpired`).
#   L3  an act loop is not a wait: a loop that is not L1 and sends a key,
#       with a non-empty key argument, on every path of its turn (page up
#       until the top shows).  Its settle is the key's own delay.
# The loops that are kept (WL_KEEPS) are checked instead of counted: a loop
# beyond the count, and an end that does not come as the reason says, are
# sites; a name with no loop left is rule WLK.
TIME_PARAMS = ("delay", "drain", "seconds", "timeout", "tmo")
# Waits the owners are given to carry the shapes the sweep moves onto.
WATCH_WAITS = ("read_for", "watch_for")
# Owner calls that compute a time and let none pass.
NOT_TIME_WAITS = ("wait_deadline",)
TURN_ITERATORS = ("range", "count", "repeat", "cycle")
# The session classes of the model drivers: their public typing methods and
# their time parameters are read from these, as WpeSession's are.
MODEL_DRIVERS = ((os.path.join("tests", "edit_model", "oracle.py"), "EditSession"),
                 (os.path.join("tests", "edit_model", "gui_session.py"),
                  "GuiEditSession"))
MODEL_TYPING = ("send",)
MODEL_WRITES = ("key_now", "type_now", "write")
KEEP_DRIVER = "driver"
KEEP_TOOL = "tool, real seconds"
# The loops that stay outside the owners, per file: (reason, loops, why).
#   driver  a pty and a dump pipe read in one select that wakes on data; the
#           end comes through gui_owner.scaled in the loop's own function
#   tool    a CI tool that cuts a job at a real deadline; no scale in the end
# The count may only fall.  A loop beyond it, and an end that does not come
# as the reason says, are sites.
WL_KEEPS = {
    os.path.join("tests", "edit_model", "oracle.py"): (
        KEEP_DRIVER, 3, "the model driver's own select on the pty and the dump "
        "pipe: it wakes on data and measures the editor's answer time"),
    os.path.join("tests", "harness", "job_cut.py"): (
        KEEP_TOOL, 2, "cuts a job at the runner's real deadline, with one "
        "select on its pipes (wait_for_end_or_deadline), and ends what is "
        "left of it within a real bound (kill_the_group)"),
}
LOOP_CLOCK, LOOP_STATE, LOOP_ACT = "L1", "L2", "act"
_DRIVER_TABLES = []


def _is_zero(node):
    """True for the constant 0 (an int or a float, not False)."""
    return (isinstance(node, ast.Constant) and not isinstance(node.value, bool)
            and isinstance(node.value, (int, float)) and node.value == 0)


def _time_entries(func):
    """[(parameter, position after self, default or None)] of @func for the
    parameters named in TIME_PARAMS."""
    args = func.args
    positional = list(args.posonlyargs) + list(args.args)
    first = 1 if positional and positional[0].arg in ("self", "cls") else 0
    defaults = [None] * (len(positional) - len(args.defaults)) + list(args.defaults)
    entries = [(arg.arg, index - first, defaults[index])
               for index, arg in enumerate(positional) if arg.arg in TIME_PARAMS]
    entries.extend((arg.arg, None, default)
                   for arg, default in zip(args.kwonlyargs, args.kw_defaults)
                   if arg.arg in TIME_PARAMS)
    return entries


def _class_methods(source, classname):
    """The public methods (FunctionDef) of class @classname in @source."""
    for cls in ast.parse(source).body:
        if isinstance(cls, ast.ClassDef) and cls.name == classname:
            return [f for f in cls.body if isinstance(f, ast.FunctionDef)
                    and not f.name.startswith("_")]
    return []


def _method_time_table(source, classname):
    """{public method of @classname: [time entries]}, for the methods that
    take a time parameter."""
    table = {}
    for func in _class_methods(source, classname):
        entries = _time_entries(func)
        if entries:
            table[func.name] = entries
    return table


def _model_typing_methods(source, classname):
    """The public methods of the model driver class @classname that write to
    the editor (a call of MODEL_WRITES), or call a method of the class that
    does, to a fixed point."""
    methods = []
    for cls in ast.parse(source).body:
        if isinstance(cls, ast.ClassDef) and cls.name == classname:
            methods = [f for f in cls.body if isinstance(f, ast.FunctionDef)]
    writers = {f.name for f in methods
               if any(isinstance(n, ast.Call) and _called_name(n) in MODEL_WRITES
                      for n in _walked(f))}
    changed = True
    while changed:
        changed = False
        for func in methods:
            if func.name not in writers and any(
                    isinstance(n, ast.Call) and _called_name(n) in writers
                    for n in _walked(func)):
                writers.add(func.name)
                changed = True
    return tuple(sorted(f.name for f in methods
                        if f.name in writers and not f.name.startswith("_")))


def _driver_source(here, rel):
    path = os.path.join(here, os.path.relpath(rel, "tests"))
    if not os.path.exists(path):
        return ""
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def _driver_tables():
    """({method: [time entries]}, typing method names) of the drivers read
    from the files next to this one: WpeSession's, and the model drivers'."""
    if _DRIVER_TABLES:
        return _DRIVER_TABLES[0]
    here = os.path.dirname(os.path.abspath(__file__))
    methods = {}
    typing = set(KEY_METHODS)
    sources = [(TYPING_DRIVER, "WpeSession")] + list(MODEL_DRIVERS)
    for rel, classname in sources:
        text = _driver_source(here, rel)
        if not text:
            continue
        for name, entries in _method_time_table(text, classname).items():
            methods.setdefault(name, []).extend(entries)
        if classname != "WpeSession":
            typing.update(_model_typing_methods(text, classname))
    _DRIVER_TABLES.append((methods, frozenset(typing)))
    return _DRIVER_TABLES[0]


def _passed_argument(call, param, position):
    """The node a call passes for @param (by keyword, or at @position), or
    None when it passes none."""
    for keyword in call.keywords:
        if keyword.arg == param:
            return keyword.value
    if position is not None and position < len(call.args) \
            and not any(isinstance(a, ast.Starred) for a in call.args[:position + 1]):
        return call.args[position]
    return None


def _method_passes_time(call, methods):
    """True for a call of a method of @methods (by attribute name) that lets
    time pass: a time parameter passed as something other than 0, or left out
    with a default that is not 0."""
    if not isinstance(call.func, ast.Attribute):
        return False
    for param, position, default in methods.get(call.func.attr, ()):
        value = _passed_argument(call, param, position)
        if value is None:
            if default is None or not _is_zero(default):
                return True
        elif not _is_zero(value):
            return True
    return False


def _is_select_call(node, facts):
    """True for a select.select call by any alias of the module or function."""
    if not isinstance(node, ast.Call):
        return False
    modules, functions = facts.selects
    func = node.func
    if isinstance(func, ast.Attribute) and func.attr == "select":
        return isinstance(func.value, ast.Name) and func.value.id in modules
    return isinstance(func, ast.Name) and func.id in functions


def _select_timeout(call):
    """The timeout node of a select call, or None for a select that blocks."""
    if len(call.args) >= 4:
        return call.args[3]
    for keyword in call.keywords:
        if keyword.arg == "timeout":
            return keyword.value
    return None


def _waits_on_a_descriptor(call, facts):
    """True for a select or a poll that waits: a timeout that is not the
    constant 0 (a look)."""
    if _is_select_call(call, facts):
        timeout = _select_timeout(call)
    elif isinstance(call.func, ast.Attribute) and call.func.attr == "poll":
        timeout = call.args[0] if call.args else None
        for keyword in call.keywords:
            if keyword.arg == "timeout":
                timeout = keyword.value
    else:
        return False
    return timeout is not None and not _is_zero(timeout)


def _has_time_keyword(call):
    """True when a call passes timeout, tmo, drain or delay as something
    other than the constant 0."""
    return any(k.arg in TIME_PARAMS and not _is_zero(k.value) for k in call.keywords)


def _first_argument_is_zero(call):
    return bool(call.args) and _is_zero(call.args[0])


class _LoopCtx:
    """What the loop rule reads one file with: its facts, the names it calls
    as delay helpers, time passers and clock returners (each as helper_names
    gives them), the typing functions of the tree and the drivers' tables."""

    def __init__(self, facts, delay, passers, returners, keyers):
        self.facts = facts
        self.delay = delay
        self.passers = passers
        self.returners = returners
        self.keyers = keyers
        self.methods, self.typers = _driver_tables()


def _call_passes_time(call, ctx):
    """True when @call lets time pass (rule WL, L2)."""
    facts = ctx.facts
    if _is_clock_sleep(call, facts) or _waits_on_a_descriptor(call, facts):
        return True
    if _is_read_primitive_call(call):
        return not _first_argument_is_zero(call)
    if _has_time_keyword(call):
        return True
    name = _called_name(call)
    if (name in OWNER_WAITS and name not in NOT_TIME_WAITS) or name in WATCH_WAITS:
        return True
    return (_method_passes_time(call, ctx.methods)
            or _is_helper_call(call, ctx.delay) or _is_helper_call(call, ctx.passers))


def _reads_time(node, facts, clock, returners):
    """True when @node reads a clock (a select with the constant 0 is a
    look and reads none), a name of @clock, or calls a clock returner."""
    for sub in _walked(node):
        if isinstance(sub, ast.Call) and _is_select_call(sub, facts):
            timeout = _select_timeout(sub)
            if timeout is not None and not _is_zero(timeout):
                return True
            continue
        if _is_helper_call(sub, returners):
            return True
        if _is_clock_reference(sub, facts.modules, facts.names, facts.selects) \
                and (not isinstance(sub, ast.Call) or _called_name(sub) == "getattr"):
            return True
        if isinstance(sub, ast.Name) and sub.id in clock:
            return True
    return False


def _own_of(scope, kinds):
    """The nodes of @scope's own that are instances of @kinds, kept on the
    node: the fixed points read each function many times."""
    key = "_wl_own_" + "_".join(sorted(k.__name__ for k in kinds))
    cached = getattr(scope, key, None)
    if cached is None:
        cached = [n for n in _own_nodes(scope) if isinstance(n, kinds)]
        setattr(scope, key, cached)
    return cached


def _clock_names(scope, facts, returners, inherited):
    """The names of @scope set from an expression that reads a time (a clock,
    a name of one, a call of a returner), to a fixed point, with @inherited
    from the scopes around it."""
    names = set(inherited)
    assigns = [n for n in _own_of(scope, (ast.Assign,))
               if len(n.targets) == 1 and isinstance(n.targets[0], ast.Name)]
    changed = True
    while changed:
        changed = False
        for node in assigns:
            target = node.targets[0].id
            if target not in names and _reads_time(node.value, facts, names, returners):
                names.add(target)
                changed = True
    return names


def _functions_of(facts):
    """Every function of the file, at any depth, found once."""
    if not hasattr(facts, "functions"):
        facts.functions = [n for n in _walked(facts.tree)
                           if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef))]
    return facts.functions


def _fixed_index(files, by_stem, holds):
    """{rel: names of the functions for which holds(func, facts, names) is
    true}, to a fixed point; `names` is what the file calls by then."""
    index = {rel: set() for rel in files}
    changed = True
    while changed:
        changed = False
        for rel, facts in files.items():
            names = _helper_names(facts, index, by_stem)
            for func in _functions_of(facts):
                if func.name not in index[rel] and holds(func, facts, names):
                    index[rel].add(func.name)
                    changed = True
    return index


class _LoopIndex:
    """The tree-wide tables of rule WL: the delay helpers, the functions that
    let time pass, the functions that return a clock read, the functions that
    type a key, and the file stems."""

    def __init__(self, files, tree_helpers):
        delay_index, self.by_stem = tree_helpers
        self.delay = {rel: _helper_names(f, delay_index, self.by_stem)
                      for rel, f in files.items()}
        self.keyers = _key_functions(files)
        self.passers = _fixed_index(files, self.by_stem, self._passes_time)
        self.returners = _fixed_index(files, self.by_stem, self._returns_a_clock)
        self.files = files

    def context(self, facts):
        """The _LoopCtx of one file."""
        return _LoopCtx(facts, self.delay[facts.rel],
                        _helper_names(facts, self.passers, self.by_stem),
                        _helper_names(facts, self.returners, self.by_stem),
                        self.keyers)

    def _passes_time(self, func, facts, passers):
        ctx = _LoopCtx(facts, self.delay[facts.rel], passers, ((), {}), self.keyers)
        return any(_call_passes_time(n, ctx) for n in _own_of(func, (ast.Call,)))

    def _returns_a_clock(self, func, facts, returners):
        returns = [n for n in _own_of(func, (ast.Return,)) if n.value is not None]
        if not returns:
            return False
        clock = _clock_names(func, facts, returners, frozenset())
        return any(_reads_time(n.value, facts, clock, returners) for n in returns)


def build_loop_index(files, tree_helpers):
    """The tables of rule WL over {rel: _Facts} and helper_index's answer."""
    return _LoopIndex(files, tree_helpers)


def _scope_clock(scope, ctx, cache):
    """The clock names of @scope, with those of the scopes that hold it."""
    if id(scope) in cache:
        return cache[id(scope)]
    node = ctx.facts.parents.get(id(scope))
    while node is not None and not isinstance(node, _STATEMENT_SCOPES):
        node = ctx.facts.parents.get(id(node))
    inherited = _scope_clock(node, ctx, cache) if node is not None else frozenset()
    cache[id(scope)] = _clock_names(scope, ctx.facts, ctx.returners, inherited)
    return cache[id(scope)]


def _turn_nodes(loop):
    """What one turn of @loop does: the test of a while, the body and the
    else, never the iterator of a for (evaluated once) and never a nested
    function."""
    pending = ([loop.test] if isinstance(loop, ast.While) else [])
    pending = pending + list(loop.body) + list(loop.orelse)
    nodes = []
    while pending:
        node = pending.pop()
        if isinstance(node, _SCOPES):
            continue
        nodes.append(node)
        pending.extend(ast.iter_child_nodes(node))
    return nodes


def _nearest_loop(node, parents):
    while node is not None and not isinstance(node, (ast.For, ast.While)):
        node = parents.get(id(node))
    return node


def _ends_the_path(stmt, loop, parents):
    """True when @stmt, standing in a block of @loop, ends the turn: a
    return, a raise, or a break of @loop itself."""
    if isinstance(stmt, (ast.Return, ast.Raise)):
        return True
    return isinstance(stmt, ast.Break) and _nearest_loop(parents.get(id(stmt)), parents) is loop


def _handler_goes_on(try_node):
    """True when an except handler of @try_node does not end in a return,
    raise or break: the path goes on to the next turn after the exception."""
    return any(not (handler.body and isinstance(handler.body[-1],
                                                 (ast.Return, ast.Raise, ast.Break)))
               for handler in try_node.handlers)


def _block_holding(parent, child):
    """The list of statements of @parent that holds @child, or None."""
    for _name, value in ast.iter_fields(parent):
        if isinstance(value, list) and any(item is child for item in value):
            return value
    return None


def _reaches_next_turn(call, loop, parents):
    """True when the path from @call goes on to the next turn of @loop: no
    return, raise or break of the loop stands at or after it in the blocks it
    sits in.  A call in the body of a `try` whose handler goes on does."""
    child = call
    while child is not loop:
        parent = parents.get(id(child))
        if parent is None:
            return True
        skip = isinstance(parent, ast.Try) and any(c is child for c in parent.body) \
            and _handler_goes_on(parent)
        block = _block_holding(parent, child)
        if block is not None and not skip:
            suffix = block[[i for i, s in enumerate(block) if s is child][0]:]
            if any(_ends_the_path(s, loop, parents) for s in suffix):
                return False
        child = parent
    return True


def _has_exit_under_try(loop, parents):
    """True when a break or return of @loop sits in the body of a `try` with
    an except handler: the exception is the state the loop waits on."""
    for node in _turn_nodes(loop):
        if isinstance(node, ast.Try) and node.handlers:
            for stmt in node.body:
                for sub in _walked(stmt):
                    if isinstance(sub, ast.Return) or (
                            isinstance(sub, ast.Break)
                            and _nearest_loop(parents.get(id(sub)), parents) is loop):
                        return True
    return False


def _bounded_by_clock(loop, ctx, clock):
    """Rule WL, L1: the test of a while, or a condition an exit sits under,
    reads a time."""
    facts = ctx.facts
    if isinstance(loop, ast.While) \
            and _reads_time(loop.test, facts, clock, ctx.returners):
        return True
    return any(_reads_time(guard, facts, clock, ctx.returners)
               for guards in _exit_guards(loop) for guard in guards)


def _is_turn_loop(loop):
    """True for the loops that turn on time: a while, and a for over range,
    count or repeat; a for over a collection is a data loop."""
    if isinstance(loop, ast.While):
        return True
    return isinstance(loop.iter, ast.Call) and _called_name(loop.iter) in TURN_ITERATORS


def _time_passes_per_turn(loop, ctx):
    """Rule WL, L2: a call that lets time pass, on a path to the next turn."""
    for node in _turn_nodes(loop):
        if isinstance(node, ast.Call) and _call_passes_time(node, ctx) \
                and _reaches_next_turn(node, loop, ctx.facts.parents):
            return True
    return False


def _has_key_argument(call):
    """True when a typing call carries at least one key that is not empty."""
    return any(not (isinstance(a, ast.Constant) and a.value == "") for a in call.args)


def _is_typing_call(node, ctx):
    """True for a call that types a key: a typing method of a driver with a
    non-empty key, or a function of the tree that types."""
    if not isinstance(node, ast.Call):
        return False
    if isinstance(node.func, ast.Attribute):
        return node.func.attr in ctx.typers and _has_key_argument(node)
    return isinstance(node.func, ast.Name) and node.func.id in ctx.keyers


def _types_in(node, ctx):
    return any(_is_typing_call(sub, ctx) for sub in _walked(node))


def _walk_turn(stmts, is_open, ctx):
    """(a path of the turn goes on with no key sent, an untyped path reaches
    the next turn by `continue`) after the statements @stmts, entered with
    @is_open true."""
    leaked = False
    for stmt in stmts:
        if not is_open:
            break
        is_open, more = _walk_statement(stmt, ctx)
        leaked = leaked or more
    return is_open, leaked


def _walk_statement(stmt, ctx):
    """_walk_turn for one statement entered with no key sent yet."""
    if isinstance(stmt, (ast.Return, ast.Raise, ast.Break)):
        return False, False
    if isinstance(stmt, ast.Continue):
        return False, True
    if isinstance(stmt, ast.If):
        if _types_in(stmt.test, ctx):
            return False, False
        body_open, body_leak = _walk_turn(stmt.body, True, ctx)
        else_open, else_leak = _walk_turn(stmt.orelse, True, ctx)
        return body_open or else_open, body_leak or else_leak
    if isinstance(stmt, ast.Try):
        is_open, leaked = _walk_turn(stmt.body + stmt.orelse, True, ctx)
        for handler in stmt.handlers:
            handler_open, handler_leak = _walk_turn(handler.body, True, ctx)
            is_open, leaked = is_open or handler_open, leaked or handler_leak
        if stmt.finalbody and is_open:
            is_open, final_leak = _walk_turn(stmt.finalbody, True, ctx)
            leaked = leaked or final_leak
        return is_open, leaked
    if isinstance(stmt, ast.With):
        return _walk_turn(stmt.body, True, ctx)
    if isinstance(stmt, (ast.For, ast.While)):
        inner_open, _leak = _walk_turn(stmt.body, True, ctx)
        return (inner_open if isinstance(stmt, ast.For) else True), False
    return not _types_in(stmt, ctx), False


def _types_every_turn(loop, ctx):
    """Rule WL, L3: a key is sent on every path of a turn of @loop."""
    if isinstance(loop, ast.While) and _types_in(loop.test, ctx):
        return True
    is_open, leaked = _walk_turn(loop.body, True, ctx)
    return not is_open and not leaked


def _is_wait_by_state(loop, ctx, counters, clock):
    """True when @loop leaves on a state (the loop of rule R-b), or on an
    exception raised in a `try` the loop goes round again from."""
    return (_is_wait_loop(loop, ctx.facts, counters, clock)
            or _has_exit_under_try(loop, ctx.facts.parents))


def classify_loop(loop, ctx, counters, clock):
    """LOOP_CLOCK (L1), LOOP_STATE (L2), LOOP_ACT (an L2 loop that L3 frees)
    or None for @loop."""
    if _bounded_by_clock(loop, ctx, clock):
        return LOOP_CLOCK
    if _is_turn_loop(loop) and _is_wait_by_state(loop, ctx, counters, clock) \
            and _time_passes_per_turn(loop, ctx):
        return LOOP_ACT if _types_every_turn(loop, ctx) else LOOP_STATE
    return None


def loops_of(facts, index):
    """[(loop, kind, scope, clock names)] of every while and for of the file
    that is L1 or L2 or an act loop, in the order of the file."""
    ctx = index.context(facts)
    cache = {}
    found = []
    for scope in _statement_scopes(facts.tree):
        counters, _base = _counters_and_clock_names(scope, facts)
        clock = _scope_clock(scope, ctx, cache)
        for node in _own_nodes(scope):
            if isinstance(node, (ast.While, ast.For)):
                kind = classify_loop(node, ctx, counters, clock)
                if kind is not None:
                    found.append((node, kind, scope, clock))
    return sorted(found, key=lambda item: item[0].lineno)


def _calls_scaling(node):
    """True when @node calls scaled() or wait_scale(), or names WAIT_SCALE."""
    return any((isinstance(sub, ast.Call) and _called_name(sub) in SCALING_CALLS)
               or (isinstance(sub, ast.Name) and sub.id == SCALE_NAME)
               for sub in _walked(node))


def _end_is_scaled(loop, scope, ctx, clock):
    """True when the end the loop's clock is read against comes through
    scaled(): the assignments of the clock names the loop reads, followed
    through the names they read, call it.  The look is local to the scope."""
    tests = ([loop.test] if isinstance(loop, ast.While) else [])
    tests += [guard for guards in _exit_guards(loop) for guard in guards]
    if any(_calls_scaling(test) for test in tests):
        return True
    queue = [n.id for test in tests for n in _walked(test)
             if isinstance(n, ast.Name) and n.id in clock]
    assigns = [n for n in _own_of(scope, (ast.Assign,))
               if len(n.targets) == 1 and isinstance(n.targets[0], ast.Name)]
    seen = set()
    while queue:
        name = queue.pop()
        if name in seen:
            continue
        seen.add(name)
        for node in assigns:
            if node.targets[0].id == name:
                if _calls_scaling(node.value):
                    return True
                queue.extend(n.id for n in _walked(node.value)
                             if isinstance(n, ast.Name) and n.id in clock)
    return False


def _kept_end_is_right(kind, loop, scope, ctx, clock):
    """True when a loop of a kept file ends as its reason says: a driver's
    through scaled(), a tool's with no scale in it."""
    scaled = _end_is_scaled(loop, scope, ctx, clock)
    return scaled if kind == KEEP_DRIVER else not scaled


def loop_offences(facts, index):
    """(lines of the sites of rule WL, how many loops the file holds) for
    @facts.  In a kept file a site is a loop beyond the count, or one whose
    end is not as the reason says."""
    loops = loops_of(facts, index)
    keep = WL_KEEPS.get(facts.rel)
    if keep is None:
        return [item[0].lineno for item in loops if item[1] != LOOP_ACT], len(loops)
    kind, count, _why = keep
    ctx = index.context(facts)
    lines = []
    for position, (loop, _kind, scope, clock) in enumerate(loops):
        if position >= count or not _kept_end_is_right(kind, loop, scope, ctx, clock):
            lines.append(loop.lineno)
    return lines, len(loops)


def _loop_stub_owner():
    """The owner the loop canaries plant beside them: one function that
    returns a clock read, as wait_deadline does."""
    return ('import time\n'
            'def wait_deadline(tmo):\n'
            '    return time.time() + tmo\n')


# Each is named for WL (and for WS, WR or WT too, which the self-test allows);
# the group after them is clean.  Canaries 1 to 14 of the design, then the
# ones the review adds for its changes R1 to R5.
WAIT_LOOP_CANARIES = {
    "wpe_driver.py": (_loop_stub_owner(), None),
    "wl_01_time.py": ('import time\n'
                      'def f(s, needle):\n'
                      '    end = time.time() + 15\n'
                      '    while time.time() < end:\n'
                      '        if needle in s.text():\n'
                      '            return True\n'
                      '    return False\n', RULE_LOOP_WAIT),
    "wl_02_monotonic.py": ('import time\n'
                           'def f(s, needle):\n'
                           '    end = time.monotonic() + 15\n'
                           '    while time.monotonic() < end:\n'
                           '        if needle in s.text():\n'
                           '            return True\n', RULE_LOOP_WAIT),
    "wl_02_alias.py": ('from time import monotonic as now\n'
                       'def f(s, needle):\n'
                       '    end = now() + 15\n'
                       '    while now() < end:\n'
                       '        if needle in s.text():\n'
                       '            return True\n', RULE_LOOP_WAIT),
    "wl_03_guard.py": ('import time\n'
                       'def f(s, end):\n'
                       '    while True:\n'
                       '        if time.time() >= end:\n'
                       '            break\n'
                       '        s.text()\n', RULE_LOOP_WAIT),
    "wl_04_poll.py": ('import time\n'
                      'def f(proc, t0):\n'
                      '    while time.time() - t0 < 3 and proc.poll() is None:\n'
                      '        pass\n', RULE_LOOP_WAIT),
    "wl_05_deadline.py": ('import time\n'
                          'from wpe_driver import wait_deadline\n'
                          'def f(s, done):\n'
                          '    end = wait_deadline(5)\n'
                          '    while time.time() < end:\n'
                          '        if done():\n'
                          '            return True\n', RULE_LOOP_WAIT),
    "wl_05_returned.py": ('from wpe_driver import wait_deadline\n'
                          'def f(s, done):\n'
                          '    end = wait_deadline(5)\n'
                          '    while end and not done():\n'
                          '        s.text()\n', RULE_LOOP_WAIT),
    "wl_06_lib.py": ('import time\n'
                     'def deadline(seconds):\n'
                     '    return time.monotonic() + seconds\n', RULE_CLOCK),
    "wl_06_cross.py": ('from wl_06_lib import deadline\n'
                       'def f(s, done):\n'
                       '    end = deadline(5)\n'
                       '    while end > 0 and not done():\n'
                       '        s.text()\n', RULE_LOOP_WAIT),
    "wl_07_counter.py": ('def f(s, found):\n'
                         '    waited = 0\n'
                         '    while waited < 20 and not found():\n'
                         '        s._drain(0.5)\n'
                         '        waited += 0.5\n', RULE_LOOP_WAIT),
    "wl_08_for_read.py": ('def f(s, ok):\n'
                          '    for _ in range(20):\n'
                          '        if ok():\n'
                          '            break\n'
                          '        s._read_for(0.5, 0)\n', RULE_LOOP_WAIT),
    "wl_09_for_display.py": ('def f(s, ok):\n'
                             '    for _ in range(20):\n'
                             '        if ok():\n'
                             '            return True\n'
                             '        s.display(drain=0.4)\n', RULE_LOOP_WAIT),
    "wl_10_select.py": ('import select\n'
                        'def f(fd, done):\n'
                        '    while not done():\n'
                        '        select.select([fd], [], [], 0.1)\n', RULE_LOOP_WAIT),
    "wl_11_wait_screen.py": ('from wpe_driver import wait_screen\n'
                             'def f(s):\n'
                             '    for _ in range(10):\n'
                             '        if wait_screen(s, "x", 0.2):\n'
                             '            break\n', RULE_LOOP_WAIT),
    "wl_12_timeout.py": ('import subprocess\n'
                         'def f(p):\n'
                         '    while True:\n'
                         '        try:\n'
                         '            p.wait(timeout=1)\n'
                         '            break\n'
                         '        except subprocess.TimeoutExpired:\n'
                         '            pass\n', RULE_LOOP_WAIT),
    "wl_13_window.py": ('import time\n'
                        'def f(s, end):\n'
                        '    while time.time() < end:\n'
                        '        s._drain(0.1)\n', RULE_LOOP_WAIT),
    # The kept file whose end is not through scaled, and the tool's own.
    os.path.join("edit_model", "oracle.py"): (
        'import time\n'
        'def f(self, seconds):\n'
        '    deadline = time.monotonic() + seconds\n'
        '    while self.proc.poll() is None and time.monotonic() < deadline:\n'
        '        self.pump()\n', RULE_LOOP_WAIT),
    os.path.join("harness", "job_cut.py"): (
        'import time\n'
        'def f(job, seconds):\n'
        '    end = time.monotonic() + seconds\n'
        '    while True:\n'
        '        if job.proc.poll() is not None:\n'
        '            return 1\n'
        '        if time.monotonic() >= end:\n'
        '            return 2\n', RULE_CLOCK),
    # R3: the driver's methods by their time defaults.
    "wl_r3_display.py": ('def f(s):\n'
                         '    for _ in range(20):\n'
                         '        if "x" in "\\n".join(s.display()):\n'
                         '            break\n', RULE_LOOP_WAIT),
    # R4: a key that is empty types nothing; a path that only drains is a turn.
    "wl_r4_empty_key.py": ('def f(w, ok):\n'
                           '    for _ in range(20):\n'
                           '        w.key("", delay=0.5)\n'
                           '        if ok():\n'
                           '            break\n', RULE_LOOP_WAIT),
    "wl_r4_partial.py": ('def f(s, ok, other):\n'
                         '    for _ in range(20):\n'
                         '        if ok():\n'
                         '            break\n'
                         '        if other():\n'
                         '            s.key("x")\n'
                         '        else:\n'
                         '            s.display()\n', RULE_LOOP_WAIT),
    # R5: a clock read behind a function nested in the row, and clock_gettime.
    "wl_r5_nested.py": ('import time\n'
                        'def f(s, done, end):\n'
                        '    def expired():\n'
                        '        return time.time() > end\n'
                        '    while not expired() and not done():\n'
                        '        s.text()\n', RULE_LOOP_WAIT),
    "wl_r5_gettime.py": ('import time\n'
                         'def f(end):\n'
                         '    while time.clock_gettime(time.CLOCK_MONOTONIC) < end:\n'
                         '        pass\n', RULE_LOOP_WAIT),
    # Not WL: the look of timeout 0, the loop over needles, an act loop, the
    # iterator of a for, a path that ends the turn, a loop over data, a CPU
    # clock, a model driver's key, the shapes in a string, a for over lines.
    "nowl_look.py": ('import os, select\n'
                     'def f(fd):\n'
                     '    while select.select([fd], [], [], 0)[0]:\n'
                     '        os.read(fd, 100)\n', RULE_CLOCK),
    "nowl_needles.py": ('from wpe_driver import wait_screen\n'
                        'def f(s, needles):\n'
                        '    for needle in needles:\n'
                        '        assert wait_screen(s, needle)\n', None),
    "nowl_act.py": ('def f(s):\n'
                    '    for _ in range(30):\n'
                    '        s.key("\\033[5~")\n'
                    '        if "TOP" in s.display(drain=0)[0]:\n'
                    '            break\n', None),
    "nowl_iterator.py": ('def f(s, ok):\n'
                         '    for row in s.display(drain=0.3):\n'
                         '        if ok(row):\n'
                         '            return row\n', None),
    "nowl_last_act.py": ('def f(s):\n'
                         '    for _ in range(5):\n'
                         '        if "x" in s.display(drain=0):\n'
                         '            s.key("y")\n'
                         '            return True\n'
                         '    return False\n', None),
    "nowl_data.py": ('import subprocess\n'
                     'def f(trees):\n'
                     '    for tree in trees:\n'
                     '        done = subprocess.run(["x", tree], timeout=5)\n'
                     '        if done.returncode:\n'
                     '            raise RuntimeError(tree)\n', None),
    "nowl_keys.py": ('def f(s, keys, ok):\n'
                     '    for k in keys:\n'
                     '        s.key(k)\n'
                     '        if ok():\n'
                     '            return k\n', None),
    "nowl_cpu.py": ('import time\n'
                    'def f(budget):\n'
                    '    end = time.process_time() + budget\n'
                    '    while time.process_time() < end:\n'
                    '        pass\n', None),
    "nowl_model_act.py": ('def f(m, done):\n'
                          '    for _ in range(10):\n'
                          '        m.send(["\\033"])\n'
                          '        if done(m):\n'
                          '            break\n', None),
    "nowl_string.py": ('PROGRAM = ("for _ in range(20):\\n"\n'
                       '           "    s._drain(0.5)\\n"\n'
                       '           "while not done():\\n"\n'
                       '           "    s._read_for(0.2, 0)\\n")\n', None),
    "nowl_lines.py": ('def f(fh):\n'
                      '    for line in fh:\n'
                      '        if "x" in line:\n'
                      '            break\n', None),
    "gui_owner.py": ('import time\n'
                     'def f(s, end):\n'
                     '    while time.time() < end:\n'
                     '        s._drain(0.1)\n', None),
}


def _loop_tables_ok():
    """True when TIME_PARAMS and MODEL_TYPING are what the drivers take: the
    time parameters are the numeric-default parameters of WpeSession's public
    methods and the time parameters of the owners' waits, and the typing
    methods of the model drivers are the ones that write to the editor."""
    here = os.path.dirname(os.path.abspath(__file__))
    ok = True
    derived = {t for _p, times in OWNER_WAIT_TIMES.values() for t in times}
    with open(os.path.join(here, os.path.basename(TYPING_DRIVER)),
              encoding="utf-8") as fh:
        for func in _class_methods(fh.read(), "WpeSession"):
            args = func.args
            positional = list(args.posonlyargs) + list(args.args)
            defaults = [None] * (len(positional) - len(args.defaults)) \
                + list(args.defaults)
            derived.update(a.arg for a, d in zip(positional, defaults)
                           if isinstance(d, ast.Constant)
                           and isinstance(d.value, (int, float))
                           and not isinstance(d.value, bool))
    if tuple(sorted(derived)) != tuple(sorted(TIME_PARAMS)):
        sys.stderr.write("check_test_waits: the drivers take the time parameters %s, "
                         "TIME_PARAMS says %s\n" % (sorted(derived), list(TIME_PARAMS)))
        ok = False
    typing = set()
    for rel, classname in MODEL_DRIVERS:
        typing.update(_model_typing_methods(_driver_source(here, rel), classname))
    if tuple(sorted(typing)) != tuple(sorted(MODEL_TYPING)):
        sys.stderr.write("check_test_waits: the model drivers type with %s, "
                         "MODEL_TYPING says %s\n" % (sorted(typing), list(MODEL_TYPING)))
        ok = False
    methods, _typers = _driver_tables()
    for name in ("key", "burst", "display"):
        if name not in methods:
            sys.stderr.write("check_test_waits: the driver table has no %s\n" % name)
            ok = False
    return ok


def _keeps_ok():
    """True when a name of WL_KEEPS that holds no loop is named (rule WLK)
    and a file that is not kept is not."""
    ok = True
    for rel in sorted(WL_KEEPS):
        hit = offences("x = 1\n", rel)[RULE_LOOP_KEEP]
        if not hit:
            sys.stderr.write("check_test_waits: kept file %s with no loop is not "
                             "named\n" % rel)
            ok = False
    if offences("x = 1\n", os.path.join("tests", "test_x.py"))[RULE_LOOP_KEEP]:
        sys.stderr.write("check_test_waits: a file that is not kept was named stale\n")
        ok = False
    return ok


def _parse_facts(source, rel, name):
    return _Facts(rel, ast.parse(source, filename=name))


def _mentions_a_name_of(node, wanted):
    """True when @node holds a Name whose id is in @wanted."""
    return any(isinstance(sub, ast.Name) and sub.id in wanted
               for sub in _walked(node))


def _is_product_bound_name(node):
    """True for an UPPER_CASE name that spells a limit or a delay of the
    product (`TOOL_TIMEOUT_S`, `CHILD_GRACE_S`, `REPEAT_DELAY_S`)."""
    return (isinstance(node, ast.Name) and node.id.isupper()
            and PRODUCT_BOUND_NAME.search(node.id) is not None)


def _binding_targets(node):
    """(target names, value) of a statement that binds names: Assign (tuple
    targets included), AnnAssign and AugAssign; ([], None) for any other."""
    if isinstance(node, ast.Assign):
        targets = node.targets
    elif isinstance(node, (ast.AnnAssign, ast.AugAssign)) and node.value is not None:
        targets = [node.target]
    else:
        return [], None
    bound = [sub.id for target in targets for sub in _walked(target)
             if isinstance(sub, ast.Name)]
    return bound, node.value


def _reads_the_row_clock(node, tainted, modules, names, selects):
    """True when @node reads a clock of the row (a call or a name of the time
    module) or a name that holds a clock reading or a span made of them."""
    return (_mentions_a_name_of(node, tainted)
            or any(_is_clock_reference(sub, modules, names, selects)
                   for sub in _walked(node)))


def _clock_tainted_names(scope, modules, names, selects):
    """The names @scope binds to a clock reading, to a span of two readings
    (`held = time.monotonic() - began`) or to arithmetic on one, by any form
    of binding: Assign, tuple unpacking, annotated and augmented assignment."""
    bindings = [_binding_targets(node) for node in _own_nodes(scope)]
    bindings = [(bound, value) for bound, value in bindings if value is not None]
    tainted = set()
    grew = True
    while grew:
        grew = False
        for bound, value in bindings:
            if set(bound) <= tainted:
                continue
            if _reads_the_row_clock(value, tainted, modules, names, selects):
                tainted.update(bound)
                grew = True
    return tainted


def _bound_aliases(scope):
    """The names @scope binds to a limit or delay of the product, or to
    arithmetic on one (`limit = TOOL_TIMEOUT_S + CHILD_GRACE_S`, `pace =
    REPEAT_PACE_S`): such a name stands for the bound where the row uses it."""
    bindings = [_binding_targets(node) for node in _own_nodes(scope)]
    bindings = [(bound, value) for bound, value in bindings if value is not None]
    aliases = set()
    grew = True
    while grew:
        grew = False
        for bound, value in bindings:
            if set(bound) <= aliases:
                continue
            if _names_a_bound(value, aliases):
                aliases.update(bound)
                grew = True
    return aliases


def _names_a_bound(node, aliases):
    """True when @node holds an UPPER_CASE limit or delay of the product, or a
    local name bound to one (see _bound_aliases)."""
    return any(_is_product_bound_name(sub)
               or (isinstance(sub, ast.Name) and sub.id in aliases)
               for sub in _walked(node))


def _greater_and_lesser_sides(compare, negated):
    """[(greater, lesser)] for each adjacent pair of a (chained) comparison
    that orders its sides; @negated reads `not a < b` as `a >= b`."""
    pairs = []
    sides = [compare.left] + list(compare.comparators)
    for i, op in enumerate(compare.ops):
        before, after = sides[i], sides[i + 1]
        if not isinstance(op, (ast.Lt, ast.LtE, ast.Gt, ast.GtE)):
            continue
        after_is_greater = isinstance(op, (ast.Lt, ast.LtE)) != negated
        pairs.append((after, before) if after_is_greater else (before, after))
    return pairs


def _clock_bounds_a_product_limit(assertion, tainted, aliases, modules, names, selects):
    """True for an assert that holds a span of the row's clock from below
    against a limit or delay of the product (`elapsed >= TOOL_TIMEOUT_S +
    CHILD_GRACE_S`, `KILL_BOUND_S <= elapsed < X`, `time.time() - t0 >=
    LIMIT_S`).  A ceiling is not one: the row's own wait ends it, stretched
    by the owner."""
    negated_ids = {id(sub.operand) for sub in _walked(assertion.test)
                   if isinstance(sub, ast.UnaryOp) and isinstance(sub.op, ast.Not)}
    for sub in _walked(assertion.test):
        if not isinstance(sub, ast.Compare):
            continue
        for greater, lesser in _greater_and_lesser_sides(sub, id(sub) in negated_ids):
            if _reads_the_row_clock(greater, tainted, modules, names, selects) \
                    and _names_a_bound(lesser, aliases):
                return True
    return False


_PACE_OPERATORS = (ast.Div, ast.FloorDiv, ast.Mult)


def _pace_from_the_clock(node, tainted, aliases, modules, names, selects):
    """True for a statement that computes a count or a duration of the
    product's pace from the row's clock (`expected = (held - DELAY) / PACE`,
    `int(held / PACE)`, `ended - began - DELAY) // PACE`): the editor's own
    trace says how long the hold was."""
    bound, value = _binding_targets(node)
    if value is None:
        return False
    scaled = any(isinstance(sub, ast.BinOp) and isinstance(sub.op, _PACE_OPERATORS)
                 for sub in _walked(value))
    return (scaled and _reads_the_row_clock(value, tainted, modules, names, selects)
            and _names_a_bound(value, aliases))


def _derived_from_the_clock_sites(tree, modules, names, selects):
    """The lines of rule WM in @tree, in every function and at module level: a
    count computed from the row's own clock against the product's pace, and
    an assert that holds a span of the row's clock from below against a limit
    or delay of the product."""
    lines = []
    scopes = [tree] + [node for node in _walked(tree)
                       if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))]
    for scope in scopes:
        tainted = _clock_tainted_names(scope, modules, names, selects)
        aliases = _bound_aliases(scope)
        for node in _own_nodes(scope):
            if _pace_from_the_clock(node, tainted, aliases, modules, names, selects):
                lines.append(node.lineno)
            if isinstance(node, ast.Assert) and _clock_bounds_a_product_limit(
                    node, tainted, aliases, modules, names, selects):
                lines.append(node.lineno)
    return lines


def _extra_offences(tree, rel, found, durations, helpers=((), {})):
    """Rules WS, WD, WE and WF over @tree, added to @found.  @helpers is
    what the file calls as delay helpers (_helper_names)."""
    modules, names = _time_aliases(tree)
    selects = _select_aliases(tree)
    ended = _ended_names(tree)
    docs = _docstring_nodes(tree)
    parents = {id(child): parent for parent in _walked(tree)
               for child in ast.iter_child_nodes(parent)}
    sleeping_names = _sleeping_names(tree)
    owns_clock = rel in CLOCK_OWNERS
    if not owns_clock:
        found[RULE_DERIVED].extend(
            _derived_from_the_clock_sites(tree, modules, names, selects))
    for node in _walked(tree):
        line = getattr(node, "lineno", None)
        if line is None:
            continue
        if not owns_clock and _is_duration_keyword(node, durations):
            found[RULE_DURATION].append(line)
        if not owns_clock and _is_clock_reference(node, modules, names, selects):
            found[RULE_CLOCK].append(line)
        if not owns_clock and _is_helper_call(node, helpers):
            found[RULE_CLOCK].append(line)
        if not owns_clock and _is_end_read_assert(node, ended):
            found[RULE_END].append(line)
        if owns_clock:
            continue
        if isinstance(node, ast.Constant) and isinstance(node.value, str) \
                and id(node) not in docs:
            text = node.value
            if text in durations or _names_an_option_line(text, durations):
                if not _is_duration_api_argument(node, parents):
                    found[RULE_DURATION].append(line)
            if rel not in PROGRAM_TEXT_EXEMPT and (
                    PROGRAM_SLEEP.search(text) or PROGRAM_CLOCK.search(text)) \
                    and not _is_sleeping_text(node, parents, sleeping_names):
                found[RULE_PROGRAM].append(line)
        if _builds_a_product_name(node, durations):
            found[RULE_DURATION].append(line)


def offences(source, rel, name="<source>", tree_helpers=None, box_index=None,
             wait_index=None, needle_lines=None, loop_index=None,
             trace_formats=None):
    """{rule: [line, ...]} for the Python @source of the file @rel.

    @tree_helpers is helper_index's answer for the whole tree, @box_index
    _box_index's and @wait_index the pair (wait_helper_index's, the file's
    stretched_index entry); without them the file is read alone, so only its
    own delay helpers, constants, key functions and wait helpers are known.
    @needle_lines are the lines a waiting box writes (box_lines) and
    @trace_formats every trace format of the product (product_trace_formats);
    without them they are read from the product this file belongs to."""
    _WALKS.clear()
    _OWNS.clear()
    facts = _parse_facts(source, rel, name)
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    if needle_lines is None:
        needle_lines = box_lines(here)
    if trace_formats is None:
        trace_formats = product_trace_formats(here)
    tree = facts.tree
    if wait_index is None:
        wait_index = (wait_helper_index({rel: facts}),
                      stretched_index({rel: facts})[rel])
    if tree_helpers is None:
        tree_helpers = helper_index({rel: facts})
    if box_index is None:
        box_index = _box_index({rel: facts}, tree_helpers[1])
    helpers = _helper_names(facts, *tree_helpers)
    found = {rule: [] for rule in RULES}
    _extra_offences(tree, rel, found, _duration_names(), helpers)
    found[RULE_WAIT_VALUE].extend(_unread_waits(facts))
    if loop_index is None:
        loop_index = build_loop_index({rel: facts}, tree_helpers)
    if rel not in CLOCK_OWNERS:
        lines, held = loop_offences(facts, loop_index)
        found[RULE_LOOP_WAIT].extend(lines)
        if rel in WL_KEEPS and held == 0:
            found[RULE_LOOP_KEEP].append(1)
        found[RULE_WAIT_READS].extend(_sleeps_in_wait_loops(facts))
        found[RULE_WAIT_TURN].extend(_reads_in_wait_loops(facts))
        found[RULE_BOX_KEYS].extend(
            _box_key_sites(facts, *box_index, tree_helpers[1]))
        known = _imported_constants(facts, box_index[0], tree_helpers[1])
        found[RULE_WAIT_NEEDLE].extend(
            _box_needle_sites(facts, known, needle_lines))
        found[RULE_WAIT_NEEDLE].extend(
            _prefix_needle_sites(facts, known, trace_formats))
    aliases = _import_aliases(tree)
    wait_helpers, stretched = wait_index
    wait_helpers = file_wait_helpers(facts, wait_helpers)
    stretched = stretched | _stretched_names(tree, aliases)
    skip_aliases = _pytest_aliases(tree)
    owns_scale = rel == SCALE_OWNER
    owns_wait = rel in (SCALE_OWNER, WAIT_OWNER)
    for node in _walked(tree):
        line = getattr(node, "lineno", None)
        if line is None:
            continue
        if not owns_scale and _reads_variable(node):
            found[RULE_READ].append(line)
        if _is_row_skip(node, rel, skip_aliases):
            found[RULE_SKIP].append(line)
        if not owns_wait and _is_wait_screen_def(node):
            found[RULE_LOOP].append(line)
        if _passes_stretched_time(node, stretched, aliases, wait_helpers):
            found[RULE_DOUBLE].append(line)
        files = ambiguous_helper(node, stretched, aliases, wait_helpers)
        if files:
            found[RULE_AMBIGUOUS].append(line)
            AMBIGUOUS_NOTES[(rel, line)] = "ambiguous helper %s: %s" % (
                _called_name(node), ", ".join(files))
    return found


def _python_files(root):
    """Every .py file below @root/tests, skipping the folders of
    SKIPPED_FOLDERS, as paths relative to @root."""
    base = os.path.join(root, "tests")
    for folder, names, files in os.walk(base):
        names[:] = [n for n in names if n not in SKIPPED_FOLDERS]
        for name in files:
            if name.endswith(".py"):
                yield os.path.relpath(os.path.join(folder, name), root)


def _c_files(root):
    """Every top-level *.c and *.h and every one below @root/tests, as paths
    relative to @root.  A worktree another session left behind (.delegation/)
    holds copies of the same files and is not walked."""
    for name in sorted(os.listdir(root)):
        if name.endswith((".c", ".h")):
            yield name
    base = os.path.join(root, "tests")
    for folder, names, files in os.walk(base):
        names[:] = [n for n in names
                    if n not in SKIPPED_FOLDERS and not n.startswith(".")]
        for name in files:
            if name.endswith((".c", ".h")):
                yield os.path.relpath(os.path.join(folder, name), root)


def _blank(match):
    """What replaces a comment: as many newlines, so a line keeps its number."""
    return "\n" * match.group(0).count("\n")


def scale_reads(source):
    """The lines of a C @source that read XWPE_TEST_WAIT_SCALE: the quoted name
    outside comments, where the call holding it does not write the name into a
    child's environment."""
    text = C_COMMENT.sub(_blank, source)
    lines = []
    for number, line in enumerate(text.splitlines(), 1):
        at = line.find(SCALE_LITERAL)
        if at < 0 or SCALE_WRITE_CALL.search(line[:at]):
            continue
        lines.append(number)
    return lines


def c_offences(root):
    """{(file, rule WP): [line, ...]} for the C files of the tree at @root: a
    reader of the scale that is not one of SCALE_READERS."""
    found = {}
    for rel in sorted(_c_files(root)):
        if rel in SCALE_READERS:
            continue
        with open(os.path.join(root, rel), encoding="utf-8",
                  errors="replace") as fh:
            lines = scale_reads(fh.read())
        if lines:
            found[(rel, RULE_PRODUCT)] = lines
    return found


# ---- Rule WG: one owner says where the editor is ------------------------
#
# The editor writes `agent tool start n=<serial> family=<hold word>` before
# each command the assistant starts and `agent tool pid=<pid> n=<serial>` when it
# ran.  A row that needs "the round's first git", "a start after Esc" or a hold
# reads them through tests/gui_owner.py (tool_starts, family_started, ...) and
# holds them through tests/git_standin.py; it never counts the lines or writes
# the words.  A file of the tree that is not one of those two names either line
# (a literal, a regular expression holding one, a name bound to one that another
# file imports or reads off the owner) is a site.  It is swept: the sites left
# are counted in the allow file and the count may only fall.
# What WG cannot see: a line's words built from pieces ("agent tool " + "pid="),
# and a name bound to a literal in one file that another file only happens to
# use for something else (the name is flagged wherever it is imported or read
# off the owner, so such a file is named and answers by renaming).
START_LINE_OWNERS = (os.path.join("tests", "gui_owner.py"),
                     os.path.join("tests", "git_standin.py"))
START_LINE_LITERALS = ("agent tool pid=", "agent tool start")
# The names the owner binds to the lines (rows must not read them off it).
START_LINE_OWNER_NAMES = ("START_FAMILY_LINE", "START_PID_LINE")
START_LINE_PRODUCT = "we_ai.c"
OUTSIDE_FAMILY_SOURCE = "we_ai_wait.c"


def _holds_start_literal(text):
    """True when the string @text holds one of the start lines' words."""
    return any(lit in text for lit in START_LINE_LITERALS)


def _start_literal_names(files):
    """The names a module of the tree binds to a string that holds a start
    line's words, plus the owner's own names for them."""
    names = set(START_LINE_OWNER_NAMES)
    for facts in files.values():
        for node in facts.tree.body:
            if (isinstance(node, ast.Assign) and isinstance(node.value, ast.Constant)
                    and isinstance(node.value.value, str)
                    and _holds_start_literal(node.value.value)):
                names.update(t.id for t in node.targets if isinstance(t, ast.Name))
    return names


def start_line_sites(files):
    """{file: [line, ...]} of the sites of rule WG in the parsed @files
    ({rel: _Facts}): a string that holds a start line's words outside a
    docstring, an import of a name bound to one, and a read of an owner's name
    for one off its module."""
    names = _start_literal_names(files)
    found = {}
    for rel, facts in sorted(files.items()):
        if rel in START_LINE_OWNERS:
            continue
        docs = _docstring_nodes(facts.tree)
        lines = []
        for node in _walked(facts.tree):
            if (isinstance(node, ast.Constant) and isinstance(node.value, str)
                    and id(node) not in docs and _holds_start_literal(node.value)):
                lines.append(node.lineno)
            elif isinstance(node, ast.ImportFrom):
                lines.extend(node.lineno for alias in node.names if alias.name in names)
            elif isinstance(node, ast.Attribute) and node.attr in names:
                lines.append(node.lineno)
        if lines:
            found[rel] = sorted(set(lines))
    return found


def _owner_constant(root, rel, name):
    """The string constant @name is bound to in the Python file @rel at @root, or None."""
    for node in ast.parse(_read_text(root, rel)).body:
        if (isinstance(node, ast.Assign) and isinstance(node.value, ast.Constant)
                and any(isinstance(t, ast.Name) and t.id == name for t in node.targets)):
            return node.value.value
    return None


def _start_line_writer(root, start):
    """The top-level C file of @root whose code (comments dropped) writes the
    start line @start, or None."""
    for name in sorted(os.listdir(root)):
        if name.endswith(".c") and '"%s' % start in C_COMMENT.sub(_blank, _read_text(root, name)):
            return name
    return None


def _function_body(text, name):
    """The text between the braces of the C function @name defined in @text, or None."""
    head = re.search(r"^[^\n;]*\b%s\s*\([^;{]*\)\s*\{" % re.escape(name), text, re.M)
    if head is None:
        return None
    depth, at = 0, head.end() - 1
    for i in range(at, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[at:i + 1]
    return None


def start_line_placement_problems(source, start):
    """What is wrong with where the C @source writes the family line @start:
    it must be written only inside the function assigned to
    `spec.about_to_start`, which the containment layer calls at the last point
    before the fork.  A line written after the start returns lands after the
    fork and the stand-in may read an older one (rule WG)."""
    text = C_COMMENT.sub(_blank, source)
    hook = re.search(r"\babout_to_start\s*=\s*(\w+)\s*;", text)
    if hook is None:
        return ["no function is assigned to about_to_start"]
    body = _function_body(text, hook.group(1))
    if body is None:
        return ["%s, assigned to about_to_start, is not defined here" % hook.group(1)]
    if '"%s' % start not in body or text.count('"%s' % start) != body.count('"%s' % start):
        return ["the `%s` line is written outside %s, the function assigned to about_to_start"
                % (start, hook.group(1))]
    return []


# Rule WG, where the family line is written: inside the hook, not after the start.
START_PLACEMENT_CANARIES = (
    ('static void announce(void *ud)\n{\n trace("agent tool start n=%d", 1);\n}\n'
     'static int spawn(void)\n{\n spec.about_to_start = announce;\n start(&spec);\n return 0;\n}\n', False),
    ('static void announce(void *ud)\n{\n (void)ud;\n}\n'
     'static int spawn(void)\n{\n spec.about_to_start = announce;\n start(&spec);\n'
     ' trace("agent tool start n=%d", 1);\n return 0;\n}\n', True),
    ('static int spawn(void)\n{\n start(&spec);\n trace("agent tool start n=%d", 1);\n return 0;\n}\n', True),
)


def _start_placement_canaries_ok():
    """True when START_PLACEMENT_CANARIES are named or not as listed."""
    ok = True
    for text, red in START_PLACEMENT_CANARIES:
        named = bool(start_line_placement_problems(text, "agent tool start n="))
        if named != red:
            sys.stderr.write("check_test_waits: start placement canary %r %s\n"
                             % (text[:40], "not named" if red else "named"))
            ok = False
    return ok


def _start_line_problems(root):
    """What is wrong with the two ends of the start lines at @root: the
    product no longer writes a format the owner reads (a scanner gone blind),
    or the owner's words are not the product's."""
    problems = []
    formats = [f for f in product_trace_formats(root)]
    owner = os.path.join("tests", "gui_owner.py")
    start = _owner_constant(root, owner, "START_FAMILY_LINE")
    pid = _owner_constant(root, owner, "START_PID_LINE")
    where = "the top-level *.c of the product"
    if not start or not any(f.startswith(start) and "family=" in f for f in formats):
        problems.append("%s write no `%s<n> family=<word>` line" % (where, start))
    if not pid or not any(f.startswith(pid) and " n=" in f for f in formats):
        problems.append("%s write no `%s<pid> n=<n>` line" % (where, pid))
    writer = _start_line_writer(root, start) if start else None
    if writer:
        problems.extend("%s: %s" % (writer, p) for p in
                        start_line_placement_problems(_read_text(root, writer), start))
    wait = _read_text(root, OUTSIDE_FAMILY_SOURCE)
    for name, found in (("OUTSIDE_FAMILY", re.search(r'ai_wait_outside_words\s*=\s*\{[^}]*"([^"]*)"\s*\}', wait)),
                        ("UNSCOPED_FAMILY", re.search(r'#define\s+AI_WAIT_UNSCOPED_FAMILY\s+"([^"]*)"', wait))):
        word = _owner_constant(root, owner, name)
        if not found or not word or found.group(1) != word:
            problems.append("gui_owner.%s is %r, %s says %r" % (
                name, word, OUTSIDE_FAMILY_SOURCE, found.group(1) if found else None))
    return problems


def _start_line_product_ok():
    """True when the product writes the start lines the owner reads."""
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    problems = _start_line_problems(root)
    for text in problems:
        sys.stderr.write("check_test_waits: rule %s: %s\n" % (RULE_START_LINE, text))
    return not problems


# Rule WG: the first group is named; the clean one is not.  A name another
# file imports, and the owner's name read off its module, are named too.
START_LINE_CANARIES = {
    "wg_literal.py": ('def f(lines):\n'
                      '    return [l for l in lines if l.startswith("agent tool pid=")]\n',
                      RULE_START_LINE),
    "wg_regex.py": ('import re\n'
                    'PAT = re.compile(r"agent tool pid=(\\d+)")\n', RULE_START_LINE),
    "wg_start.py": ('def f(text):\n'
                    '    return text.count("agent tool start n=")\n', RULE_START_LINE),
    "wg_bound.py": ('LINE = "agent tool pid="\n', RULE_START_LINE),
    "wg_import.py": ('from wg_bound import LINE\n', RULE_START_LINE),
    "wg_attr.py": ('import gui_owner\n'
                   'X = gui_owner.START_PID_LINE\n', RULE_START_LINE),
    "nown_wg_owner_calls.py": ('"""The lines `agent tool pid=` are read through the owner."""\n'
                               'import gui_owner\n'
                               'def f(trace):\n'
                               '    return gui_owner.family_started(trace, gui_owner.ROUND_BOX, 5)\n', None),
}


# Rule WO: a row reads the editor once, after a wait for ANOTHER state, and
# takes what it sees for what the waited state promises.  The read is sound
# only when the editor promises the two in order, so the row says where: a
# comment `# with <what>: <file> <function>` on the line above the read names
# the function that keeps the order, and that function has to exist in that
# file.  A read whose own wait stands directly above it, with the same reader
# and the same needle, is the same paint and needs no comment.  A read that
# is the value of an owner wait is not a one-shot read at all.
# It is swept: the sites left are counted in the allow file and the count may
# only fall.
# What WO cannot see: a read behind a helper of the row's own (_no_modal,
# _messages_rows), and a promise whose function still exists but no longer
# keeps the order it is named for.
RULE_OBSERVE_FILES = (os.path.join("tests", "test_debugger_integration.py"),)
# The readers of the screen and of Messages a row calls by name.
OBSERVE_READERS = ("_messages_hold", "_messages_lines", "_screen", "display")
# The promise comment on the line above a one-shot read.
OBSERVE_PROMISE = re.compile(
    r"^#\s*with\s+[^:]+:\s*(?P<file>[\w.+-]+(?:/[\w.+-]+)*)\s+"
    r"(?P<function>\w+)\s*$")
# The allow file of rule WO: the one-shot reads a sweep has not classified.
OBSERVE_ALLOW_FILE = os.path.join("tests", "one-shot-reads.allow")
_STATEMENT_LISTS = ("body", "orelse", "finalbody")


def _statement_lists(tree):
    """Every list of statements in @tree: a module's, a function's, and the
    block of an if, a with, a for, a while or a try, so that "the statement
    above" is the one above in the block the read sits in."""
    blocks = []
    for node in _walked(tree):
        for name in _STATEMENT_LISTS:
            block = getattr(node, name, None)
            if (isinstance(block, list)
                    and all(isinstance(s, ast.stmt) for s in block)):
                blocks.append(block)
    return blocks


def _observe_reads(node):
    """[(the reader's name, its call)] of the reader calls in @node."""
    return [(_called_name(sub), sub) for sub in _walked(node)
            if isinstance(sub, ast.Call) and _called_name(sub) in OBSERVE_READERS]


def _observe_wait_call(node):
    """True for a call of an owner wait, or of a row's own wrapper of one
    (`_wait_for`): rule WO asks whether a read is the value of a wait, so it
    has to know every spelling the owners and the rows use, including the
    waits whose name holds no "wait" (holds_within, ended_within,
    end_paste_until)."""
    if not isinstance(node, ast.Call):
        return False
    name = _called_name(node)
    return bool(name) and (name in OWNER_WAITS or name in RETURNING_WAITS
                           or _is_wait_call(node))


def _waited_reads(node):
    """The ids of the reader calls of @node that are the value of an owner
    wait: they sit in a lambda handed to a wait, so the owner looks again."""
    waited = set()
    for call in _walked(node):
        if not _observe_wait_call(call):
            continue
        for arg in call.args:
            if not isinstance(arg, ast.Lambda):
                continue
            waited.update(id(sub) for sub in _walked(arg)
                          if isinstance(sub, ast.Call)
                          and _called_name(sub) in OBSERVE_READERS)
    return waited


def _strings_of(node):
    """The string constants of @node: the needles a read looks for."""
    return {sub.value for sub in _walked(node)
            if isinstance(sub, ast.Constant) and isinstance(sub.value, str)}


def _wait_above(block, index):
    """(the readers, the needles) of the owner waits of the statement above
    @index in @block: what a read of the same state with the same needle is
    the second look at."""
    readers, needles = set(), set()
    if index == 0:
        return readers, needles
    for call in _walked(block[index - 1]):
        if not _observe_wait_call(call):
            continue
        for arg in call.args:
            if not isinstance(arg, ast.Lambda):
                continue
            readers.update(name for name, _call in _observe_reads(arg))
            needles |= _strings_of(arg)
    return readers, needles


def _promise_above(lines, lineno):
    """The match of the promise comment on the line above the statement that
    starts at @lineno, or None."""
    if lineno < 2 or lineno - 2 >= len(lines):
        return None
    return OBSERVE_PROMISE.match(lines[lineno - 2].strip())


def _names_a_function(root, rel, name):
    """True when the file @rel of the tree at @root holds @name outside its
    comments: a promise has to name something that is there to be read."""
    text = _read_text(root, rel)
    if not text:
        return False
    if rel.endswith(".py"):
        return re.search(r"^\s*(?:async\s+)?def\s+%s\s*\(" % re.escape(name),
                         text, re.M) is not None
    return re.search(r"\b%s\s*\(" % re.escape(name),
                     C_COMMENT.sub(_blank, text)) is not None


def observe_sites(facts, lines, root):
    """The lines of rule WO in one parsed row file: an assert whose test reads
    the screen or Messages once, with neither an owner wait of the same read
    above it nor a promise comment, and a promise comment that names a file or
    a function the tree does not have."""
    sites = []
    for block in _statement_lists(facts.tree):
        for index, node in enumerate(block):
            if not isinstance(node, ast.Assert):
                continue
            promise = _promise_above(lines, node.lineno)
            if promise is not None:
                if not _names_a_function(root, promise.group("file"),
                                         promise.group("function")):
                    sites.append(node.lineno - 1)
                continue
            waited = _waited_reads(node.test)
            wanted = [read for read in _observe_reads(node.test)
                      if id(read[1]) not in waited]
            if not wanted:
                continue
            readers, needles = _wait_above(block, index)
            if all(name in readers for name, _call in wanted) \
                    and _strings_of(node.test) & needles:
                continue
            sites.append(node.lineno)
    return sorted(set(sites))


# Rule WO: the bare read and the two broken promises are named; the read of a
# wait, the read its wait above already made, the read under a promise that
# names a function of the tree and the call of a helper are not.
OBSERVE_CANARIES = {
    "test_debugger_integration.py": (
        'def test_a_bare_read(w):\n'
        '    assert _messages_hold(w, "x"), _screen(w)\n'
        '\n'
        '\n'
        'def test_a_read_that_is_a_wait(w):\n'
        '    assert wait_until(w, lambda: _messages_hold(w, "x"), 5)\n'
        '\n'
        '\n'
        'def test_a_read_its_wait_above_made(w):\n'
        '    assert wait_until(w, lambda: _messages_hold(w, "x"), 5)\n'
        '    assert _messages_hold(w, "x")\n'
        '\n'
        '\n'
        'def test_a_read_of_another_needle(w):\n'
        '    assert wait_until(w, lambda: _messages_hold(w, "y"), 5)\n'
        '    assert _messages_hold(w, "x")\n'
        '\n'
        '\n'
        'def test_a_read_under_a_promise(w):\n'
        '    # with the stop: we_canary.c e_d_canary_drain\n'
        '    assert _messages_hold(w, "x")\n'
        '\n'
        '\n'
        'def test_a_promise_with_no_such_function(w):\n'
        '    # with the stop: we_canary.c e_d_canary_absent\n'
        '    assert _messages_hold(w, "x")\n'
        '\n'
        '\n'
        'def test_a_promise_with_no_such_file(w):\n'
        '    # with the stop: we_absent.c e_d_canary_drain\n'
        '    assert _screen(w)\n'
        '\n'
        '\n'
        'def test_a_helper_the_rule_does_not_read(w):\n'
        '    assert _no_modal(w)\n', [2, 16, 25, 30]),
    "we_canary.c": ('static void e_d_canary_drain(void)\n'
                    '{\n'
                    '}\n', None),
}


def _observe_canaries_ok(found):
    """True when the file of OBSERVE_CANARIES is named for rule WO at exactly
    the lines listed."""
    ok = True
    for name, (_text, want) in sorted(OBSERVE_CANARIES.items()):
        if not name.endswith(".py"):
            continue
        rel = os.path.join("tests", name)
        have = found.get((rel, RULE_OBSERVE), [])
        if have != want:
            sys.stderr.write("check_test_waits: rule %s canary %s named lines "
                             "%s, want %s\n" % (RULE_OBSERVE, rel, have, want))
            ok = False
    return ok


# ---- Rule WV: a pause below the editor's second is made at the user's own pace

KEEPS_THE_SECOND = ("KEEP_ANSWER_SILENCE", "XWPE_KEEP_ANSWER_SILENCE")
THE_SECOND_S = 1.0
STRETCHED_KEYS = ("burst", "key", "resize")      # each takes the time after it as delay=


def _says_it_keeps_the_second(tree):
    """True when a node of @tree is the owner's name for the kept second, as a name, an attribute, a keyword or a string."""
    return any((isinstance(n, ast.Constant) and n.value in KEEPS_THE_SECOND)
               or (isinstance(n, ast.Name) and n.id in KEEPS_THE_SECOND)
               or (isinstance(n, ast.Attribute) and n.attr in KEEPS_THE_SECOND)
               or (isinstance(n, ast.keyword) and n.arg in KEEPS_THE_SECOND)
               for n in _walked(tree))


def _defined_names(node):
    """The names a top-level statement binds: a function's, a class's or an assignment's."""
    if isinstance(node, (ast.FunctionDef, ast.ClassDef)):
        return [node.name]
    if isinstance(node, ast.Assign):
        return [t.id for t in node.targets if isinstance(t, ast.Name)]
    return []


def _names_that_keep_the_second(files):
    """{rel: names of its top level whose definition keeps the second} of the parsed @files."""
    return {rel: {name for node in facts.tree.body if _says_it_keeps_the_second(node)
                  for name in _defined_names(node)}
            for rel, facts in files.items() if rel not in CLOCK_OWNERS}


def _keeps_the_second(facts, keeping, by_stem):
    """True when a row of the file runs with the editor's own second: it says so, or imports what does."""
    if _says_it_keeps_the_second(facts.tree):
        return True
    return any(alias.name in keeping.get(rel, ())
               for node in _imports_of(facts) if isinstance(node, ast.ImportFrom)
               for rel in by_stem.get((node.module or "").split(".")[-1], ())
               for alias in node.names)


def _module_numbers(tree):
    """{name: number} of the top-level `NAME = <number>`."""
    return {t.id: node.value.value for node in tree.body
            if isinstance(node, ast.Assign) and isinstance(node.value, ast.Constant)
            and isinstance(node.value.value, (int, float))
            for t in node.targets if isinstance(t, ast.Name)}


def _pause_of(call):
    """The node of the time a stretched key or a drain is given, or None when @call is neither."""
    if not isinstance(call, ast.Call) or not isinstance(call.func, ast.Attribute):
        return None
    if call.func.attr == "_drain" and call.args:
        return call.args[0]
    if call.func.attr in STRETCHED_KEYS:
        return next((k.value for k in call.keywords if k.arg == "delay"), None)
    return None


def _is_below_the_second(time_node, numbers):
    """True when @time_node is a number above zero and below the second, written there or at the top of the file."""
    if isinstance(time_node, ast.Constant):
        value = time_node.value
    elif isinstance(time_node, ast.Name):
        value = numbers.get(time_node.id)
    else:
        return False
    return isinstance(value, (int, float)) and 0 < value < THE_SECOND_S


def his_pace_sites(files, by_stem):
    """{file: [line, ...]} of the sites of rule WV in the parsed @files ({rel: _Facts})."""
    keeping = _names_that_keep_the_second(files)
    found = {}
    for rel, facts in files.items():
        if rel in CLOCK_OWNERS or not _keeps_the_second(facts, keeping, by_stem):
            continue
        numbers = _module_numbers(facts.tree)
        lines = [node.lineno for node in _walked(facts.tree)
                 if _is_below_the_second(_pause_of(node), numbers)]
        if lines:
            found[rel] = lines
    return found


HIS_PACE_CANARIES = {
    "wv_key.py": ('ENV = {"XWPE_KEEP_ANSWER_SILENCE": "1"}\n'
                  'def test_a(s):\n'
                  '    s.key("y", delay=0.3)\n', RULE_HIS_PACE),
    "wv_drain.py": ('import gui_owner\n'
                    'ENV = {gui_owner.KEEP_ANSWER_SILENCE: "1"}\n'
                    'GAP_S = 0.5\n'
                    'def test_a(s):\n'
                    '    s._drain(GAP_S)\n', RULE_HIS_PACE),
    "wv_resize.py": ('ENV = {"XWPE_KEEP_ANSWER_SILENCE": "1"}\n'
                     'def test_a(s):\n'
                     '    s.resize(80, 24, delay=0.1)\n', RULE_HIS_PACE),
    "wv_imported.py": ('from wv_clean_door import ENV\n'
                       'def test_a(s):\n'
                       '    s.burst("yy", delay=0.1)\n', RULE_HIS_PACE),
    # Not WV: the door, a full second, a key with no pause, and a file whose rows
    # do not keep the second.
    "wv_clean_door.py": ('ENV = dict(XWPE_KEEP_ANSWER_SILENCE="1")\n'
                         'def test_a(s):\n'
                         '    s.key_at_his_pace("y", pace=0.3)\n'
                         '    s.key("y", delay=1.4)\n'
                         '    s._drain(1)\n'
                         '    s.key("y", delay=0)\n', None),
    "wv_clean_other.py": ('from wv_clean_door import test_a\n'
                          'def test_b(s):\n'
                          '    s.key("y", delay=0.3)\n', None),
}


def scan(root):
    """{(file, rule): [line, ...]} of the offences in the tree at @root."""
    found = {}
    sources = {}
    for rel in sorted(_python_files(root)):
        if rel == SELF_FILE:
            continue
        with open(os.path.join(root, rel), encoding="utf-8",
                  errors="replace") as fh:
            sources[rel] = fh.read()
    files = {rel: _parse_facts(text, rel, rel) for rel, text in sources.items()}
    tree_helpers = helper_index(files)
    box_index = _box_index(files, tree_helpers[1])
    wait_helpers = wait_helper_index(files)
    stretched = stretched_index(files)
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    needle_lines = box_lines(root if _read_text(root, FAMILY_SOURCE) else here)
    trace_formats = product_trace_formats(
        root if _read_text(root, FAMILY_SOURCE) else here)
    loop_index = build_loop_index(files, tree_helpers)
    for rel, text in sorted(sources.items()):
        hits = offences(text, rel, rel, tree_helpers, box_index,
                        (wait_helpers, stretched[rel]), needle_lines, loop_index,
                        trace_formats)
        for rule, lines in hits.items():
            if lines:
                found[(rel, rule)] = sorted(set(lines))
    for rel in sorted(WL_KEEPS):
        if rel not in sources:
            found[(rel, RULE_LOOP_KEEP)] = [1]
    for rel, lines in start_line_sites(files).items():
        found[(rel, RULE_START_LINE)] = lines
    for rel, lines in his_pace_sites(files, tree_helpers[1]).items():
        found[(rel, RULE_HIS_PACE)] = lines
    for rel in RULE_OBSERVE_FILES:
        if rel in files:
            lines = observe_sites(files[rel], sources[rel].splitlines(), root)
            if lines:
                found[(rel, RULE_OBSERVE)] = lines
    found.update(c_offences(root))
    return found


def report(found):
    """The lines that name the offences, one per file and rule; a call of
    rule WH also says which helper and which files make it ambiguous."""
    lines = []
    for (rel, rule), where in sorted(found.items()):
        text = "%s: rule %s at line %s" % (rel, rule, ", ".join(map(str, where)))
        if rule == RULE_AMBIGUOUS:
            text += " (%s)" % "; ".join(
                AMBIGUOUS_NOTES[(rel, n)] for n in where if (rel, n) in AMBIGUOUS_NOTES)
        lines.append(text)
    return lines


# The rules a sweep moves the sites of; their sites that are left are counted
# in the allow file and the count may only fall.
SWEPT_RULES = (RULE_CLOCK, RULE_DURATION, RULE_END, RULE_PROGRAM,
               RULE_DERIVED, RULE_OBSERVE, RULE_SKIP, RULE_HIS_PACE)


# The allow file each of these swept rules counts its sites in; every other
# swept rule is counted in ALLOW_FILE.
SKIP_ALLOW_FILE = os.path.join("tests", "row-skips.allow")
ALLOW_FILES = {RULE_OBSERVE: OBSERVE_ALLOW_FILE, RULE_SKIP: SKIP_ALLOW_FILE}


def _allow_file_of(rule):
    """The allow file that counts the sites of @rule."""
    return ALLOW_FILES.get(rule, ALLOW_FILE)


def _read_one_allow(root, rel):
    """{(file, rule): count} from the allow file @rel of @root."""
    allowed = {}
    path = os.path.join(root, rel)
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as fh:
        for raw in fh:
            words = raw.split()
            if not words or raw.startswith("#"):
                continue
            for pair in words[1:]:
                rule, count = pair.split("=")
                allowed[(words[0], rule)] = int(count)
    return allowed


def read_allow(root):
    """{(file, rule): count} from every allow file the check reads."""
    allowed = {}
    for rel in dict.fromkeys((ALLOW_FILE,) + tuple(ALLOW_FILES.values())):
        allowed.update(_read_one_allow(root, rel))
    return allowed


# The swept rules that reached zero: no allow line is read for them, so a
# row that names a start line, or a loop of its own, is a site and cannot be
# counted in again.
HARD_RULES = (RULE_START_LINE, RULE_WAIT_VALUE)


def over_the_allowance(found, allowed):
    """The lines for a swept rule with more sites than the allow file counts
    (a new one), and for a count above the measurement (stale: lower it)."""
    lines = []
    keys = set(allowed) | {k for k in found if k[1] in SWEPT_RULES}
    for rel, rule in sorted(keys):
        have = len(found.get((rel, rule), []))
        count = allowed.get((rel, rule), 0)
        if rule in HARD_RULES and count:
            lines.append("%s: rule %s has no allowance and %s lists %d: "
                         "delete the line, move the site" % (
                             rel, rule, _allow_file_of(rule), count))
        elif have > count:
            lines.append("%s: rule %s has %d site(s), %d allowed, at line %s"
                         % (rel, rule, have, count,
                            ", ".join(map(str, found[(rel, rule)]))))
        elif have < count:
            lines.append("%s: rule %s has %d site(s) and %s lists %d: lower it"
                         % (rel, rule, have, _allow_file_of(rule), count))
    return lines


def _plant(root, rel, text):
    """Write one canary at @rel of the scratch tree @root."""
    path = os.path.join(root, rel)
    folder = os.path.dirname(path)
    if folder and not os.path.isdir(folder):
        os.makedirs(folder)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(text)


def _canaries():
    """{path in the scratch tree: (text, the rule it is named for, or None for a
    clean file)} of every canary: the Python ones below tests/, and the C ones
    of rule WP at the place each stands for."""
    planted = {os.path.join("tests", name): canary
               for name, canary in CANARIES.items()}
    planted.update(SCALE_CANARIES)
    planted.update({os.path.join("tests", name): canary
                    for name, canary in WAIT_READ_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in BOX_KEY_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in WAIT_TURN_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in WAIT_VALUE_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in NEEDLE_CANARIES.items()})
    planted.update({os.path.join("tests", name): (text, RULE_CLOCK)
                    for name, (text, _lines) in HELPER_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in WAIT_LOOP_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in START_LINE_CANARIES.items()})
    planted.update({os.path.join("tests", name): canary
                    for name, canary in HIS_PACE_CANARIES.items()})
    planted.update({os.path.join("tests", name): (text, RULE_OBSERVE)
                    for name, (text, _lines) in OBSERVE_CANARIES.items()
                    if name.endswith(".py")})
    planted.update({name: (text, rule)
                    for name, (text, rule) in OBSERVE_CANARIES.items()
                    if not name.endswith(".py")})
    return planted


def _helper_canaries_ok(found):
    """True when each file of HELPER_CANARIES is named for rule WS at exactly
    the lines listed: a delay helper's call is named, a wait's is not."""
    ok = True
    for name, (_text, want) in sorted(HELPER_CANARIES.items()):
        rel = os.path.join("tests", name)
        have = found.get((rel, RULE_CLOCK), [])
        if have != want:
            sys.stderr.write("check_test_waits: helper canary %s named lines %s, "
                             "want %s\n" % (rel, have, want))
            ok = False
    return ok


def _typing_methods_ok():
    """True when KEY_METHODS is the typing methods of the real driver, so a
    method added to WpeSession that writes to the editor is not missed."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        os.path.basename(TYPING_DRIVER))
    with open(path, encoding="utf-8") as fh:
        have = _typing_methods(fh.read())
    if have != KEY_METHODS:
        sys.stderr.write("check_test_waits: WpeSession types with %s, KEY_METHODS "
                         "says %s\n" % (list(have), list(KEY_METHODS)))
        return False
    return True


def _reading_methods(source):
    """The private methods of class WpeSession in @source that read the
    editor's terminal: one that selects on self.master_fd, or calls one that
    does or hands it on to be called, to a fixed point."""
    reading = set()
    for cls in ast.parse(source).body:
        if not (isinstance(cls, ast.ClassDef) and cls.name == "WpeSession"):
            continue
        funcs = [f for f in cls.body if isinstance(f, ast.FunctionDef)
                 and f.name.startswith("_") and not f.name.startswith("__")]
        selecting = {f.name for f in funcs
                     if any(isinstance(n, ast.Call)
                            and isinstance(n.func, ast.Attribute)
                            and n.func.attr == "select"
                            and any(isinstance(a, ast.Attribute)
                                    and a.attr == "master_fd"
                                    for a in _walked(n))
                            for n in _walked(f))}
        reading = set(selecting)
        changed = True
        while changed:
            changed = False
            for f in funcs:
                if f.name in reading:
                    continue
                if any(isinstance(n, ast.Call)
                       and any(isinstance(a, ast.Attribute) and a.attr in reading
                               for a in [n.func] + n.args) for n in _walked(f)):
                    reading.add(f.name)
                    changed = True
    return tuple(sorted(reading))


def _read_primitives_ok():
    """True when READ_PRIMITIVES is the reading methods of the real driver,
    so a rename or a third primitive is not missed by rule WT."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        os.path.basename(TYPING_DRIVER))
    with open(path, encoding="utf-8") as fh:
        have = _reading_methods(fh.read())
    if have != tuple(sorted(READ_PRIMITIVES)):
        sys.stderr.write("check_test_waits: WpeSession reads with %s, "
                         "READ_PRIMITIVES says %s\n"
                         % (list(have), list(READ_PRIMITIVES)))
        return False
    return True


def _returning_waits_ok():
    """True when RETURNING_WAITS is what the two owners' source does: the
    waits that return a false value at their deadline, so a wait added to an
    owner that returns instead of raising is not missed by rule WU."""
    here = os.path.dirname(os.path.abspath(__file__))
    have = set()
    for owner in (WAIT_OWNER, SCALE_OWNER):
        with open(os.path.join(here, os.path.basename(owner)),
                  encoding="utf-8") as fh:
            have |= _returning_waits(fh.read())
    if tuple(sorted(have)) != tuple(sorted(RETURNING_WAITS)):
        sys.stderr.write("check_test_waits: the owners' waits that return a false "
                         "value are %s, RETURNING_WAITS says %s\n"
                         % (sorted(have), list(RETURNING_WAITS)))
        return False
    return True


def selftest():
    """Plant the canaries; True when each is named for its rule and the
    clean files are not."""
    ok = _typing_methods_ok()
    ok = _read_primitives_ok() and ok
    ok = _returning_waits_ok() and ok
    ok = _needle_vocabulary_ok() and ok
    ok = _start_line_product_ok() and ok
    ok = _start_placement_canaries_ok() and ok
    ok = _owner_family_canaries_ok() and ok
    ok = _loop_tables_ok() and ok
    ok = _keeps_ok() and ok
    planted = _canaries()
    loop_rels = {os.path.join("tests", name) for name in WAIT_LOOP_CANARIES}
    needle_rels = {os.path.join("tests", name) for name in NEEDLE_CANARIES}
    helper_rels = {os.path.join("tests", name) for name in HELPER_CANARIES}
    value_rels = {os.path.join("tests", name) for name in WAIT_VALUE_CANARIES}
    with tempfile.TemporaryDirectory(prefix="waits.") as root:
        os.makedirs(os.path.join(root, "tests"))
        for rel, (text, _rule) in planted.items():
            _plant(root, rel, text)
        found = scan(root)
        ok = _helper_canaries_ok(found) and ok
        ok = _observe_canaries_ok(found) and ok
        for rel, (_text, rule) in sorted(planted.items()):
            hit = {r for (f, r) in found if f == rel}
            # The other rules' canaries wait with a bare call to keep to their
            # own subject; only WAIT_VALUE_CANARIES say what WU names.
            if rel not in value_rels:
                hit.discard(RULE_WAIT_VALUE)
            # Likewise the other rules' canaries wait on a family's words;
            # only NEEDLE_CANARIES say what WN names.
            if rel not in needle_rels:
                hit.discard(RULE_WAIT_NEEDLE)
            # Likewise the loop is the unit of WL: the other rules' canaries
            # hold loops that WL names too; only WAIT_LOOP_CANARIES say what
            # WL names and what it does not.
            if rel not in loop_rels:
                hit.discard(RULE_LOOP_WAIT)
            if rule is None and hit:
                sys.stderr.write("check_test_waits: clean file %s was named: %s\n"
                                 % (rel, sorted(hit)))
                ok = False
            # A deadline built on time.time() is also a clock of its own (WS).
            # The helper canaries hold waits that sleep, which are WR sites
            # too; WAIT_READ_CANARIES say what is and is not WR.
            also = {RULE_CLOCK, RULE_LOOP}
            if rel in NOT_DEADLINE_CANARIES and RULE_LOOP in hit:
                sys.stderr.write("check_test_waits: %s was named for rule %s: a "
                                 "timestamp or a stretched deadline is not one\n"
                                 % (rel, RULE_LOOP))
                ok = False
            if rel in helper_rels:
                also.add(RULE_WAIT_READS)
            # The loop canaries drain, read and sleep on purpose.
            if rel in loop_rels:
                also.update((RULE_WAIT_READS, RULE_WAIT_TURN))
            if rule is not None and (rule not in hit or hit - {rule} - also):
                sys.stderr.write("check_test_waits: canary %s named %s, want %s\n"
                                 % (rel, sorted(hit), rule))
                ok = False
    return ok


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--srcdir", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), ".."))
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--list", action="store_true",
                        help="print the swept rules' sites as allow lines")
    args = parser.parse_args(argv)
    if not selftest():
        return 1
    if args.selftest:
        print("check_test_waits: the canaries are named, the clean files are not")
        return 0
    root = os.path.abspath(args.srcdir)
    found = scan(root)
    if args.list:
        for (rel, rule), lines in sorted(found.items()):
            if rule in SWEPT_RULES:
                print("%s %s %d" % (rel, rule, len(lines)))
        return 0
    problems = report({k: v for k, v in found.items() if k[1] not in SWEPT_RULES})
    problems += over_the_allowance(found, read_allow(root))
    if problems:
        for line in problems:
            sys.stderr.write("check_test_waits: %s\n" % line)
        sys.stderr.write("check_test_waits: %d problem(s); use wpe_driver.wait_screen / "
                         "wait_until / wait_deadline and the owner's duration APIs\n"
                         % len(problems))
        if any(rule == RULE_PRODUCT for (_rel, rule) in found if found[(_rel, rule)]):
            sys.stderr.write("check_test_waits: rule %s has one reader in the product "
                             "(we_dap_sync.c) and one in the C tests "
                             "(tests/test_watchdog.h); a second one needs a design\n"
                             % RULE_PRODUCT)
        return 1
    print("check_test_waits: one owner decides how long a wait lasts")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
