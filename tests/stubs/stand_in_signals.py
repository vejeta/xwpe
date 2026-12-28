"""The signals of a stand-in debugger, none of them late or lost.

The editor interrupts a stand-in with SIGINT, which has to reach the real
debugger at once.  A handler written in Python cannot promise that: it runs
only between two steps of the script, so a signal that comes just before a
read that waits is not seen until the read ends, and the read may never end.

Here the interpreter's own handler, which runs at any moment, writes the
signal's number to a pipe.  A stand-in either waits for that pipe together
with its input (wait), or leaves it to a thread while its main loop reads as
it likes (serve).

A stand-in is started by its name through PATH, so it says itself where this
module is: sys.path gets the folder tests/stubs before the import.
"""
import os
import select
import signal
import threading


class StandInSignals:
    """The signals a stand-in acts on.  Made in the main thread."""

    def __init__(self, actions):
        """@actions: for each signal, the function to call when it came."""
        self.actions = {int(number): action for number, action in actions.items()}
        self.read_end, self.write_end = os.pipe()
        os.set_blocking(self.write_end, False)
        signal.set_wakeup_fd(self.write_end)
        for number in self.actions:
            signal.signal(number, lambda *_: None)     # without a handler the pipe gets nothing

    def fileno(self):
        """For select(): readable once a signal came."""
        return self.read_end

    def next(self):
        """Wait for one signal and give its number; its function is not called."""
        return os.read(self.read_end, 1)[0]

    def wait(self, fds):
        """Act on every signal that comes, until one of @fds can be read.
        Return: those that can."""
        while True:
            ready = select.select([self.read_end] + list(fds), [], [])[0]
            if self.read_end in ready:
                ready.remove(self.read_end)
                action = self.actions.get(self.next())
                if action:
                    action()
            if ready:
                return ready

    def serve(self):
        """Act on every signal from now on in a thread of its own."""
        threading.Thread(target=self.wait, args=([],), daemon=True).start()
