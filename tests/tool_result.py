"""The head of the message that carries a tool's result to the model.

A result that came from a file, a command or a web page opens `TOOL RESULT (data, from: <place>):`; one that
holds only the editor's own words opens `TOOL RESULT:`.  Rows that assert on the body read it through here, so
the body is compared whole and the head is asserted by the rows that are about the label.
"""
import re

HEAD = re.compile(r"^TOOL RESULT(?: \(data, from: [^)\n]*\))?:")
# What the mock backend's log shows of the newest message: the same head after "last=".
TRACE_HEAD = "last=TOOL RESULT"


def is_result(content):
    """Is this message the one that carries a tool's result, labelled or not?"""
    return HEAD.match(content) is not None


def plain(content):
    """The message with its label taken off: `TOOL RESULT (data, from: x):` becomes `TOOL RESULT:`."""
    return HEAD.sub("TOOL RESULT:", content, count=1)


def origin(content):
    """The place the label names, or None for a plain head."""
    m = re.match(r"^TOOL RESULT \(data, from: ([^)\n]*)\):", content)
    return m.group(1) if m else None
