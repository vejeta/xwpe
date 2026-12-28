"""The debugged program has the editor's terminal for its three streams.

Its text shows while it runs, what the user types reaches it, and Alt-F5 shows its screen.  gdb always gave its
program that; pdb ran the script on pdb's own pipes, so a script that asked with input() could not be debugged, a
loop looked dead, and text of the script could be taken for pdb's.  gdb's rows here are the guard.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_debugged_program_terminal.py
"""
import os
import re
import shutil
import signal

import pytest

import gui_owner
import program_gate
from host_tools import require
from wpe_driver import ALT, WpeSession, wait_until

CTRL_G = "\x07"
CTRL_D = "\x04"
CTRL_W = "\x17"
ALT_F5 = "\033[15;3~"
ALT_1 = "\0331"
F8 = "\033[19~"
USER_SCREEN = "press any key to return to the editor"
START_S = 60
SHOW_S = 20
QUIET_S = 3                     # long enough for a second command to follow the first
RUN_IT = "\033r"                # the start question's Run it
LONG = 10000                    # letters: longer than any line the editor reads from a debugger
DRAWN_AT = (2, 9)               # row and column the programs draw at, from 0

PY = {
    "asks": "name = input('name? ')\nprint('got', name)\n",
    "ticks": "import os, time\nfor n in range(3):\n    print('tick', n)\n" + program_gate.MARKER + "\n",
    "draws": "print('\\033[2J\\033[3;10HDRAWN')\n",
    "ttys": "import sys\nprint('TTY', *[int(s.isatty()) for s in (sys.stdin, sys.stdout, sys.stderr)])\n",
}
C = {
    "asks": '#include <stdio.h>\nint main(void)\n{\n  char n[40];\n  printf("name? ");\n  fflush(stdout);\n  scanf("%39s", n);\n  printf("got %s\\n", n);\n  return 0;\n}\n',
    "ticks": '#include <stdio.h>\n#include <unistd.h>\nint main(void)\n{\n  int n;\n  for (n = 0; n < 3; n++) {\n    printf("tick %d\\n", n);\n' + program_gate.MARKER + '\n  }\n  return 0;\n}\n',
    "draws": '#include <stdio.h>\nint main(void)\n{\n  printf("\\033[2J\\033[3;10HDRAWN\\n");\n  return 0;\n}\n',
    "ttys": '#include <stdio.h>\n#include <unistd.h>\nint main(void)\n{\n  printf("TTY %d %d %d\\n", isatty(0), isatty(1), isatty(2));\n  return 0;\n}\n',
}
GO = {
    "asks": 'package main\n\nimport "fmt"\n\nfunc main() {\n\tvar n string\n\tfmt.Print("name? ")\n\tfmt.Scanln(&n)\n\tfmt.Println("got", n)\n}\n',
    "ticks": 'package main\n\nimport (\n\t"fmt"\n\t"os"\n\t"time"\n)\n\nfunc main() {\n\tfor n := 0; n < 3; n++ {\n\t\tfmt.Println("tick", n)\n' + program_gate.MARKER + '\n\t}\n}\n',
    "draws": 'package main\n\nimport "fmt"\n\nfunc main() {\n\tfmt.Print("\\033[2J\\033[3;10HDRAWN\\n")\n}\n',
    "ttys": 'package main\n\nimport (\n\t"fmt"\n\t"os"\n)\n\nfunc tty(f *os.File) int {\n\ts, _ := f.Stat()\n\tif s.Mode()&os.ModeCharDevice != 0 {\n\t\treturn 1\n\t}\n\treturn 0\n}\n\nfunc main() {\n\tfmt.Println("TTY", tty(os.Stdin), tty(os.Stdout), tty(os.Stderr))\n}\n',
}
RUST_ASK = 'use std::io::Write;\nfn ask(q: &str) -> String {\n    print!("{}", q); std::io::stdout().flush().unwrap();\n    let mut a = String::new();\n    std::io::stdin().read_line(&mut a).unwrap();\n    a.trim().to_string()\n}\n'
RUST = {
    "asks": RUST_ASK + 'fn main() {\n    let n = ask("name? ");\n    println!("got {}", n);\n}\n',
    "ticks": 'fn main() {\n    for n in 0..3 {\n        println!("tick {}", n);\n' + program_gate.MARKER + '\n    }\n}\n',
    "draws": 'fn main() {\n    println!("\\x1b[2J\\x1b[3;10HDRAWN");\n}\n',
    "ttys": 'use std::io::IsTerminal;\nfn main() {\n    println!("TTY {} {} {}", std::io::stdin().is_terminal() as i32, std::io::stdout().is_terminal() as i32, std::io::stderr().is_terminal() as i32);\n}\n',
}
DEBUGGERS = {"pdb": ("p.py", PY, ("python3",)), "gdb": ("p.c", C, ("gcc", "gdb")), "dlv": ("main.go", GO, ("dlv", "go")),
             "gdb-dap": ("main.rs", RUST, ("rustc", "gdb")), "lldb-dap": ("main.rs", RUST, ("rustc", "lldb-dap"))}
GATE_LANG = {"pdb": "py", "gdb": "c", "dlv": "go", "gdb-dap": "rust", "lldb-dap": "rust"}
# Which of the two adapters debugs a Rust program.
ADAPTER = {"gdb-dap": {"XWPE_DAP_ADAPTER": "gdb"}, "lldb-dap": {"XWPE_DAP_ADAPTER": "lldb"}}
EACH = pytest.mark.parametrize("name", list(DEBUGGERS))
# jdb ends a session in its own words and by its own way, so it stands in the rows about the end.
JAVA = {
    "asks": 'public class P {\n  public static void main(String[] a) throws Exception {\n    System.out.print("name? ");\n    String n = new java.util.Scanner(System.in).next();\n    System.out.println("got " + n);\n  }\n}\n',
    "ticks": 'public class P {\n  public static void main(String[] a) throws Exception {\n    for (int n = 0; n < 3; n++) {\n      System.out.println("tick " + n);\n' + program_gate.MARKER + '\n    }\n  }\n}\n',
}
ENDING = dict(DEBUGGERS, jdb=("P.java", JAVA, ("jdb", "javac")))
GATE_LANG["jdb"] = "java"
# gdb over MI tells an end by itself as well.
ENDING["gdb-mi"] = DEBUGGERS["gdb"]
GATE_LANG["gdb-mi"] = "c"
ADAPTER["gdb-mi"] = {"XWPE_GDB_INTERFACE": "mi"}
EACH_END = pytest.mark.parametrize("name", list(ENDING))


def _under_lldb_too(table):
    """The Rust program of @table under the other adapter as well."""
    table["lldb-dap"] = table["gdb-dap"][:-1] + (("rustc", "lldb-dap"),)


def _session(tmp_path, name, source, filename):
    if filename.endswith(".go"):
        (tmp_path / "go.mod").write_text("module asks\n\ngo 1.21\n")
    return WpeSession(str(tmp_path), source, filename=filename, wait=2.0, env_extra=ADAPTER.get(name))


def _text(w):
    return "\n".join(w.display())


def _messages(w):
    """What stands in Messages: the program's source, on the same screen, holds the same words."""
    rows = w.display()
    tops = [y for y, row in enumerate(rows) if " Messages " in row]
    return "\n".join(rows[tops[-1] + 1:]) if tops else ""


def _sees(w, words, seconds=SHOW_S):
    return wait_until(w, lambda: words in _messages(w), seconds, what=words)


def _ticks(w):
    return [int(n) for n in re.findall(r"tick (\d+)", _messages(w))]


def _run(tmp_path, name, case):
    filename, programs, tools = ENDING[name]
    require(*tools)
    return _session(tmp_path, name, programs[case], filename)


def _go(w, words):
    """Run to @words: past the stop at the start of main that gdb and dlv make, and pdb does not.  Under an adapter
    Messages may be closed, and no window opens while the program runs: Ctrl-G P opens it."""
    w.key(CTRL_G, "r", delay=0.5)
    assert wait_until(w, lambda: w.mark_line() is not None or words in _messages(w), START_S, what="the start"), _text(w)
    if words not in _messages(w):
        w.key(CTRL_G, "r", delay=0.5)
    _asks(w, words)


def _asks(w, words):
    """Wait for @words of the running program in Messages, which he opens when no window shows them."""
    assert wait_until(w, lambda: words in _messages(w) or (IN_HIS_FILE in _bottom(w) and not _messages(w)), START_S,
                      what="the program to run"), _text(w)
    if not _messages(w):
        w.key(CTRL_G, "p", delay=0.5)
    assert _sees(w, words), "%r never shows:\n%s" % (words, _text(w))


def _script(tmp_path, source, env=None):
    require("python3")
    return WpeSession(str(tmp_path), source, filename="p.py", wait=2.0, env_extra=env or {})


def _user_screen(w):
    w.key(ALT_F5, delay=0.5)
    assert wait_until(w, lambda: USER_SCREEN in _text(w), SHOW_S, what="the User Screen"), _text(w)
    return [row.rstrip() for row in w.display()]


# @scenario SC-debug-174
@EACH
def test_what_he_types_answers_the_programs_question(tmp_path, name):
    with _run(tmp_path, name, "asks") as w:
        _go(w, "name?")
        w.key(CTRL_G, "p", delay=0.4)               # Messages, where the program asks
        w.key("bob\r", delay=0.3)
        assert _sees(w, "got bob"), "the answer did not reach the program:\n" + _text(w)
        assert _sees(w, "Program exited"), _text(w)
        w.key(ALT_1, delay=0.4)
        assert w.saved_text() == DEBUGGERS[name][1]["asks"], "the answer went into the file"


# @scenario SC-debug-176
def test_the_first_session_of_the_manual(tmp_path):
    """hello.py of the manual's Python section, key by key; the row says who is typed to before he presses anything."""
    source = 'name = input("What is your name? ")\ngreeting = "Hello " + name\nprint(greeting)\n'
    with _script(tmp_path, source) as w:
        w.key("\033OB", delay=0.2)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert _sees(w, "What is your name?", START_S), _text(w)
        assert wait_until(w, lambda: IN_MESSAGES in _bottom(w), SHOW_S, what="that he types to it"), _text(w)
        w.key("Ann\r", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() == 2, SHOW_S, what="line 2"), _text(w)
        w.key(CTRL_G, "w", delay=0.6)
        w.key("name\r", delay=0.5)
        assert wait_until(w, lambda: "name: 'Ann'" in _text(w), SHOW_S, what="the watch"), _text(w)
        w.key(F8, delay=0.3)
        assert wait_until(w, lambda: w.mark_line() == 3, SHOW_S, what="line 3"), _text(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert wait_until(w, lambda: "Program exited with code 0" in _text(w), SHOW_S, what="the end"), _text(w)
        w.key(CTRL_G, "p", delay=0.4)
        assert _sees(w, "Hello Ann"), _text(w)


# @scenario SC-debug-174
@EACH
def test_a_loops_text_shows_while_it_runs(tmp_path, name):
    """The program stands at a gate after each line, so what shows was shown while it ran."""
    filename, programs, tools = DEBUGGERS[name]
    require(*tools)
    gate = program_gate.ProgramGate(tmp_path)
    source = gate.fill(programs["ticks"], GATE_LANG[name])
    with _session(tmp_path, name, source, filename) as w:
        _go(w, "tick 0")
        assert _ticks(w) == [0] and "Program exited" not in _text(w), _text(w)
        gate.open(1)
        assert _sees(w, "tick 1"), "nothing more shows while the program runs:\n" + _text(w)
        assert _ticks(w) == [0, 1] and "Program exited" not in _text(w), _text(w)


# @scenario SC-debug-174
@EACH
def test_the_user_screen_shows_a_drawing_in_its_place(tmp_path, name):
    with _run(tmp_path, name, "draws") as w:
        _go(w, "Program exited")
        rows = _user_screen(w)
        assert rows[DRAWN_AT[0]].find("DRAWN") == DRAWN_AT[1], "\n".join(rows)


# @scenario SC-debug-174
@EACH
def test_the_three_streams_are_terminals(tmp_path, name):
    with _run(tmp_path, name, "ttys") as w:
        _go(w, "Program exited")
        assert "TTY 1 1 1" in _text(w), _text(w)


# Programs that read to the end of their input.
ENDS = {
    "pdb": ("p.py", "import sys\nprint('ready')\nprint('read', len(sys.stdin.read()))\n", ("python3",)),
    "gdb": ("p.c", '#include <stdio.h>\nint main(void)\n{\n  int n = 0;\n  puts("ready");\n  while (getchar() != EOF) n++;\n  printf("read %d\\n", n);\n  return 0;\n}\n', ("gcc", "gdb")),
    "jdb": ("P.java", 'public class P {\n  public static void main(String[] a) throws Exception {\n    int n = 0;\n    System.out.println("ready");\n    while (System.in.read() >= 0) n++;\n    System.out.println("read " + n);\n  }\n}\n', ("jdb", "javac")),
    "dlv": ("main.go", 'package main\n\nimport (\n\t"fmt"\n\t"io"\n\t"os"\n)\n\nfunc main() {\n\tfmt.Println("ready")\n\tb, _ := io.ReadAll(os.Stdin)\n\tfmt.Println("read", len(b))\n}\n', ("dlv", "go")),
    "gdb-dap": ("main.rs", 'use std::io::Read;\nfn main() {\n    println!("ready");\n    let mut s = String::new();\n    std::io::stdin().read_to_string(&mut s).unwrap();\n    println!("read {}", s.len());\n}\n', ("rustc", "gdb")),
}
_under_lldb_too(ENDS)


def _reads_to_its_end(tmp_path, name):
    filename, source, tools = ENDS[name]
    require(*tools)
    return _session(tmp_path, name, source, filename)


# @scenario SC-debug-174
@pytest.mark.parametrize("name", list(ENDS))
def test_ctrl_d_in_messages_ends_the_programs_input(tmp_path, name):
    """The row on the bottom line says where the keys go and what Ctrl-D does there."""
    with _reads_to_its_end(tmp_path, name) as w:
        _go(w, "ready")
        w.key(CTRL_G, "k", delay=0.5)               # a key that needs a stop
        assert wait_until(w, lambda: "type its input in Messages (Ctrl-D" in w.display()[-1], SHOW_S, what="where his keys go"), _text(w)
        w.key(CTRL_G, "p", delay=0.5)               # Messages on top
        w.key("ann\r", delay=0.3)
        w.key(CTRL_D, delay=0.3)
        assert _sees(w, "read 4"), _text(w)
        assert _sees(w, "Program exited"), _text(w)
        w.key(ALT_1, delay=0.4)
        assert w.saved_text() == ENDS[name][1], "Ctrl-D changed the file"


# @scenario SC-debug-174
@pytest.mark.parametrize("where", ["his-file", "user-screen"])
def test_ctrl_d_elsewhere_does_not_end_the_programs_input(tmp_path, where):
    """An end sent by mistake cannot be taken back: only in Messages does the key go to the program."""
    with _reads_to_its_end(tmp_path, "pdb") as w:
        _go(w, "ready")
        if where == "his-file":
            w.key(ALT_1, delay=0.5)
            w.key(CTRL_D, delay=0.5)
        else:
            w.key(ALT_F5, delay=0.5)
            assert wait_until(w, lambda: USER_SCREEN in _text(w), SHOW_S, what="the User Screen"), _text(w)
            w.key(CTRL_D, delay=0.5)                # any key goes back to the editor
        assert not wait_until(w, lambda: "read" in _messages(w).replace("ready", ""), QUIET_S, what="the end"), _text(w)
        w.key(CTRL_G, "p", delay=0.5)
        w.key("ann\r", delay=0.3)
        w.key(CTRL_D, delay=0.3)
        assert _sees(w, "read 4"), "the program does not read any more:\n" + _text(w)


# A password prompt echoes nothing, so text that went to the wrong place would be seen nowhere.
SECRETS = {
    "pdb": ("p.py", "import getpass\nword = getpass.getpass('secret? ')\nprint('got', word)\n", ("python3",)),
    "gdb": ("p.c", '#include <stdio.h>\n#include <unistd.h>\nint main(void)\n{\n  char *word = getpass("secret? ");\n  printf("got %s\\n", word);\n  return 0;\n}\n', ("gcc", "gdb")),
    "dlv": ("main.go", 'package main\n\nimport (\n\t"fmt"\n\t"os"\n\t"os/exec"\n)\n\nfunc main() {\n\tvar word string\n\thide := exec.Command("stty", "-echo")\n\thide.Stdin = os.Stdin\n\tif hide.Run() == nil {\n\t\tfmt.Print("secret? ")\n\t}\n\tfmt.Scanln(&word)\n\tfmt.Println("got", word)\n}\n', ("dlv", "go")),
    "gdb-dap": ("main.rs", RUST_ASK + 'fn main() {\n    std::process::Command::new("stty").arg("-echo").status().unwrap();\n    let word = ask("secret? ");\n    println!("got {}", word);\n}\n', ("rustc", "gdb")),
}
_under_lldb_too(SECRETS)
IN_HIS_FILE = "Runs: its input in Messages"
IN_MESSAGES = "You type to the program"


def _bottom(w):
    return w.display()[-1]


def _top_window(w):
    """The name of the window on top: the only one with its buttons drawn."""
    rows = [row for row in w.display() if "□" in row]
    return "Messages" if rows and " Messages " in rows[0] else "his file" if rows else None


# @scenario SC-debug-176
@pytest.mark.parametrize("name", list(SECRETS))
def test_what_he_types_in_his_file_is_never_the_programs(tmp_path, name):
    filename, source, tools = SECRETS[name]
    require(*tools)
    with _session(tmp_path, name, source, filename) as w:
        _go(w, "secret?")
        w.key(ALT_1, delay=0.4)
        assert wait_until(w, lambda: IN_HIS_FILE in _bottom(w), SHOW_S, what="where its input goes"), _text(w)
        w.key("\033[1;5H", delay=0.2)              # Ctrl-Home
        w.key("abc\x7f\r", delay=0.4)
        w.save()
        assert w.text() == "ab\n" + source, "his text is not in his file:\n" + w.text()
        w.key(CTRL_G, "p", delay=0.4)
        assert wait_until(w, lambda: IN_MESSAGES in _bottom(w), SHOW_S, what="that he types to it"), _text(w)
        w.key("bob\r", delay=0.3)
        assert _sees(w, "got bob"), "the program got something else:\n" + _text(w)


# @scenario SC-debug-176
def test_messages_opened_while_the_program_asks_says_who_gets_the_keys(tmp_path):
    with _script(tmp_path, PY["asks"]) as w:
        _go(w, "name?")
        w.key(CTRL_G, "p", delay=0.4)
        w.key(CTRL_W, delay=0.4)
        assert not _messages(w), "Messages is still open:\n" + _text(w)
        w.key(CTRL_G, "p", delay=0.4)
        assert _sees(w, "name?"), _text(w)
        assert wait_until(w, lambda: IN_MESSAGES in _bottom(w), QUIET_S, what="that he types to it"), _text(w)
        w.key("bob\r", delay=0.3)
        assert _sees(w, "got bob"), _text(w)


DIALOGUES = {
    "pdb": ("p.py", "x = 0\na = input('first? ')\ny = 1\nb = input('second? ')\nz = 2\nprint('got', a, b)\n", 3, ("python3",)),
    "gdb": ("p.c", '#include <stdio.h>\nint main(void)\n{\n  char a[9], b[9];\n  printf("first? "); fflush(stdout); scanf("%8s", a);\n  a[8] = 0;\n  printf("second? "); fflush(stdout); scanf("%8s", b);\n  b[8] = 0;\n  printf("got %s %s\\n", a, b);\n  return 0;\n}\n', 6, ("gcc", "gdb")),
    "dlv": ("main.go", 'package main\n\nimport "fmt"\n\nfunc main() {\n\tvar a, b string\n\tfmt.Print("first? "); fmt.Scanln(&a)\n\tn := len(a)\n\tfmt.Print("second? "); fmt.Scanln(&b)\n\tn += len(b)\n\tfmt.Println("got", a, b, n)\n}\n', 8, ("dlv", "go")),
    "gdb-dap": ("main.rs", RUST_ASK + 'fn main() {\n    let a = ask("first? ");\n    let n = [1, 1];\n    let b = ask("second? ");\n    let m = b.len();\n    println!("got {} {} {:?} {}", a, b, n, m);\n}\n', 10, ("rustc", "gdb")),
}
_under_lldb_too(DIALOGUES)


def _stopped_after_the_first_question(w, name):
    """A breakpoint behind the first question, which is answered in Messages; the stop shows his file."""
    line = DIALOGUES[name][2]
    for _ in range(line - 1):
        w.key("\033OB", delay=0.05)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=0.5)
    _asks(w, "first?")
    w.key(CTRL_G, "p", delay=0.4)
    w.key("one\r", delay=0.3)
    assert wait_until(w, lambda: w.mark_line() == line, SHOW_S, what="the stop"), _text(w)
    assert _top_window(w) == "his file", _text(w)
    return line


# @scenario SC-debug-176
@pytest.mark.parametrize("name", list(DIALOGUES))
def test_a_dialogue_in_messages_goes_on_after_a_stop(tmp_path, name):
    filename, source, _, tools = DIALOGUES[name]
    require(*tools)
    with _session(tmp_path, name, source, filename) as w:
        line = _stopped_after_the_first_question(w, name)
        w.key(F8, delay=0.2)                        # over in no time: he stays in the source
        assert wait_until(w, lambda: w.mark_line() == line + 1, SHOW_S, what="the step"), _text(w)
        assert _top_window(w) == "his file", _text(w)
        w.key(F8, delay=0.2)                        # the second question: he is taken back to it
        assert wait_until(w, lambda: _top_window(w) == "Messages", SHOW_S, what="Messages on top"), _text(w)
        w.key("two\r", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() == line + 2, SHOW_S, what="the next stop"), _text(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _sees(w, "got one two"), _text(w)


BACK_TO_MESSAGES_S = 0.15       # E_D_BACK_TO_MESSAGES_MS: a run that lasts longer takes him back to Messages
HIS_KEY_GAP_S = 0.04            # between two letters of a fast typist


# @scenario SC-debug-176
@pytest.mark.parametrize("after_ms", [0, 100, 200], ids=["at-once", "100-ms", "200-ms"])
def test_letters_typed_after_a_continue_all_go_where_they_began(tmp_path, after_ms):
    """He was in a dialogue, a stop took him to his file, he continues and types there: the way back to Messages is
    given up by his first letter, read or still waiting, so his text never splits between file and program.  Letters
    that begin after he was taken back are all the program's.  The editor's moment before it takes him back is the same on
    every machine, so his pause is in real time."""
    filename, source, line, tools = DIALOGUES["pdb"]
    require(*tools)
    with WpeSession(str(tmp_path), source, filename=filename, wait=2.0) as w:
        _stopped_after_the_first_question(w, "pdb")
        since_continue = gui_owner.Stopwatch()
        w.key(CTRL_G, "r", delay=0)
        w._read_for(after_ms / 1000.0, 0)               # as it is: the scale of the waits does not stretch it
        w.key("a", delay=0)
        first_letter_s = since_continue.took()          # how late it really was: a loaded machine is slower
        w._read_for(HIS_KEY_GAP_S, 0)
        for letter in "bcdefgh":
            w.key(letter, delay=0)
            w._read_for(HIS_KEY_GAP_S, 0)
        w._drain(1.0)
        in_file = "abcdefgh" in "\n".join(w.display()[1:line + 3])
        in_messages = "abcdefgh" in _messages(w)
        assert in_file != in_messages, "his text is split or lost:\n" + _text(w)
        assert in_file == (_top_window(w) == "his file"), _text(w)
        if first_letter_s < BACK_TO_MESSAGES_S:
            assert in_file, "the window changed under his letters:\n" + _text(w)


# @scenario SC-debug-176
def test_a_stop_does_not_take_him_from_the_middle_of_a_line(tmp_path):
    """The script stops by itself while he types ahead: the rest of the line goes where its beginning went."""
    require("python3")
    gate = program_gate.ProgramGate(tmp_path)
    source = gate.fill("import os, time\nprint('ready')\n" + program_gate.MARKER + "\nx = 1\nname = input()\nprint('got', name)\n",
                       "py", fixed_pass=1).replace("\n    open(", "\nif 1:\n    open(")
    line = source.split("\n").index("x = 1") + 1
    with _script(tmp_path, source) as w:
        for _ in range(line - 1):
            w.key("\033OB", delay=0.05)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert _sees(w, "ready", START_S), _text(w)
        w.key(CTRL_G, "p", delay=0.4)
        w.key("half", delay=0.4)
        gate.open(1)
        assert wait_until(w, lambda: w.mark_line() == line, SHOW_S, what="the stop"), _text(w)
        assert _top_window(w) == "Messages", "the stop took the window from under his line:\n" + _text(w)
        assert "Enter ends it" in _bottom(w), _text(w)
        w.key(" done\r", delay=0.4)
        assert "done" not in "\n".join(w.display()[1:12]), "the rest is in his file:\n" + _text(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _sees(w, "got half done"), _text(w)
        w.key(ALT_1, delay=0.4)
        assert w.saved_text() == source, "the rest is in his file:\n" + w.text()


GOES_NOWHERE = "The program has ended: what you type here goes nowhere"


def _types_on_after_the_end(w, source, end="Program exited", key="x"):
    """The program ends while he types to it, a key every 0.1 s: he is still in Messages, the bottom row says that his
    keys go nowhere, and nothing of his is in his file."""
    for _ in range(int(SHOW_S / 0.1)):
        if end in _messages(w):
            break
        w.key(key, delay=0.1)
    assert end in _messages(w), _text(w)
    _is_told_and_types_on(w, source)


def _is_told_and_types_on(w, source):
    assert wait_until(w, lambda: GOES_NOWHERE in _bottom(w), SHOW_S, what="that his keys go nowhere"), _text(w)
    assert "Alt-1 is your file" in _bottom(w), _text(w)
    assert not wait_until(w, lambda: _top_window(w) != "Messages", QUIET_S, what="another window"), _text(w)
    w.key("cd\rquit\r", delay=0.4)
    assert _top_window(w) == "Messages" and GOES_NOWHERE in _bottom(w), _text(w)
    w.key(ALT_1, delay=0.4)
    assert w.saved_text() == source, "his answers are in his file:\n" + w.text()


# @scenario SC-debug-178
@EACH_END
def test_the_programs_end_leaves_him_where_he_answers_it(tmp_path, name):
    with _run(tmp_path, name, "asks") as w:
        _go(w, "name?")
        w.key(CTRL_G, "p", delay=0.4)
        w.key("bob\r", delay=0.0)
        _types_on_after_the_end(w, ENDING[name][1]["asks"])


# @scenario SC-debug-178
def test_the_end_of_a_run_leaves_him_where_he_answers_it(tmp_path):
    """Ctrl-F9, without the debugger: the same."""
    require("gcc")
    with WpeSession(str(tmp_path), C["asks"], filename="p.c", wait=2.0) as w:
        w.key("\033[20;5~", delay=0.5)
        assert _sees(w, "name?", START_S), _text(w)
        w.key("bob\r", delay=0.0)
        _types_on_after_the_end(w, C["asks"], end="--- End output ---")


# @scenario SC-debug-178
def test_keys_a_run_would_have_had_do_not_close_messages_behind_its_end(tmp_path):
    """Ctrl-W took back a word of his in the program and Esc was the program's: typed right behind the end they do
    neither of what the editor makes of them.  After a second without a key they are the editor's again."""
    require("gcc")
    with WpeSession(str(tmp_path), C["asks"], filename="p.c", wait=2.0) as w:
        w.key("\033[20;5~", delay=0.5)
        assert _sees(w, "name?", START_S), _text(w)
        w.key("bob\r", delay=0.0)
        for key in ("x",) * int(SHOW_S / 0.1):
            if "--- End output ---" in _messages(w):
                break
            w.key(key, delay=0.1)
        for key in ("x", CTRL_W, "x", "\033", "x"):
            w.key(key, delay=0.3)
        w.key("cd\r", delay=0.3)
        assert _top_window(w) == "Messages" and GOES_NOWHERE in _bottom(w), _text(w)
        w._drain(1.5)
        w.key(CTRL_W, delay=0.6)
        assert not _messages(w), "Ctrl-W is the editor's again:\n" + _text(w)
        assert w.saved_text() == C["asks"], "his keys are in his file:\n" + w.text()


# @scenario SC-debug-178
def test_an_editors_key_stays_one_behind_the_end_under_the_debugger(tmp_path):
    """There Ctrl-W was the editor's all the time."""
    with _script(tmp_path, PY["asks"]) as w:
        _go(w, "name?")
        w.key(CTRL_G, "p", delay=0.4)
        w.key("bob\r", delay=0.0)
        for _ in range(int(SHOW_S / 0.1)):
            if GOES_NOWHERE in _bottom(w):
                break
            w.key("x", delay=0.1)
        w.key(CTRL_W, delay=0.6)
        assert not _messages(w) and _top_window(w) == "his file", _text(w)


# @scenario SC-debug-178
@pytest.mark.parametrize("name", ["gdb", "gdb-mi"])
@pytest.mark.parametrize("how", ["reads-the-box", "types-into-it"])
def test_a_program_a_signal_ends_leaves_him_in_his_line(tmp_path, name, how):
    """The box names the signal; when he has closed it, or a letter of his has, he is where he typed."""
    filename, programs, tools = ENDING[name]
    require(*tools, "fact:gdb-kill-is-the-end")
    gate = program_gate.ProgramGate(tmp_path)
    source = gate.fill(programs["ticks"], GATE_LANG[name])
    with _session(tmp_path, name, source, filename) as w:
        _go(w, "tick 0")
        w.key(CTRL_G, "p", delay=0.4)
        w.key("half", delay=0.4)
        program = w.running_below(str(tmp_path / "p.e"))
        assert len(program) == 1, "%s\n%s" % (program, _text(w))
        os.kill(program[0], signal.SIGKILL)
        assert wait_until(w, lambda: "signal SIGKILL" in _text(w), SHOW_S, what="the box"), _text(w)
        if how == "reads-the-box":
            w._drain(1.5)                           # Enter closes a box that has stood for a second
            w.key("\r", delay=0.5)
        for letter in "xyz":
            w.key(letter, delay=0.1)
        _is_told_and_types_on(w, source)


# @scenario SC-debug-178
@pytest.mark.parametrize("cols", [80, 60, 40])
def test_the_way_back_is_said_at_every_width(tmp_path, cols):
    with WpeSession(str(tmp_path), PY["asks"], filename="p.py", wait=2.0, cols=cols) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "name?" in _messages(w), START_S, what="the question"), _text(w)
        w.key(CTRL_G, "p", delay=0.4)
        w.key("bob\rhalf", delay=0.0)
        for _ in range(int(SHOW_S / 0.1)):
            if "nded" in _bottom(w):
                break
            w.key("x", delay=0.1)
        assert "ended" in _bottom(w).lower() and "Alt-1" in _bottom(w) and "file" in _bottom(w), _text(w)


# @scenario SC-debug-178
@EACH_END
def test_the_programs_end_leaves_him_in_the_middle_of_a_line(tmp_path, name):
    filename, programs, tools = ENDING[name]
    require(*tools)
    gate = program_gate.ProgramGate(tmp_path)
    source = gate.fill(programs["ticks"], GATE_LANG[name])
    with _session(tmp_path, name, source, filename) as w:
        _go(w, "tick 0")
        w.key(CTRL_G, "p", delay=0.4)
        w.key("half", delay=0.4)
        assert not wait_until(w, lambda: "Program exited" in _messages(w), QUIET_S, what="the end"), _text(w)
        for n in (1, 2, 3):                         # his last key is older than a second, and his line is begun
            gate.open(n)
        assert _sees(w, "Program exited"), _text(w)
        _types_on_after_the_end(w, source)


# @scenario SC-debug-178
@pytest.mark.parametrize("how", ["quits", "looks-on", "answered-long-ago"])
def test_an_end_he_does_not_type_into_shows_his_file(tmp_path, how):
    """He asks for Quit himself, types nothing, or typed his last whole line seconds ago: he goes on in his source."""
    gate = program_gate.ProgramGate(tmp_path)
    with _script(tmp_path, gate.fill(PY["ticks"], "py")) as w:
        _go(w, "tick 0")
        w.key(CTRL_G, "p", delay=0.4)
        if how == "quits":
            w.key("half", delay=0.4)
            w.menu(ALT.DEBUG, "q", delay=0.5)
        if how == "answered-long-ago":
            w.key("a line\r", delay=0.4)
            assert not wait_until(w, lambda: "Program exited" in _messages(w), QUIET_S, what="the end"), _text(w)
        for n in (1, 2, 3):
            gate.open(n)
        assert wait_until(w, lambda: _top_window(w) == "his file", SHOW_S, what="his file"), _text(w)


# @scenario SC-debug-176
@pytest.mark.parametrize("name", list(DIALOGUES))
def test_running_on_from_his_file_leaves_him_in_it(tmp_path, name):
    filename, source, line, tools = DIALOGUES[name]
    require(*tools)
    with _session(tmp_path, name, source, filename) as w:
        w.key(CTRL_G, "b", delay=0.4) if name == "pdb" else None
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is not None or "first?" in _messages(w), START_S, what="the start"), _text(w)
        if w.mark_line() is None:
            w.key(ALT_1, delay=0.3)
        else:
            w.key(CTRL_G, "r", delay=0.3)
        assert wait_until(w, lambda: IN_HIS_FILE in _bottom(w), SHOW_S, what="the program to run"), _text(w)
        assert not wait_until(w, lambda: _top_window(w) == "Messages", QUIET_S, what="Messages on top"), _text(w)


# @scenario SC-debug-176
@pytest.mark.parametrize("name", list(DIALOGUES))
def test_a_line_added_while_the_program_runs_moves_the_mark_with_the_text(tmp_path, name):
    filename, source, line, tools = DIALOGUES[name]
    require(*tools)
    with _session(tmp_path, name, source, filename) as w:
        for _ in range(line - 1):
            w.key("\033OB", delay=0.05)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        _asks(w, "first?")
        w.key(ALT_1, delay=0.4)
        w.key("\033[1;5H", delay=0.2)
        w.key("\r", delay=0.4)                     # one line more above the breakpoint
        w.key(CTRL_G, "p", delay=0.4)
        w.key("one\r", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() == line + 1, SHOW_S, what="the mark on the moved line"), \
            "mark on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-175
def test_a_system_without_a_terminal_to_give_refuses_the_start_and_the_next_one_works(tmp_path):
    env = {"XWPE_TEST_FAULT": "openpty:1"}
    with _script(tmp_path, PY["asks"], env) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "the system gave no terminal" in _text(w), START_S, what="the box"), _text(w)
        assert not w.running_below("python3"), "pdb was started all the same"
        w.key("\r", delay=0.5)
        assert "name?" not in _messages(w) and w.mark_line() is None, _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _sees(w, "name?", START_S), "the next start does not work:\n" + _text(w)
        w.key("bob\r", delay=0.3)
        assert _sees(w, "got bob"), _text(w)


# Lines that look like pdb's own words, an empty one, and one longer than the editor's line, in this order.
ALIKE = ["first", "> a quoted line", "-> an arrow", "", "The program works", "--Return--", "(Pdb) hello", "> /etc/passwd(3)foo()", "last"]


# @scenario SC-debug-175
def test_a_scripts_lines_that_look_like_pdbs_are_shown(tmp_path):
    with _script(tmp_path, "for s in %r:\n    print(s)\n" % (ALIKE,)) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert _sees(w, "Program exited", START_S), _text(w)
        rows = _user_screen(w)
        assert rows[:len(ALIKE)] == ALIKE, "\n".join(rows)


# @scenario SC-debug-175
def test_nothing_of_pdbs_stands_among_the_scripts_text(tmp_path):
    """Stepped from its first line: text without a line end before a stop, a long line, and no row of pdb's stack."""
    source = "import sys\nn = sys.stdout.write('abc')\nn = sys.stdout.write('def\\n')\nprint('S' + 'a' * %d + 'END')\nprint('last')\n" % LONG
    with _script(tmp_path, source) as w:
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 1, START_S, what="the stop"), _text(w)
        for line in (2, 3, 4, 5):
            w.key(F8, delay=0.2)
            assert wait_until(w, lambda: w.mark_line() == line, SHOW_S, what="line %d" % line), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _sees(w, "Program exited"), _text(w)
        rows = "\n".join(_user_screen(w))
        assert "aEND" in rows and "last" in rows, rows
        w.key("\r", delay=0.3)
        shown = _text(w)
        for word in ("bdb.py", "<module>()", "-> ", "(Pdb)"):
            assert word not in shown and word not in rows, "pdb's %r is among the script's text:\n%s\n%s" % (word, rows, shown)


# @scenario SC-debug-175
@pytest.mark.parametrize("act", ["sys.stdout.close()", "os.close(0); os.close(1)", "sys.stdout = io.StringIO()"],
                         ids=["closes-stdout", "closes-0-and-1", "replaces-stdout"])
def test_a_script_that_gives_its_stdout_away_does_not_take_pdb_with_it(tmp_path, act):
    source = "import io, os, sys\n%s\nx = 1\nn = os.write(2, b'still here\\n')\nx = 2\n" % act
    with _script(tmp_path, source) as w:
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 1, START_S, what="the stop"), _text(w)
        for line in (2, 3, 4, 5):
            w.key(F8, delay=0.2)
            assert wait_until(w, lambda: w.mark_line() == line, SHOW_S, what="line %d" % line), _text(w)
        assert _sees(w, "still here"), _text(w)


# @scenario SC-debug-175
def test_a_program_the_script_starts_does_not_read_the_editors_commands(tmp_path):
    source = ("import subprocess\nprint('runs', 'now', flush=True)\n"
              "r = subprocess.run(['head', '-n1'], capture_output=True)\nprint('child', r.stdout)\n")
    with _script(tmp_path, source) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _sees(w, "runs now", START_S), _text(w)     # typed while pdb starts, the line is no answer to the program
        w.key("ann\r", delay=0.3)
        assert _sees(w, "child b'ann", SHOW_S), _text(w)
        assert _sees(w, "Program exited"), _text(w)


# @scenario SC-debug-175
def test_nothing_is_sent_to_pdb_before_it_answered_the_hand_over(tmp_path):
    """Python has read ahead from the old stream: a command sent with the hand-over would be lost."""
    require("python3")
    stubs = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stubs", "pdb")
    env = {"PATH": stubs + ":" + os.environ.get("PATH", ""), "XWPE_STUB_REAL_PYTHON": shutil.which("python3"),
           "XWPE_STUB_STALL": "!exec", "XWPE_STUB_STALL_NTH": "1"}

    def log():
        path = tmp_path / "pdb-stub.log"
        return path.read_text().splitlines() if path.exists() else []

    def sent():
        return [line for line in log() if line.startswith("CMD ")]

    with _script(tmp_path, "x = 1\nprint('ran')\n", env) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: any(line.startswith("STALL !exec") for line in log()), START_S, what="the hand-over"), log()
        assert not wait_until(w, lambda: len(sent()) > 1 or "RELEASE by the next command" in log(), QUIET_S, what="another command"), log()
        (tmp_path / "pdb-stub.release").write_text("go\n")
        assert _sees(w, "Program exited"), _text(w)
        assert _sees(w, "ran"), _text(w)


# How a forked child ends, and the exit status its parent must see.
CHILD_ENDS = {"exits": ("    os._exit(0)\n", 0), "sys-exit": ("    sys.exit(3)\n", 3), "says-why": ("    sys.exit('no luck')\n", 1),
              "raises": ("    raise ValueError('oops')\n", 1), "runs-out": ("    pass\n", 0),
              "breakpoint": ("    breakpoint()\n    os._exit(4)\n", 4)}


# @scenario SC-debug-179
@pytest.mark.parametrize("how", list(CHILD_ENDS))
def test_f8_steps_over_a_fork_and_the_child_runs_free(tmp_path, how):
    """The child is not debugged: it runs to its end as in a terminal, and every F8 marks his next line in the parent."""
    ends, status = CHILD_ENDS[how]
    source = ("import atexit, os, sys\nx = 1\npid = os.fork()\nif pid == 0:\n    atexit.register(print, 'child is through')\n    print('from the child')\n" + ends +
              "else:\n    end = os.waitpid(pid, 0)[1]\n    print('status', end >> 8)\n    y = 2\n")
    lines = source.split("\n")
    with _script(tmp_path, source) as w:
        w.key("\033OB", delay=0.1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        for text in ("x = 1", "pid = os.fork()", "if pid == 0:", "    end = os.waitpid(pid, 0)[1]", "    print('status', end >> 8)", "    y = 2"):
            line = lines.index(text) + 1
            assert wait_until(w, lambda: w.mark_line() == line, START_S, what="line %d" % line), \
                "mark on %s, not on %d:\n%s" % (w.mark_line(), line, _text(w))
            if text != "    y = 2":
                w.key(F8, delay=0.2)
        shown = "\n".join(_user_screen(w))
        assert "status %d" % status in shown and "from the child" in shown, shown
        assert ("child is through" in shown) == ("os._exit" not in ends), shown
        w.key(" ", delay=0.4)                       # back to the editor
        w.key(CTRL_G, "r", delay=0.3)
        assert wait_until(w, lambda: "Program exited with code 0" in _text(w), SHOW_S, what="the end"), _text(w)


# @scenario SC-debug-175
def test_a_script_that_does_not_parse_says_so(tmp_path):
    with _script(tmp_path, "x = 1\nprint('x'\n") as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "SyntaxError" in _text(w), START_S, what="the error"), _text(w)


# @scenario SC-debug-175
def test_pdbs_restart_keeps_the_scripts_terminal(tmp_path):
    """The folder's .pdbrc says restart: the script asks and is answered in its second run too."""
    home = tmp_path / "home"                        # or pdb reads the same file itself, as ~/.pdbrc
    home.mkdir()
    (tmp_path / ".pdbrc").write_text("restart\n")
    with _script(tmp_path, PY["asks"], {"HOME": str(home)}) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "Command from ./.pdbrc" in _text(w), START_S, what="the question"), _text(w)
        w.key(RUN_IT, delay=0.5)
        assert _sees(w, "name?", START_S), _text(w)
        w.key("bob\r", delay=0.3)
        assert _sees(w, "got bob"), _text(w)
        assert _sees(w, "Program exited"), _text(w)


# @scenario SC-debug-175
def test_what_a_script_wrote_before_pdb_was_ready_is_shown(tmp_path):
    """The user's own ~/.pdbrc runs the script to line 2 before the editor's first command."""
    home = tmp_path / "home"
    home.mkdir()
    (home / ".pdbrc").write_text("b 2\nc\n")
    with _script(tmp_path, "print('early')\nx = 1\nprint('late')\n", {"HOME": str(home)}) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert _sees(w, "Program exited", START_S), _text(w)
        rows = "\n".join(_user_screen(w))
        assert "early" in rows and "late" in rows, rows
