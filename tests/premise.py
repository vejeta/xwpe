"""The one place a row skips for a premise the editor decides.

A row about a long overlay path needs the editor to use a long TMPDIR; whether
it does is the editor's to say (it writes `run folder ...` and, when it
refuses the folder, `run folder: TMPDIR refused ...` to its trace).  A row
that guessed the answer before the editor ran, with a copy of the editor's
rules, skipped for a reason the editor never gave, or ran and waited out its
budget for a premise that was not there.  The row starts the editor, asks it,
and skips here with the editor's own line as the reason.
"""
import pytest


def skip_unless(holds, said):
    """Skip the row, naming @said (the editor's own words), unless @holds.

    @said is never a guess of the row: it is the line the editor wrote, so a
    skip in a report says what the editor decided."""
    if not holds:
        pytest.skip(said or "the editor said nothing of why")
