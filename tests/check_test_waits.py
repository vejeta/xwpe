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
suffix), and no deadline written as time.time() + tmo (with or without a
factor).  A file asks wpe_driver.wait_screen, or takes its deadline from
wpe_driver.wait_deadline.

Rule WC: no call of one of the owner's waits (OWNER_WAITS: wait_screen,
wait_until, wait_for, holds_within, wait_trace, wait_box_keys, trace_order,
ended_within) passes a time that is already stretched (an argument that names
WAIT_SCALE or calls scaled(), or a name defined so, in the file or imported from
a file of the tree): the owner stretches it, so the wait would last the scale
twice.  A helper whose parameter reaches one of those waits is followed, so a
stretched time handed to the helper is named at the call of the helper.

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
(RETURNING_WAITS: wait_until, wait_screen, wait_trace, holds_within) drops
its value.  A wait that runs out returns False and the row goes on as if the
event had happened: it passes while the editor never did the thing.  A call
is a site when it stands alone as a statement (also behind `and` / `or` or
a conditional expression whose value is the statement's), is bound to a name
that nothing reads afterwards in that function, or is bound to `_`.  A call of
a row's own function that returns one of these waits' value (`def _seen(s, n):
return wait_screen(s, n)`, to a fixed point) is one too, by its plain name.  A call
in an assert, an if or while test, a return, an argument, an operand or a
name that is read later is read.  The waits that raise at the deadline
(wait_for, wait_box_keys, wait_text) cannot be dropped silently and are not
in the list; the self-test reads the two owners and fails unless the list is
their module-level wait_* and holds_* functions that return False, or another
such wait's value, at their deadline.  The match is by name or
attribute name, so `s.wait_screen(...)` is counted too.  It is swept.

Rules WS, WD, WE, WF, WR, WK, WT and WU are the swept ones: their sites are counted per file
in tests/test-waits.allow and a count may only fall.  WF reads the text of a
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
RULES = (RULE_READ, RULE_LOOP, RULE_DOUBLE, RULE_CLOCK, RULE_DURATION, RULE_END,
         RULE_PROGRAM, RULE_PRODUCT, RULE_WAIT_READS, RULE_BOX_KEYS,
         RULE_WAIT_TURN, RULE_WAIT_VALUE, RULE_WAIT_NEEDLE)
# The owner waits that return a false value when their time runs out, instead
# of raising (rule WU).  The self-test fails unless this tuple is what the two
# owners' source does.
RETURNING_WAITS = ("holds_within", "wait_screen", "wait_trace", "wait_until")
# The private methods of WpeSession that read the editor's terminal: the
# session's own turn of a wait.  A loop of a row's own that calls one of them
# reads the terminal, but takes its turn by hand (rule WT).  The self-test
# fails unless this tuple is what the driver has.
READ_PRIMITIVES = ("_drain", "_read_for")
# Rule WS: a reference to one of these of the time module is a clock of the
# row's own, whatever it is called (alias, from-import, getattr).
CLOCK_NAMES = ("sleep", "time", "monotonic", "perf_counter", "time_ns",
               "monotonic_ns", "perf_counter_ns")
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
    "trace_order": (["path", "first", "then", "tmo"], {"tmo"}),
    "ended_within": (["tmo"], {"tmo"}),
}
OWNER_WAITS = tuple(OWNER_WAIT_TIMES)
# A method of this name is the standard library's (Popen.wait(timeout=...),
# Event.wait), which takes real seconds, so a call of it is never followed as a
# helper even when a class of the tree has a method of the same name.
NOT_WAIT_HELPERS = ("wait",)
# wait_screen, _wait_screen and the "_text" copy of it; a name that merely
# starts with it (a wait for the screen to go quiet) is another wait.
WAIT_SCREEN_DEF = re.compile(r"^_?wait_screen(_text)?$")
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
    "loop_deadline.py": ('import time\n'
                         'def f(tmo):\n'
                         '    end = time.time() + tmo\n', RULE_LOOP),
    "loop_factor.py": ('import time\n'
                       'def f(tmo, W):\n'
                       '    end = time.time() + tmo * W\n', RULE_LOOP),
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
    "program_percent.py": ('PROG = "while True:\\n    time.sleep(%d)\\n" % 2\n', RULE_PROGRAM),
    "program_fstring.py": ('n = 2\n'
                           'PROG = f"  Thread.sleep({n});"\n', RULE_PROGRAM),
    "program_rust.py": ('PROG = "std::thread::sleep(std::time::Duration::from_secs(8));"\n',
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
    return {n.id for n in ast.walk(node) if isinstance(n, ast.Name)}


def _is_own_deadline(node):
    """True for time.time() + <an expression that names tmo>."""
    return (isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add)
            and _is_time_call(node.left)
            and TIMEOUT_NAME in _names_in(node.right))


def _is_wait_screen_def(node):
    return (isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))
            and WAIT_SCREEN_DEF.match(node.name) is not None)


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
    for node in ast.walk(tree):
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
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) and len(node.targets) == 1 \
                and isinstance(node.targets[0], ast.Name):
            assigned[node.targets[0].id] = node.value
    stretched = set(imported)
    grew = True
    while grew:
        grew = False
        for name, value in assigned.items():
            if name not in stretched and any(
                    _is_scaling(sub, stretched, aliases) for sub in ast.walk(value)):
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


def _forwarded_params(func, table):
    """The parameters of @func that appear in the time argument of a call, in
    @func, of a name of @table: where a time handed to @func ends up."""
    reaching = set()
    params = set(_own_params(func)) | {a.arg for a in func.args.kwonlyargs}
    for node in ast.walk(func):
        if isinstance(node, ast.Call) and _called_name(node) in table:
            for arg in _stretched_arguments(node, table[_called_name(node)]):
                reaching |= _names_in(arg) & params
    return reaching


def wait_helper_index(files):
    """{name: (parameters in call order, time parameters)}: OWNER_WAITS, and
    every function of {rel: _Facts} that passes one of its parameters on as
    the time of one of those, or of another such function, to a fixed point.
    Calls are matched by name, as the rest of the scan does."""
    table = dict(OWNER_WAIT_TIMES)
    changed = True
    while changed:
        changed = False
        for facts in files.values():
            for func in ast.walk(facts.tree):
                if not isinstance(func, (ast.FunctionDef, ast.AsyncFunctionDef)) \
                        or func.name in OWNER_WAIT_TIMES \
                        or func.name in NOT_WAIT_HELPERS \
                        or func.name.startswith("test_"):
                    continue
                reaching = _forwarded_params(func, table)
                known = table.get(func.name)
                if reaching and (known is None or not reaching <= known[1]):
                    merged = reaching | (known[1] if known else set())
                    table[func.name] = (_own_params(func), merged)
                    changed = True
    return table


def file_wait_helpers(facts, table):
    """@table (wait_helper_index) as @facts reads it: a function the file
    defines itself is read by its own body, so another file's helper of the
    same name does not stand in for it, and a local one that has a loop of its
    own (its time is a clock, not a parameter handed on) is no helper."""
    local = dict(table)
    funcs = [f for f in ast.walk(facts.tree)
             if isinstance(f, (ast.FunctionDef, ast.AsyncFunctionDef))
             and f.name not in OWNER_WAIT_TIMES and f.name not in NOT_WAIT_HELPERS]
    for func in funcs:
        local.pop(func.name, None)
    for _ in range(2):
        for func in funcs:
            reaching = _forwarded_params(func, local)
            if reaching:
                local[func.name] = (_own_params(func), reaching)
    return local


def _passes_stretched_time(node, stretched, aliases, helpers=None):
    """True for a call of one of OWNER_WAITS, or of a helper (@helpers,
    wait_helper_index), with a stretched time in the argument that is its
    time."""
    if not isinstance(node, ast.Call):
        return False
    spec = (helpers or OWNER_WAIT_TIMES).get(_called_name(node))
    if spec is None:
        return False
    return any(_is_scaling(sub, stretched, aliases)
               for arg in _stretched_arguments(node, spec) for sub in ast.walk(arg))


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
            for node in ast.walk(facts.tree):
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
    for node in ast.walk(tree):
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
        for node in ast.walk(tree):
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
    for node in ast.walk(tree):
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
    return {id(n.value) for n in ast.walk(tree)
            if isinstance(n, ast.Expr) and isinstance(n.value, ast.Constant)
            and isinstance(n.value.value, str)}


_DURATIONS = []

# The pieces of gui_owner.py that decide which names are durations.
_OWNER_ASSIGNS = ("PRODUCT_NAME_SUFFIXES", "_PRODUCT_NAMES")
_OWNER_FUNCTIONS = ("_scan_names", "product_duration_names")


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
    return scope["product_duration_names"]()


def _duration_names():
    """The environment variables and options of the product that hold a
    duration, read from the sources by the owner (gui_owner), once."""
    if _DURATIONS:
        return _DURATIONS[0]
    names = set(_owner_duration_names())
    top = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(top, "we_opt.c"), encoding="utf-8", errors="replace") as fh:
        names.update(re.findall(r'"(\w+Timeout)"', fh.read()))
    _DURATIONS.append(names)
    return names


def _is_duration_api_argument(node, parents):
    """True when @node is the first argument of product_duration,
    product_env or product_option_line."""
    parent = parents.get(id(node))
    return (isinstance(parent, ast.Call) and parent.args and parent.args[0] is node
            and _called_name(parent) in ("product_duration", "product_env",
                                         "product_option_line"))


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
    options = [n for n in durations if n.endswith("Timeout")]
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
    return {node.targets[0].id for node in ast.walk(tree)
            if isinstance(node, ast.Assign) and len(node.targets) == 1
            and isinstance(node.targets[0], ast.Name)
            and any(_reads_the_end(sub) for sub in ast.walk(node.value))}


def _is_end_read_assert(node, ended=frozenset()):
    """True for an assert whose test reads the end of a session once (see
    _reads_the_end), directly or through a name set from such a read."""
    if not isinstance(node, ast.Assert):
        return False
    if isinstance(node.test, ast.Name) and node.test.id in ended:
        return True
    return any(_reads_the_end(sub) for sub in ast.walk(node.test))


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
        self.parents = {id(child): parent for parent in ast.walk(tree)
                        for child in ast.iter_child_nodes(parent)}


def _own_nodes(func):
    """Every node of @func's body that is not inside a nested function, class
    or lambda: what the function itself does."""
    pending = list(ast.iter_child_nodes(func))
    while pending:
        node = pending.pop()
        if isinstance(node, _SCOPES):
            continue
        yield node
        pending.extend(ast.iter_child_nodes(node))


def _mentions_clock(node, facts, clockish):
    """True when @node reads a clock or a name that holds a time read."""
    for sub in ast.walk(node):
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
    for sub in ast.walk(test):
        if isinstance(sub, ast.Compare) and _mentions_clock(sub, facts, clockish):
            skip.update(id(n) for n in ast.walk(sub))
    plain = (set(facts.modules) | set(facts.names) | counters | clockish
             | _PLAIN_NAMES)
    return any(isinstance(sub, ast.Name) and id(sub) not in skip
               and sub.id not in plain for sub in ast.walk(test))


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


def _helper_names(facts, index, by_stem):
    """(names the file calls as delay helpers, {module alias: helper names
    of that module}): its own, and those it imports from a file of the tree
    by `from m import f`, `import m as x` or `from pkg import m`."""
    plain = set(index.get(facts.rel, ()))
    modules = {}
    for node in ast.walk(facts.tree):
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
    return [node for node in ast.walk(tree)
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
    if _called_name(node) in RETURNING_WAITS:
        return True
    return isinstance(node.func, ast.Name) and node.func.id in wrappers


def _value_goes_unused(node, parents):
    """True when the value of the expression @node is the value of a
    statement that drops it: an expression statement, reached through the last
    operand of a BoolOp and the branches of an IfExp."""
    parent = parents.get(id(node))
    while True:
        if isinstance(parent, ast.Expr):
            return True
        if isinstance(parent, ast.BoolOp) and parent.values[-1] is node:
            pass
        elif isinstance(parent, ast.IfExp) and node is not parent.test:
            pass
        else:
            return False
        node, parent = parent, parents.get(id(parent))


def _bound_names(call, parents):
    """The names a call's value is bound to when the call is the whole value
    of an assignment whose targets are all plain names, else None."""
    parent = parents.get(id(call))
    if isinstance(parent, ast.Assign) and parent.value is call:
        targets = parent.targets
    elif isinstance(parent, (ast.AnnAssign, ast.AugAssign)) and parent.value is call:
        targets = [parent.target]
    else:
        return None
    if not all(isinstance(t, ast.Name) for t in targets):
        return None
    return {t.id for t in targets}


def _is_read_after(scope, names, line):
    """True when one of @names is read (a Load) after @line in @scope."""
    return any(isinstance(n, ast.Name) and isinstance(n.ctx, ast.Load)
               and n.id in names and n.lineno > line
               for n in ast.walk(scope))


def _returns_a_wait(func, waits):
    """True when @func returns the value of a call of @waits, alone or as an
    operand of an `or` / `and` (`return wait_until(s, p) or p()`)."""
    for node in _own_nodes(func):
        if not isinstance(node, ast.Return) or node.value is None:
            continue
        value = node.value
        operands = value.values if isinstance(value, ast.BoolOp) else [value]
        if any(isinstance(o, ast.Call) and _called_name(o) in waits
               for o in operands):
            return True
    return False


def _wrapping_waits(tree):
    """The names of the functions of @tree that hand a wait's value back: a
    row's own `_seen(s, n)` that returns wait_screen(...), to a fixed point
    (a function that returns one's value is one too)."""
    funcs = [n for n in ast.walk(tree)
             if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef))]
    waits = set(RETURNING_WAITS)
    changed = True
    while changed:
        changed = False
        for func in funcs:
            if func.name not in waits and _returns_a_wait(func, waits):
                waits.add(func.name)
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
            elif names == {"_"} or not _is_read_after(scope, names, node.lineno):
                lines.append(node.lineno)
    return lines


def _returns_false_value(func, known):
    """True when @func hands a false value back at its deadline: it returns a
    constant False, or returns the call of a wait of @known."""
    for node in _own_nodes(func):
        if not isinstance(node, ast.Return) or node.value is None:
            continue
        value = node.value
        if isinstance(value, ast.Constant) and value.value is False:
            return True
        if isinstance(value, ast.Call) and _called_name(value) in known:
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
    at their deadline: a function named wait_* or holds_* that waits and
    returns False, or returns the call of one that does, to a fixed point."""
    funcs = [f for f in ast.parse(source).body
             if isinstance(f, ast.FunctionDef)
             and f.name.startswith(("wait_", "holds_"))]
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
KEY_METHODS = ("burst", "key", "paste")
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


def _typing_methods(source):
    """The public methods of class WpeSession in @source whose body writes to
    self.input_fd: the calls that type into the editor."""
    names = []
    for cls in ast.parse(source).body:
        if isinstance(cls, ast.ClassDef) and cls.name == "WpeSession":
            for func in cls.body:
                if isinstance(func, ast.FunctionDef) \
                        and not func.name.startswith("_") \
                        and any(isinstance(n, ast.Attribute)
                                and n.attr == "input_fd"
                                for n in ast.walk(func)):
                    names.append(func.name)
    return tuple(sorted(names))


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
    for node in ast.walk(facts.tree):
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
    for sub in ast.walk(node):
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
               for sub in ast.walk(node))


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
    for sub in ast.walk(loop):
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
    for node in ast.walk(facts.tree):
        if _is_needle_wait(node):
            strings = _strings_in(node, known)
        elif isinstance(node, ast.While):
            strings = _loop_needle_strings(node, known)
        else:
            continue
        if any(_needle_matches(s, lines) for s in strings):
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
    for node in ast.walk(ast.parse(text)):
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


def _parse_facts(source, rel, name):
    return _Facts(rel, ast.parse(source, filename=name))


def _extra_offences(tree, rel, found, durations, helpers=((), {})):
    """Rules WS, WD, WE and WF over @tree, added to @found.  @helpers is
    what the file calls as delay helpers (_helper_names)."""
    modules, names = _time_aliases(tree)
    selects = _select_aliases(tree)
    ended = _ended_names(tree)
    docs = _docstring_nodes(tree)
    parents = {id(child): parent for parent in ast.walk(tree)
               for child in ast.iter_child_nodes(parent)}
    owns_clock = rel in CLOCK_OWNERS
    for node in ast.walk(tree):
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
                    PROGRAM_SLEEP.search(text) or PROGRAM_CLOCK.search(text)):
                found[RULE_PROGRAM].append(line)
        if _builds_a_product_name(node, durations):
            found[RULE_DURATION].append(line)


def offences(source, rel, name="<source>", tree_helpers=None, box_index=None,
             wait_index=None, needle_lines=None):
    """{rule: [line, ...]} for the Python @source of the file @rel.

    @tree_helpers is helper_index's answer for the whole tree, @box_index
    _box_index's and @wait_index the pair (wait_helper_index's, the file's
    stretched_index entry); without them the file is read alone, so only its
    own delay helpers, constants, key functions and wait helpers are known.
    @needle_lines are the lines a waiting box writes (box_lines); without
    them they are read from the product this file belongs to."""
    facts = _parse_facts(source, rel, name)
    if needle_lines is None:
        needle_lines = box_lines(os.path.join(
            os.path.dirname(os.path.abspath(__file__)), ".."))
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
    if rel not in CLOCK_OWNERS:
        found[RULE_WAIT_READS].extend(_sleeps_in_wait_loops(facts))
        found[RULE_WAIT_TURN].extend(_reads_in_wait_loops(facts))
        found[RULE_BOX_KEYS].extend(
            _box_key_sites(facts, *box_index, tree_helpers[1]))
        known = _imported_constants(facts, box_index[0], tree_helpers[1])
        found[RULE_WAIT_NEEDLE].extend(
            _box_needle_sites(facts, known, needle_lines))
    aliases = _import_aliases(tree)
    wait_helpers, stretched = wait_index
    wait_helpers = file_wait_helpers(facts, wait_helpers)
    stretched = stretched | _stretched_names(tree, aliases)
    owns_scale = rel == SCALE_OWNER
    owns_wait = rel in (SCALE_OWNER, WAIT_OWNER)
    for node in ast.walk(tree):
        line = getattr(node, "lineno", None)
        if line is None:
            continue
        if not owns_scale and _reads_variable(node):
            found[RULE_READ].append(line)
        if not owns_wait and (_is_wait_screen_def(node) or _is_own_deadline(node)):
            found[RULE_LOOP].append(line)
        if _passes_stretched_time(node, stretched, aliases, wait_helpers):
            found[RULE_DOUBLE].append(line)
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
    for rel, text in sorted(sources.items()):
        hits = offences(text, rel, rel, tree_helpers, box_index,
                        (wait_helpers, stretched[rel]), needle_lines)
        for rule, lines in hits.items():
            if lines:
                found[(rel, rule)] = sorted(set(lines))
    found.update(c_offences(root))
    return found


def report(found):
    """The lines that name the offences, one per file and rule."""
    return ["%s: rule %s at line %s" % (rel, rule, ", ".join(map(str, lines)))
            for (rel, rule), lines in sorted(found.items())]


# The rules a sweep moves the sites of; their sites that are left are counted
# in the allow file and the count may only fall.
SWEPT_RULES = (RULE_CLOCK, RULE_DURATION, RULE_END, RULE_PROGRAM,
               RULE_WAIT_READS, RULE_BOX_KEYS, RULE_WAIT_TURN, RULE_WAIT_VALUE)


def read_allow(root):
    """{(file, rule): count} from the allow file (`file rule count`)."""
    allowed = {}
    path = os.path.join(root, ALLOW_FILE)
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


def over_the_allowance(found, allowed):
    """The lines for a swept rule with more sites than the allow file counts
    (a new one), and for a count above the measurement (stale: lower it)."""
    lines = []
    keys = set(allowed) | {k for k in found if k[1] in SWEPT_RULES}
    for rel, rule in sorted(keys):
        have = len(found.get((rel, rule), []))
        count = allowed.get((rel, rule), 0)
        if have > count:
            lines.append("%s: rule %s has %d site(s), %d allowed, at line %s"
                         % (rel, rule, have, count,
                            ", ".join(map(str, found[(rel, rule)]))))
        elif have < count:
            lines.append("%s: rule %s has %d site(s) and %s lists %d: lower it"
                         % (rel, rule, have, ALLOW_FILE, count))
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
    does, to a fixed point."""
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
                                    for a in ast.walk(n))
                            for n in ast.walk(f))}
        reading = set(selecting)
        changed = True
        while changed:
            changed = False
            for f in funcs:
                if f.name in reading:
                    continue
                if any(isinstance(n, ast.Call)
                       and isinstance(n.func, ast.Attribute)
                       and n.func.attr in reading for n in ast.walk(f)):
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
    ok = _owner_family_canaries_ok() and ok
    planted = _canaries()
    needle_rels = {os.path.join("tests", name) for name in NEEDLE_CANARIES}
    helper_rels = {os.path.join("tests", name) for name in HELPER_CANARIES}
    value_rels = {os.path.join("tests", name) for name in WAIT_VALUE_CANARIES}
    with tempfile.TemporaryDirectory(prefix="waits.") as root:
        os.makedirs(os.path.join(root, "tests"))
        for rel, (text, _rule) in planted.items():
            _plant(root, rel, text)
        found = scan(root)
        ok = _helper_canaries_ok(found) and ok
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
            if rule is None and hit:
                sys.stderr.write("check_test_waits: clean file %s was named: %s\n"
                                 % (rel, sorted(hit)))
                ok = False
            # A deadline built on time.time() is also a clock of its own (WS).
            # The helper canaries hold waits that sleep, which are WR sites
            # too; WAIT_READ_CANARIES say what is and is not WR.
            also = {RULE_CLOCK}
            if rel in helper_rels:
                also.add(RULE_WAIT_READS)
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
