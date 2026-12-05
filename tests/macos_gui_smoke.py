"""Graphical smoke for the macOS builds of xwpe (scenario SC-macos-28).

Standalone, like tests/test_macos_smoke.py: it prints one line per check,

      [PASS] item  -- note

and tests/harness/run.sh macos-platform macos-gui <variant> turns the lines
into a junit file for that variant.  The variant is the one argument:

    XWPE_BIN=/path/to/xwpe python3 tests/macos_gui_smoke.py libx11-compat
    XWPE_BIN=/path/to/xwpe python3 tests/macos_gui_smoke.py xquartz

XWPE_BIN names the xwpe of that build (default: ./xwpe).  The check the
scenario asks for is: a window appears, typed text and a UTF-8 line are
shown, File > Save writes them to disk, the menu bar opens by its Alt route,
and the editor quits with status 0.

The driver that does this on a Mac (a window server session, a way to type
into the window and read its pixels) is not written yet; it is the Mac work
of section 3 of the macos-platform change.  Until it is, this script says
SKIP with a reason that does not name the host, which the report reads as a
failure, never as a pass: a build that nobody drove must not look checked.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
VARIANTS = ("libx11-compat", "xquartz")
EDIT_CHECK = "open, edit, save and quit"
# The reason a Linux host gives; it names the host, so the report may read
# the row as a declared absence.
NOT_DARWIN = "needs a Darwin host, this is %s"
# The reason a Mac gives until the driver exists; it must not name the host.
NO_DRIVER = ("the graphical driver is not written; this check needs a Mac "
             "session that can type into the window and read it")


def report(status, item, note=""):
    """Print one check line in the form the smoke runner reads."""
    print("  [%-4s] %s  %s" % (status, item, ("-- " + note) if note else ""),
          flush=True)


def totals(results):
    """Print the totals line the runner looks for; return the exit status."""
    counts = {status: results.count(status) for status in ("PASS", "FAIL", "SKIP")}
    print("\n" + "=" * 72)
    print("  totals: PASS=%d  FAIL=%d  SKIP=%d"
          % (counts["PASS"], counts["FAIL"], counts["SKIP"]))
    return 1 if counts["FAIL"] else 0


def run(variant):
    """The checks of one variant; the list of their statuses."""
    if os.uname().sysname != "Darwin":
        report("SKIP", EDIT_CHECK, NOT_DARWIN % os.uname().sysname)
        return ["SKIP"]
    binary = os.environ.get("XWPE_BIN") or os.path.join(TOP, "xwpe")
    if not os.access(binary, os.X_OK):
        report("FAIL", EDIT_CHECK, "no xwpe for %s at %s" % (variant, binary))
        return ["FAIL"]
    report("SKIP", EDIT_CHECK, NO_DRIVER)
    return ["SKIP"]


def main(argv):
    if len(argv) != 2 or argv[1] not in VARIANTS:
        sys.stderr.write("usage: macos_gui_smoke.py %s\n" % "|".join(VARIANTS))
        return 2
    return totals(run(argv[1]))


if __name__ == "__main__":
    sys.exit(main(sys.argv))
