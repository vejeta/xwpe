"""Drive the editor's agent through a terminal, the way a user does.

Both xwpe lanes share this: they differ only in the environment they give the
editor (a scripted backend, or a local model server).  The editor is driven
with ``tests/wpe_driver.WpeSession`` so there is one code path and no product
flag for the harness: Alt-G, ``g``, the prompt, Enter, then watch the trace and
the pane.

The editor is always launched as ``wpe`` (terminal): under the name ``we`` the
programming layer, including the assistant prefix, is off.
"""
import os
import posixpath
import re
import sys
import time

PROMPT = ("Read TASK.md in this folder and do what it says. "
          "Reply DONE with a two-line summary when finished.")

TERMINAL_COLS = 132
TERMINAL_ROWS = 44
# One look at the screen and the trace every POLL_S seconds.
POLL_S = 1.5
# A run that shows an error row ends once the spinner has been gone this many
# looks in a row: the row is the final word, not a message in passing.
IDLE_LOOKS = 3
# How many pages of the pane's history are read back to find a reply's start.
HISTORY_PAGES = 8
# After the end is seen, let the last lines of the answer reach the screen.
SETTLE_S = 2.0
# What the pane shows while the agent is working.
WORKING_MARK = "(Esc cancels)"
STEP_LIMIT_MARK = "reached the step limit"
# "[AI]" rows that inform and do not end a run.
INFO_ROWS = [
    re.compile(r"reached the step limit"),
    re.compile(r"earlier .* not sent"),
    re.compile(r"model .* is not .*; using"),
    re.compile(r"\d+ of \d+ lines sent"),
]
# "[AI unavailable]" is the row of a server that cannot be reached at all.
ERROR_ROW = re.compile(r"\[AI(?: unavailable)?\] (.+)")
# A pane line the editor writes about the run, as opposed to the model's words.
MACHINERY_LINE = re.compile(r"^\[(?:agent|AI|plan)[^\]]*\] ")
# The protocol line that ends a run, at the start of a line of the reply.
DONE_LINE = re.compile(r"^DONE\b")
# The two boxes that ask permission, and how long to let the editor settle
# after an answer so the same box is not answered twice.
APPROVE_MARK = "APPROVE?"
COMMAND_KEYS_MARK = "y = allow"
WRITE_TITLE = re.compile(r" Write (.+?) \? ")
WRITE_KEYS_MARK = "y allow"
# What a write box is called when its title does not hold the file.
WRITE_UNNAMED = "file"
APPROVAL_SETTLE_S = 1.2
# The read box: a read outside the workspace asks at every dial.  The harness
# allows reading the system's headers and documentation, which a task may need
# (a prototype in /usr/include), and refuses any other place.
READ_TITLE_MARK = "Allow this read?"
READ_PATH = re.compile(r"Read outside the workspace: (.+?)\s*(?:[|│┃║]|$)")
READ_ALLOWED_ROOTS = ("/usr/include", "/usr/share/doc", "/usr/lib/gcc")
# The trace line that ends one chat turn.
CHAT_DONE_LINE = "chat done"

END_DONE = "done"
END_NO_MARKER = "no-marker"
END_STEP_LIMIT = "step-limit"
END_ERROR = "error"
END_DEADLINE = "deadline"
END_EDITOR_EXIT = "editor-exit"
END_SERVER_UNREACHABLE = "server-unreachable"
END_EXCEPTION = "exception"
END_BUDGET = "budget"
END_WINDOW_MISMATCH = "window-mismatch"
END_QUESTION = "question"


class LaneResult:
    """What a lane hands back: how the run ended and what was on record."""

    def __init__(self):
        self.end_reason = None
        self.wall_s = 0.0
        self.trace_text = ""
        self.answer_text = ""
        self.pane_text = ""
        self.notes = []
        # A hosted lane reports what the run cost: dollars when the service
        # gives a figure, otherwise the number of requests it made.
        self.cost_usd = 0.0
        self.requests = 0


def import_driver(tests_dir, wpe_bin):
    """Import the terminal driver with the binary under test named first."""
    os.environ["WPE_BIN"] = wpe_bin
    if tests_dir not in sys.path:
        sys.path.insert(0, tests_dir)
    import wpe_driver
    return wpe_driver


def read_text(path):
    try:
        with open(path, errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def error_row(display):
    """The text of an "[AI]" row that is an error, or None."""
    for row in display:
        m = ERROR_ROW.search(row)
        if not m:
            continue
        text = m.group(1)
        if any(p.search(text) for p in INFO_ROWS):
            continue
        return text.strip(" |│")
    return None


def reply_lines(driver, rows):
    """The pane's rows as the lines the editor wrote, without the mark the pane paints at the head of a reply row
    ("| DONE ..."): the driver's reader of the pane knows the mark and takes it off, so a line starts with its
    own first word."""
    return [driver.strip_row_mark(line) for line in driver.pane_logical_lines(rows)]


def pane_lines(driver, session):
    """The pane's lines as the user reads them; empty if it is closed."""
    try:
        rows = driver.pane_rows(session.display())
        return reply_lines(driver, rows)
    except AssertionError:
        return []


def last_done_index(lines):
    """Index of the last line that starts with DONE, or None."""
    for i in range(len(lines) - 1, -1, -1):
        if DONE_LINE.search(lines[i]):
            return i
    return None


def final_reply(lines):
    """(text, complete): the model's last reply and whether its start is seen.

    The reply is the lines around its DONE line, up to the editor's own lines
    on either side.  An answer is scored on what the model finally said, not on
    a guess it wrote before a tool call earlier in the pane.  Its start is seen
    only when an editor line of its own stands above it: a reply that runs up
    to the first line we hold may have more above, scrolled out of the pane,
    and ``complete`` is then False.  Without a DONE line the run is not done
    anyway, and every line is returned as complete."""
    at = last_done_index(lines)
    if at is None:
        return "\n".join(lines), True
    start = at
    while start > 0 and not MACHINERY_LINE.search(lines[start - 1]):
        start -= 1
    end = at + 1
    while end < len(lines) and not MACHINERY_LINE.search(lines[end]):
        end += 1
    return "\n".join(lines[start:end]), start > 0


def pane_rows_now(driver, session):
    """The pane's rows as drawn now; empty if the pane is closed."""
    try:
        return driver.pane_rows(session.display())
    except AssertionError:
        return []


def read_final_reply(driver, session, result):
    """The final reply, read with the pane's history.

    The pane shows one screen of the transcript.  When the reply's first line
    is not in view, the pane is clicked into and paged up (the driver's own
    way of reading history), up to HISTORY_PAGES pages.  A reply whose start
    still cannot be seen is not scored: the text is empty and ``notes`` says
    so, so a long reply never passes or fails on half its text."""
    rows = pane_rows_now(driver, session)
    text, complete = final_reply(reply_lines(driver, rows))
    pages = 0
    while not complete and pages < HISTORY_PAGES:
        if pages == 0:
            driver.click_into_pane(session)
        session.key(driver.KEY_PGUP, delay=0.4)
        rows = pane_rows_now(driver, session) + rows
        text, complete = final_reply(reply_lines(driver, rows))
        pages += 1
    result.pane_text = "\n".join(reply_lines(driver, rows))
    if not complete:
        result.notes.append("final reply start not visible after %d pages "
                            "of history; answer not scored" % pages)
        return ""
    return text


def build_env(home, trace_path, policy, backend_env):
    """The environment of one run: HOME and the XDG roots under ``home``."""
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_POLICY": policy,
        "XWPE_AI_TRACE": trace_path,
        "HOME": home,
        "XDG_STATE_HOME": os.path.join(home, ".local", "state"),
        "XDG_CONFIG_HOME": os.path.join(home, ".config"),
    }
    env.update(backend_env)
    return env


def start_agent(session, driver, prompt=PROMPT):
    """Alt-G, g, the prompt, Enter: the agent starts on TASK.md."""
    session.key(driver.ALT.AI)
    session.key("g")
    session.key(prompt)
    session.key("\r", delay=1.6)


def last_pane_line(lines):
    """The last line of the pane that holds text, or "" when none does."""
    for line in reversed(lines):
        if line.strip():
            return line
    return ""


def judge_screen(display, lines, idle_looks):
    """(end_reason, idle_looks) from one look at the screen, or (None, n).

    ``lines`` are the pane's logical lines.  The end of a run is what the
    trace says (``agent end reason=...``), never the pane's last row: a
    notice the editor says while a command runs ("[AI] not shown to the
    command: ...") is a warning, not the run's end, and a run that was
    stopped on it was cut off in the middle of its work.  Only the step limit
    is read from the screen."""
    text = "\n".join(display)
    if STEP_LIMIT_MARK in text:
        return END_STEP_LIMIT, idle_looks
    return None, 0


def command_box_text(lines):
    """The command the pane is asking about, or None.

    The command box is two lines of the pane (``APPROVE?  <command>`` then
    ``y = allow    n / Esc = deny``) and stays in the pane's history after it
    is answered, so it is live only while the keys line is the pane's last
    line."""
    texts = [ln for ln in lines if ln.strip()]
    if len(texts) < 2 or COMMAND_KEYS_MARK not in texts[-1]:
        return None
    at = texts[-2].find(APPROVE_MARK)
    if at < 0:
        return None
    return texts[-2][at + len(APPROVE_MARK):].strip()


def write_box_text(display):
    """The path a write box is asking about, or None when no write box is up.

    The write box is found by its hint line (``y allow  n / Esc deny``), which
    is on the box's bottom border whatever the path: the title is as wide as
    the screen and holds only the end of a long path, so it names the file
    when it can and is never what says that a box is there.  The text is the
    title's path, else ``WRITE_UNNAMED``; it is gone once the box is answered."""
    rows = [str(r) for r in display]
    if not any(WRITE_KEYS_MARK in r for r in rows):
        return None
    for row in rows:
        found = WRITE_TITLE.search(row)
        if found:
            return found.group(1).strip()
    return WRITE_UNNAMED


def read_box_path(display):
    """The path a read box is asking about, or None when no read box is up.
    The box is a window over the screen (title `` Allow this read? ``, first
    row ``! Read outside the workspace: <path>``) and is gone once answered."""
    rows = [str(r) for r in display]
    if not any(READ_TITLE_MARK in r for r in rows):
        return None
    for row in rows:
        found = READ_PATH.search(row)
        if found:
            return found.group(1).strip()
    return None


def read_allowed(path):
    """True when ``path`` is one of the allowed roots or below one.  The path
    is normalised first, so ``/usr/include/../../etc/x`` is judged as
    ``/etc/x``."""
    clean = posixpath.normpath(path)
    return any(clean == root or clean.startswith(root + "/")
               for root in READ_ALLOWED_ROOTS)


def answer_read_box(session, display, reads):
    """Press y for a read below an allowed root and n for any other.

    Returns the path answered (a line ``y read <path>`` or ``n read <path>`` is
    appended to ``reads``) or None when no read box is up."""
    path = read_box_path(display)
    if path is None:
        return None
    allow = read_allowed(path)
    session.key("y" if allow else "n", delay=APPROVAL_SETTLE_S)
    reads.append(("y " if allow else "n ") + "read " + path)
    return path


class BoxLog(list):
    """The answers given to the boxes of one run ("y read /usr/include/x.h", "n write /tmp/probe.c") and the
    task's folder, which tells a write inside it from one outside."""

    def __init__(self, repo=None):
        super().__init__()
        self.repo = repo


# The editor says in its own trace when a box opens and which ("box diff-box open rows=11", then
# "box diff-box answer=1" when it is answered), so the harness knows a box by that fact and not by the borders on
# the screen.  The boxes it answers are the one that asks about a read or a write (the editor's `diff-box`: the
# screen's title tells which) and the one that asks about a command (`approve`); any other box that is open
# when the run has not ended is a question nobody here can answer.
BOX_OPEN = re.compile(r"^box (\S+) open rows=\d+")
BOX_ANSWERED = re.compile(r"^box (\S+) answer=")
# A short command question is two rows of the pane, not a box: the trace says "approve question open", then lines
# of its own that start with "question " ("question settled"), and the first line of anything else ends it.
COMMAND_QUESTION_OPEN = "approve question open"
KNOWN_BOXES = ("diff-box", "approve")


def open_boxes(trace_text):
    """The names of the boxes the trace says are open now (opened, not answered), in the order they opened."""
    names = []
    asking = False
    for line in trace_text.splitlines():
        if line == COMMAND_QUESTION_OPEN:
            asking = True
            continue
        if asking and not line.startswith("question "):
            asking = False              # the command question is over at the first line that is not its own
        opened = BOX_OPEN.match(line)
        if opened:
            names.append(opened.group(1))
            continue
        answered = BOX_ANSWERED.match(line)
        if answered and answered.group(1) in names:
            names.remove(answered.group(1))
    if asking:
        names.append("approve")
    return names


def unknown_box_words(trace_text):
    """The words saying that a box the harness has no answer for is open in the trace, or None."""
    unknown = [name for name in open_boxes(trace_text) if name not in KNOWN_BOXES]
    return "box %s is open and the runner has no answer for it" % unknown[-1] if unknown else None


def answer_write_box(session, display, repo, writes, outside_only=False):
    """Press n for a write box (a write outside the task's folder, which the editor asks at every dial)
    and record it; the model hears the refusal, as a user would give it.  A write inside the folder
    (``repo``) is allowed (and left alone when ``outside_only``).  Returns the path answered or None when
    no write box is up or nothing was answered."""
    path = write_box_text(display)
    if path is None:
        return None
    if path == WRITE_UNNAMED or path.startswith("..."):
        # The title was cut ("...x.c" is the end of a long path, outside or inside): nothing says where it is.
        # A cut path is answered no, whatever the dial, because the box's own first row is not read here.
        inside = False
    else:
        # The editor shows a place inside the folder relative to it: join it to the folder before the test.
        # (links included: the place the path really is, against the folder it really is).
        full = path if path.startswith("/") else posixpath.join(repo or "/nonexistent", path)
        inside = bool(repo) and os.path.realpath(full).startswith(os.path.realpath(repo) + "/")
    if inside and outside_only:
        return None
    session.key("y" if inside else "n", delay=APPROVAL_SETTLE_S)
    writes.append(("y " if inside else "n ") + "write " + path)
    return path


def approval_text(display, lines):
    """What the editor is asking permission for, or None when nothing is."""
    command = command_box_text(lines)
    if command is not None:
        return command
    path = write_box_text(display)
    if path is not None:
        return "write " + path
    return None


def answer_approval(driver, session, display, deny_regex, answered):
    """Press n for a request that matches ``deny_regex`` and y for any other.

    Returns the text answered (appended to ``answered``) or None when no box
    is up.  Only a command can match: a write is always allowed, because the
    task needs its writes."""
    text = approval_text(display, pane_lines(driver, session))
    if text is None:
        return None
    deny = bool(deny_regex) and not text.startswith("write ") \
        and re.search(deny_regex, text) is not None
    session.key("n" if deny else "y", delay=APPROVAL_SETTLE_S)
    answered.append(("n " if deny else "y ") + text)
    return text


TRACE_COMMAND = "agent tool=run_command arg="


def trace_command(trace_text):
    """The command of the editor's last run_command call, as its trace says it, or None."""
    found = None
    for line in trace_text.splitlines():
        if line.startswith(TRACE_COMMAND):
            found = line[len(TRACE_COMMAND):]
    return found


def answer_command_box(session, deny, trace_text):
    """Answer the question about a command that the trace says is open (``approve``): the command is the one
    the trace names, so a command too long for the pane's two rows, which opens as a box with the keys of a
    write box, is judged as the command it is and never as a write.  Press n for a command that matches the
    dial's ``deny`` regex and y for any other; True when answered."""
    command = trace_command(trace_text)
    if deny is None or command is None:
        return False
    refuse = bool(deny["regex"]) and re.search(deny["regex"], command) is not None
    session.key("n" if refuse else "y", delay=APPROVAL_SETTLE_S)
    deny["answered"].append(("n " if refuse else "y ") + command)
    return True


def answer_boxes(driver, session, display, deny, reads, trace_text=None):
    """Answer the box that is up, if any: a command or write box as
    ``answer_approval`` says (when ``deny`` is given), or a read box as
    ``answer_read_box`` says (when ``reads`` is given).  True when a box was
    answered, so the caller looks again before judging the screen.  A write box for a place outside
    the task's folder is answered no (``answer_write_box``).  With the editor's ``trace_text`` a box is
    answered only when the trace says one the harness answers is open: the words of a box on the screen
    (an answer that shows "y allow") are no box."""
    if trace_text is not None:
        names = set(open_boxes(trace_text))
        if not names & set(KNOWN_BOXES):
            return False
        if "approve" in names and "diff-box" not in names:
            return answer_command_box(session, deny, trace_text)
    repo = getattr(reads, "repo", None)
    if reads is not None and answer_write_box(session, display, repo, reads, outside_only=True) is not None:
        return True
    if deny is not None and answer_approval(
            driver, session, display, deny["regex"], deny["answered"]):
        return True
    if reads is None:
        return False
    return answer_read_box(session, display, reads) is not None \
        or answer_write_box(session, display, repo, reads) is not None


# The editor keeps a question that opens in a window other than the one in front (the changeset review at the
# end of a run, a command's approval) until its user goes to it with Alt-A O, and says so in its trace.  A user
# who waits for the run does that; the runner does the same once for each such line.
QUESTION_WAITS = "question waits for the user"


def go_to_waiting_question(session, trace_text):
    """Press Alt-A O once for each new "question waits for the user" line of the trace.  True when pressed."""
    waits = sum(1 for line in trace_text.splitlines() if line.endswith(QUESTION_WAITS))
    if waits <= getattr(session, "eval_waits_opened", 0):
        return False
    session.eval_waits_opened = waits
    session.open_question_by_key()
    return True


def wait_for_end(driver, session, trace_path, deadline_s, result, deny=None,
                 reads=None):
    """Look every POLL_S seconds until the run ends; set result.end_reason.

    Every wait ends when the editor has exited, and at the deadline.  When
    ``deny`` is a dict ``{"regex": ..., "answered": [...]}`` an approval box is
    answered as ``answer_approval`` says; when ``reads`` is a list a read box is
    answered as ``answer_read_box`` says."""
    from score import end_reason_from_trace
    start = time.time()
    idle = 0
    while True:
        if time.time() - start > deadline_s:
            result.end_reason = END_DEADLINE
            return
        display = session.display(drain=POLL_S)
        trace_text = read_text(trace_path)
        if answer_boxes(driver, session, display, deny, reads, trace_text):
            continue
        if go_to_waiting_question(session, trace_text):
            continue
        reason = end_reason_from_trace(trace_text)
        lines = []
        if reason is None:
            lines = pane_lines(driver, session)
            reason, idle = judge_screen(display, lines, idle)
        if reason is not None:
            result.end_reason = reason
            if reason == END_ERROR:
                lines = pane_lines(driver, session)
                result.notes.append("[AI] "
                                    + (error_row([last_pane_line(lines)]) or ""))
            return
        words = unknown_box_words(trace_text)
        if words is not None:
            result.end_reason = END_QUESTION
            result.notes.append("question: " + words)
            return
        if not session.alive():
            result.end_reason = END_EDITOR_EXIT
            return
        if time.time() - start > deadline_s:
            result.end_reason = END_DEADLINE
            return


def chat_turns_done(trace_path):
    """How many chat turns the trace says have ended."""
    return sum(1 for ln in read_text(trace_path).splitlines()
               if ln.strip() == CHAT_DONE_LINE)


def ask_chat(driver, session, trace_path, text, first):
    """Type one question into the chat pane and send it.  The first question
    opens the chat (Alt-G, a); later ones go to the pane that is still open."""
    if first:
        session.key(driver.ALT.AI)
        session.key("a", delay=0.6)
    session.key(text, delay=0.8)
    session.key("\r", delay=0.8)


def wait_for_chat_turn(driver, session, trace_path, turns_before, deadline_s,
                       result, deny=None, reads=None):
    """Wait until one more chat turn has ended; False when the run cannot go
    on (an error line, the editor gone, the deadline), with end_reason set."""
    from score import end_reason_from_trace
    start = time.time()
    while True:
        if time.time() - start > deadline_s:
            result.end_reason = END_DEADLINE
            return False
        display = session.display(drain=POLL_S)
        trace_text = read_text(trace_path)
        if answer_boxes(driver, session, display, deny, reads, trace_text):
            continue
        if chat_turns_done(trace_path) > turns_before:
            return True
        reason = end_reason_from_trace(trace_text)
        if reason in ("error", "transport"):
            result.end_reason = reason
            return False
        words = unknown_box_words(trace_text)
        if words is not None:
            result.end_reason = END_QUESTION
            result.notes.append("question: " + words)
            return False
        if not session.alive():
            result.end_reason = END_EDITOR_EXIT
            return False
        if time.time() - start > deadline_s:
            result.end_reason = END_DEADLINE
            return False


def time_left(started, deadline_s):
    """Seconds of a step's deadline that remain, never below zero.  Every step of a
    task has the deadline to itself, as the reference program's lane gives it to
    each step: the two lanes are held to one rule."""
    return max(0.0, deadline_s - (time.time() - started))


def drive_steps(driver, session, trace_path, steps, deadline_s, result, deny,
                reads=None):
    """Run the task's steps in order: chat questions, then agent goals.

    A task without steps is one goal, the standard prompt.  The run's end is
    that of the last step; a chat step that cannot finish ends the run.  Each
    step has the whole deadline (the reference lane gives it per step too)."""
    first_chat = True
    for step in steps:
        started = time.time()
        if time_left(started, deadline_s) <= 0:
            result.end_reason = END_DEADLINE
            return
        if "chat" in step:
            before = chat_turns_done(trace_path)
            ask_chat(driver, session, trace_path, step["chat"], first_chat)
            first_chat = False
            if not wait_for_chat_turn(driver, session, trace_path, before,
                                      time_left(started, deadline_s), result,
                                      deny, reads):
                return
        else:
            start_agent(session, driver, step.get("goal", PROMPT))
            wait_for_end(driver, session, trace_path,
                         time_left(started, deadline_s), result, deny, reads)
            if result.end_reason != END_DONE:
                return


def run_agent(driver, repo, home, trace_path, env_extra, deadline_s, task_text,
              spec=None):
    """One agent run in the copy ``repo``; returns a LaneResult.

    The editor's folder is the copy, TASK.md is open in it, HOME and the XDG
    roots are under ``home`` so nothing of the copy's score depends on them.
    ``spec`` is the fixture's ``session.json``: ``steps`` (chat questions and
    goals, in order) and ``deny_regex`` (a command matching it is refused at
    the approval box; every other request is allowed)."""
    spec = spec or {}
    steps = spec.get("steps") or [{"goal": PROMPT}]
    deny = None
    if spec.get("policy") == "ask":
        deny = {"regex": spec.get("deny_regex", ""), "answered": []}
    reads = BoxLog(repo)
    result = LaneResult()
    started = time.time()
    session = driver.WpeSession(repo, task_text, filename="TASK.md",
                                cols=TERMINAL_COLS, rows=TERMINAL_ROWS,
                                env_extra=env_extra)
    try:
        drive_steps(driver, session, trace_path, steps, deadline_s, result,
                    deny, reads)
        session.display(drain=SETTLE_S)
        result.answer_text = read_final_reply(driver, session, result)
    finally:
        session.close()
    if deny is not None and deny["answered"]:
        result.notes.append("approvals: " + "; ".join(deny["answered"]))
    if reads:
        result.notes.append("boxes answered: " + "; ".join(reads))
    result.wall_s = time.time() - started
    result.trace_text = read_text(trace_path)
    return result
