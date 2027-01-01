"""Which java the Scala tools run: the one the trace, the message and the
decision are about.

scala-cli starts its JVM from JAVA_HOME when that is set, and from the java on
PATH only when it is not.  The editor therefore judges JAVA_HOME's java (not
the PATH one) and says it chose that one in its trace line "scala jdk <java>".

Every JDK here is a stand-in folder whose bin/java only prints a version
banner; no real JDK is run.  Alt-Q E on a .scala file reaches the pin before
anything of a real server is needed (`metals` and `scala-cli` are stand-ins
that end at once).
"""
import glob
import os
import stat
import types

import pytest

import gui_owner
from wpe_driver import (WpeSession, pane_rows_drawn, pane_says, wait_until,SERVER_JDK_KEY, SERVER_START_ASKED, SERVER_START_HEADING,
                        SERVER_START_READS, SERVER_START_RUN_IT, SERVER_TRACE_NAME)

PROG = (
    "object Hello:\n"
    "  def main(args: Array[String]): Unit =\n"
    "    println(\"hi\")\n"
)
ALT_Q = "\033q"           # the language-server prefix
TRACE_WAIT_S = 20

# What a machine with a supported JDK installed does about a too-new one: the
# editor looks in these places and pins the first LTS it finds.
LTS_PLACES = ("/usr/lib/jvm/*21*", "/usr/lib/jvm/*17*",
              "/Library/Java/JavaVirtualMachines/*21*",
              "/Library/Java/JavaVirtualMachines/*17*")


def _machine_has_an_lts():
    return any(glob.glob(p) for p in LTS_PLACES)


def _script(path, text):
    with open(path, "w") as fh:
        fh.write(text)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR | stat.S_IXGRP)


def _banner_script(major):
    return "#!/bin/sh\necho 'openjdk version \"%d.0.1\" 2026-01-01' >&2\n" % major


def _jdk(root, name, major):
    """A stand-in JDK folder: @name/bin/java prints the banner of @major."""
    home = os.path.join(root, name)
    os.makedirs(os.path.join(home, "bin"))
    _script(os.path.join(home, "bin", "java"), _banner_script(major))
    return home


def _tools(root, path_java_major):
    """A bin folder with the java the PATH names and the two tools Alt-Q E
    looks for, which end at once."""
    tools = os.path.join(root, "tools")
    os.makedirs(tools)
    _script(os.path.join(tools, "java"), _banner_script(path_java_major))
    _script(os.path.join(tools, "metals"), "#!/bin/sh\nexit 0\n")
    _script(os.path.join(tools, "scala-cli"), "#!/bin/sh\nexit 0\n")
    return tools


def _chosen(workdir):
    """The value of the last "scala jdk" line of the editor's trace, or None."""
    try:
        with open(os.path.join(workdir, SERVER_TRACE_NAME)) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return None
    prefix = SERVER_JDK_KEY + " "
    said = [l[len(prefix):].strip() for l in lines if l.startswith(prefix)]
    return said[-1] if said else None


def _start_server(tmp_path, java_home, path_java_major):
    """Open a Scala file, press Alt-Q E, and return (chosen, screen, root):
    what the trace says the editor chose, the screen's text, the root of the
    stand-in folders."""
    root = str(tmp_path / "jdks")
    os.makedirs(root)
    tools = _tools(root, path_java_major)
    work = str(tmp_path / "work")
    os.makedirs(work)
    env = {"PATH": tools + ":/usr/bin:/bin"}
    env["JAVA_HOME"] = java_home          # None: the variable is removed
    # Tall: the words about the JDK, more rows the longer the path, stay in
    # Messages when the lines of the server's start come after them.
    with WpeSession(work, PROG, filename="Hello.scala", wait=2.0, rows=60,
                    env_extra=env, answer_server_start=True) as w:
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=0.4)
        said = wait_until(w, lambda: _chosen(work) is not None, TRACE_WAIT_S,
                          what="the editor's choice of java in its trace")
        assert said, "the editor wrote no 'scala jdk' line:\n" + \
            "\n".join(w.display())
        text = "\n".join(pane_rows_drawn(w, "Messages"))
        return _chosen(work), text


def test_a_trace_the_row_names_is_the_trace_a_scala_session_gets(tmp_path,
                                                                 request):
    """A row that names its trace through row_env keeps it: the helper that
    gives a Scala session a default trace does not replace the row's."""
    mine = str(tmp_path / "mine.trace")
    gui_owner.current().row_env(request)["XWPE_UI_TRACE"] = mine
    work = str(tmp_path / "work")
    os.makedirs(work)
    with WpeSession(work, PROG, filename="Hello.scala", wait=1.0) as w:
        assert w.ui_trace == mine, w.ui_trace


def test_the_start_box_is_answered_once_it_reads_keys(tmp_path):
    """The heading of the box is on the screen before the box has dropped
    what was typed ahead of it: an answer sent then is lost.  A terminal that
    hands the box over in pieces shows it that way."""
    trace = tmp_path / "trace"
    keys, sent = os.pipe()
    os.set_blocking(keys, False)
    session = WpeSession.__new__(WpeSession)
    session.answer_server_start = True
    session.ui_trace = str(trace)
    session.input_fd = sent
    session.screen = types.SimpleNamespace(display=["  " + SERVER_START_HEADING])
    try:
        # A start box he answered before this one.
        trace.write_text("%smetals\n%s0 pasted=0\n%smetals\n"
                         % (SERVER_START_ASKED, SERVER_START_READS, SERVER_START_ASKED))
        session._answer_server_box()
        with pytest.raises(BlockingIOError):
            os.read(keys, 16)
        with open(trace, "a") as fh:
            fh.write("%s0 pasted=0\n" % SERVER_START_READS)
        session._answer_server_box()
        session._answer_server_box()
        assert os.read(keys, 16) == SERVER_START_RUN_IT.encode()
    finally:
        os.close(keys)
        os.close(sent)


def test_java_home_names_the_java_the_trace_names(tmp_path):
    """A JAVA_HOME that is usable is the java the tools run, even when the
    PATH one is too new: the trace names it."""
    home = _jdk(str(tmp_path), "ok21", 21)
    chosen, _ = _start_server(tmp_path, home, 26)
    assert chosen == os.path.join(home, "bin", "java"), chosen


def test_no_java_home_leaves_the_path_java(tmp_path):
    """Without JAVA_HOME the java the tools run is the PATH one, and a usable
    one is left alone."""
    chosen, _ = _start_server(tmp_path, None, 21)
    assert chosen == "java", chosen


def test_a_new_java_home_is_judged_not_the_older_path_java(tmp_path):
    """JAVA_HOME names a too-new JDK and the PATH java is older: the tools
    run JAVA_HOME's, so the editor must not say it left "java" alone.  It
    pins an LTS where one is installed, else it names JAVA_HOME's java and
    says why it could not help."""
    home = _jdk(str(tmp_path), "new26", 26)
    chosen, text = _start_server(tmp_path, home, 21)
    assert chosen != "java", \
        "the trace says the PATH java runs, but JAVA_HOME's JDK 26 does"
    if chosen == os.path.join(home, "bin", "java"):
        assert "JDK 26 is too new" in text, text
    else:
        assert chosen.endswith("/bin/java"), chosen
        assert pane_says(text, "pinned JAVA_HOME="), text
        # Whole, however long the path: the reason stands behind it.
        assert pane_says(text, "(%s/bin/java is JDK 26, too new for the Scala compiler)." % home), text


@pytest.mark.skipif(_machine_has_an_lts(),
                    reason="an LTS JDK is installed here: the editor pins it")
def test_a_new_java_home_and_no_lts_names_java_home(tmp_path):
    """No LTS JDK to pin: the trace and the words are about JAVA_HOME's java
    (JDK 26), whatever the PATH java is."""
    home = _jdk(str(tmp_path), "new26", 26)
    chosen, text = _start_server(tmp_path, home, 21)
    assert chosen == os.path.join(home, "bin", "java"), chosen
    assert "JDK 26 is too new" in text, text
    assert "JDK 21" not in text, text


@pytest.mark.skipif(_machine_has_an_lts(),
                    reason="an LTS JDK is installed here: the editor pins it")
def test_a_new_path_java_and_no_lts_names_the_path_java(tmp_path):
    """No JAVA_HOME and a too-new PATH java with no LTS to pin: the line and
    the words are about the PATH java."""
    chosen, text = _start_server(tmp_path, None, 26)
    assert chosen == "java", chosen
    assert "JDK 26 is too new" in text, text
