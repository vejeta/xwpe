#!/usr/bin/env python3
"""
Drive wpe under a pty: open a file, type a line, F2 save, Alt-X quit.
Assert the file on disk and exit status 0.
"""
import os
import pty
import select
import sys
import time
import signal


QUIET_SECONDS = 0.6      # no output for this long: the editor is idle
START_LIMIT_SECONDS = 30.0   # a loaded container may start slowly
READ_CHUNK = 4096
TYPED_LINE = b"// test line added by drive-wpe\n"
TYPED_MARK = "drive-wpe"
TYPED_LIMIT_SECONDS = 5.0


def read_until_quiet(fd, limit=START_LIMIT_SECONDS):
    """Read the pty until the editor has been silent for QUIET_SECONDS.

    A fixed sleep before typing loses the first keys on a slow or busy
    container (the editor discards input that arrives before it has put the
    terminal in raw mode); waiting for the screen to settle does not.
    """
    collected = ""
    deadline = time.time() + limit
    while time.time() < deadline:
        ready, _, _ = select.select([fd], [], [], QUIET_SECONDS)
        if not ready:
            return collected
        try:
            data = os.read(fd, READ_CHUNK)
        except OSError:
            return collected
        if not data:
            return collected
        collected += data.decode('utf-8', errors='ignore')
    return collected


def read_until_text(fd, text, limit=START_LIMIT_SECONDS):
    """Read the pty until `text` has been painted, or the limit passes."""
    collected = ""
    deadline = time.time() + limit
    while text not in collected:
        remaining = deadline - time.time()
        if remaining <= 0:
            break
        ready, _, _ = select.select([fd], [], [], min(remaining, QUIET_SECONDS))
        if not ready:
            continue
        try:
            data = os.read(fd, READ_CHUNK)
        except OSError:
            break
        if not data:
            break
        collected += data.decode('utf-8', errors='ignore')
    return collected


def drive_wpe(binary_path, test_file_path):
    """Drive wpe through a pty and verify it works."""
    # Create test file with some content
    with open(test_file_path, 'w') as f:
        f.write("int main(void) { return 0; }\n")

    # Fork a pty
    pid, fd = pty.fork()

    if pid == 0:
        # Child process - execute wpe.  A CI container has no TERM, and
        # curses cannot start without one: give the pty a common type.
        os.environ.setdefault("TERM", "xterm")
        # A fresh profile (an empty HOME, as in a CI container) is asked
        # "Which keys do you want?" before anything else, and the typed
        # line would be eaten by that box.  The keys driven below (F2 save,
        # Alt-X quit) are the Borland ones: say so, which also skips the box.
        os.environ["XWPE_KEYS"] = "borland"
        os.execv(binary_path, [binary_path, test_file_path])
    else:
        # Parent process - drive the editor
        try:
            # Wait until wpe has painted its screen and gone idle
            output = read_until_quiet(fd)

            # Type a line of text, and wait until it is on the screen
            os.write(fd, TYPED_LINE)
            output += read_until_text(fd, TYPED_MARK, TYPED_LIMIT_SECONDS)
            output += read_until_quiet(fd)

            # Press F2 to save (F2 is \e[12~ in vt220 numbering)
            os.write(fd, b"\x1b[12~")
            output += read_until_quiet(fd)

            # Press Alt-X to quit (Alt-X = \ex)
            os.write(fd, b"\x1bx")
            output += read_until_quiet(fd)

            # Wait for child to exit
            _, status = os.waitpid(pid, 0)
            exit_code = os.WEXITSTATUS(status) if os.WIFEXITED(status) else -1

            # Verify the file was saved with our added line
            with open(test_file_path, 'r') as f:
                content = f.read()

            success = (
                exit_code == 0 and
                "test line added by drive-wpe" in content
            )

            if not success:
                print(f"FAIL: exit_code={exit_code}")
                print(f"File content:\n{content}")
                print(f"Captured output:\n{output}")
                return False

            print("PASS: wpe launched, edited, saved, and quit successfully")
            return True

        finally:
            try:
                os.close(fd)
            except OSError:
                pass


def main():
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <wpe-binary> <test-file>")
        sys.exit(1)

    binary_path = sys.argv[1]
    test_file_path = sys.argv[2]

    if not os.path.exists(binary_path):
        print(f"ERROR: Binary not found: {binary_path}")
        sys.exit(1)

    success = drive_wpe(binary_path, test_file_path)
    sys.exit(0 if success else 1)


if __name__ == "__main__":
    main()