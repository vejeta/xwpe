"""Run the probes of this system's facts and print what each says.

    python3 .github/macos-probes/run.py FOLDER

Builds each C probe into FOLDER and runs every probe under its own time limit,
printing its output under a header and saving it as FOLDER/<name>.txt.  A
probe that does not build or does not end is a line in the output, never a
failure: this step exists to learn the system's facts before the long suites
run, so the exit status is always 0.  The editor-driven probe needs WPE_BIN
and the suite's interpreter in PYTHON_FOR_PROBES (the default is this one).
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD_LIMIT_S = 120
RUN_LIMIT_S = 120
# name, libraries
C_PROBES = (("fifo_poll", []), ("pty_queue", []), ("pty_select", ["-lpthread"]),
            ("esc_ncurses", ["-lncurses"]))
PY_PROBES = ("esc_editor", "job_descendants")


def say(out, text):
    print(text)
    out.append(text)
    sys.stdout.flush()


def run(argv, limit, out):
    """Run argv under a limit and add its output to @out."""
    try:
        done = subprocess.run(argv, capture_output=True, text=True, timeout=limit,
                              stdin=subprocess.DEVNULL)
    except subprocess.TimeoutExpired as late:
        partial = late.stdout or ""
        if isinstance(partial, bytes):
            partial = partial.decode("utf-8", "replace")
        say(out, "(did not end within %d s)\n%s" % (limit, partial))
        return
    except OSError as err:
        say(out, "(could not start: %s)" % err)
        return
    say(out, done.stdout.rstrip())
    if done.stderr.strip():
        say(out, "stderr: " + done.stderr.rstrip())
    if done.returncode:
        say(out, "(exit status %d)" % done.returncode)


def build(name, libs, folder, out):
    """The path of the built probe, None when it did not build."""
    exe = os.path.join(folder, name)
    argv = [os.environ.get("CC", "cc"), "-o", exe, os.path.join(HERE, name + ".c")] + libs
    try:
        done = subprocess.run(argv, capture_output=True, text=True, timeout=BUILD_LIMIT_S)
    except (OSError, subprocess.TimeoutExpired) as err:
        say(out, "(did not build: %s)" % err)
        return None
    if done.returncode:
        say(out, "(did not build)\n" + done.stderr[-1500:])
        return None
    return exe


def save(folder, name, out):
    with open(os.path.join(folder, name + ".txt"), "w", encoding="utf-8") as fh:
        fh.write("\n".join(out) + "\n")


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else "probes"
    python = os.environ.get("PYTHON_FOR_PROBES", sys.executable)
    os.makedirs(folder, exist_ok=True)
    for name, libs in C_PROBES:
        out = []
        say(out, "== %s (%s %s %s)" % (name, os.uname().sysname, os.uname().release,
                                        os.uname().machine))
        exe = build(name, libs, folder, out)
        if exe:
            run([exe, folder], RUN_LIMIT_S, out)
        save(folder, name, out)
    for name in PY_PROBES:
        out = []
        say(out, "== %s" % name)
        run([python, os.path.join(HERE, name + ".py")], RUN_LIMIT_S, out)
        save(folder, name, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
