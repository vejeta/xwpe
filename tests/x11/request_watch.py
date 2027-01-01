"""Write down what the programs that start from now on ask of the X server.

Run with the system python (python-xlib), not the test venv:
  python3 request_watch.py

It prints "watching" once the server records for it, and then one line for
each core request: its number, for InternAtom the name behind it, and for
AllocColor the colour asked for.  It goes on until it is ended.
"""
import struct

from Xlib import display
from Xlib.ext import record

INTERN_ATOM = 16
ALLOC_COLOR = 84
NO_RANGE = (0, 0)
NO_EXTENSION = (0, 0, 0, 0)


def requests_in(data):
    """(number, name, colour or "") of each request in what the server handed over."""
    at = 0
    while at + 4 <= len(data):
        number, _, units = struct.unpack_from("=BBH", data, at)
        if units == 0:                      # a request longer than the field says: its size is not needed here
            return
        name = ""
        if number == INTERN_ATOM:
            length = struct.unpack_from("=H", data, at + 4)[0]
            name = data[at + 8:at + 8 + length].decode("latin-1")
        if number == ALLOC_COLOR:
            name = "%04x/%04x/%04x" % struct.unpack_from("=HHH", data, at + 8)
        yield number, name
        at += 4 * units


def show(reply):
    if reply.category == record.StartOfData:
        print("watching", flush=True)
    if reply.category == record.FromClient:
        for number, name in requests_in(reply.data):
            print(number, name, flush=True)


def main():
    asks, answers = display.Display(), display.Display()
    context = asks.record_create_context(0, [record.FutureClients], [{
        "core_requests": (1, 127), "core_replies": NO_RANGE, "ext_requests": NO_EXTENSION,
        "ext_replies": NO_EXTENSION, "delivered_events": NO_RANGE, "device_events": NO_RANGE,
        "errors": NO_RANGE, "client_started": False, "client_died": False}])
    asks.sync()
    answers.record_enable_context(context, show)


if __name__ == "__main__":
    main()
