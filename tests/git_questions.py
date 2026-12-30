"""The questions the editor puts to its git, by name, and the test seam rows that stand for a git that gave no answer.

The numbers are those of WS_GIT_QUESTIONS in we_ai_ws.c, and tests/check-git-question.sh fails when the two
differ.  A number is never reused.  The seam addresses a question by its number, so a row names the question it
means ("ignored") and not a count of starts.

    from git_questions import refused, unanswered
    more = refused("inside")            # every start of the question "inside" is refused, as by a sandbox that will not start
    more = unanswered("where", start=2) # from its second start on, git gives neither answer
"""

# One line per question, `"name": number,`; the checker reads these lines.
QUESTIONS = {
    "inside": 1,
    "ignored": 2,
    "tracked": 3,
    "untracked": 4,
    "ignored-list": 5,
    "unborn": 6,
    "checkpoint": 7,
    "edit-list": 8,
    "diff": 9,
    "hash": 10,
    "filter": 11,
    "link": 12,
    "show": 13,
    "signing": 14,
    "where": 15,
    "clean": 16,
    "ref": 17,
    "stage-ignored": 18,
    "commit": 19,
    "facts": 20,
    "marks": 21,
    "tool-ignored": 22,
    "kept-texts": 23,
    "take-up": 24,
    "rest": 25,
    "attrs-held": 26,
    "hook-names": 27,
}

FAULT_VAR = "XWPE_TEST_FAULT"
REFUSED_ROW = "git-refused"
UNANSWERED_ROW = "git-unanswered"
SANDBOX_REFUSED_ROW = "git-sandbox-refused"


def _row(row, question, start):
    """The environment of one seam row: from the @start-th start of @question on."""
    number = QUESTIONS[question]
    text = "%s:%d" % (row, number)
    if start != 1:
        text += "@%d" % start
    return {FAULT_VAR: text}


def refused(question, start=1):
    """Starts of @question end as when the sandbox that holds git would not start."""
    return _row(REFUSED_ROW, question, start)


def sandbox_refused(question, start=1):
    """As refused(), and the run remembers the refusal for that question's side, as a real refusal does."""
    return _row(SANDBOX_REFUSED_ROW, question, start)


def unanswered(question, start=1):
    """Starts of @question end as when git ran and gave neither answer."""
    return _row(UNANSWERED_ROW, question, start)
