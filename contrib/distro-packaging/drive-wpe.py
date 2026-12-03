#!/usr/bin/env python3
"""
Drive wpe under a pty: open a file, type a line, F2 save, Alt-X quit.
Assert the file on disk and exit status 0.
"""
import os
import pty
import sys
import time
import signal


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
        os.execv(binary_path, [binary_path, test_file_path])
    else:
        # Parent process - drive the editor
        try:
            # Give wpe time to start up and paint
            time.sleep(1.0)

            # Read initial output
            output = os.read(fd, 4096).decode('utf-8', errors='ignore')

            # Type a line of text
            os.write(fd, b"// test line added by drive-wpe\n")

            # Wait a bit for the text to be processed
            time.sleep(0.5)

            # Press F2 to save (F2 is \e[12~ in vt220 numbering)
            os.write(fd, b"\x1b[12~")

            time.sleep(0.3)

            # Press Alt-X to quit (Alt-X = \ex)
            os.write(fd, b"\x1bx")

            time.sleep(0.3)

            # Read any remaining output
            try:
                remaining = os.read(fd, 4096).decode('utf-8', errors='ignore')
                output += remaining
            except OSError:
                pass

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