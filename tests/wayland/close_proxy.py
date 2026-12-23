"""A Wayland proxy that can send xdg_toplevel.close to the editor.

No compositor of the harness can be asked to close a window, and that close is what the window's close button
sends.  The proxy stands between the editor and the compositor's socket, passes every byte and every
descriptor on, and learns the id of the editor's xdg_toplevel from the requests that go by.  close_window()
then writes the one event nothing else can make: xdg_toplevel.close (opcode 1, no arguments).

A row asks for the fixture `window_closer` (conftest.py) before `xwpe`: the editor then connects to the proxy
and the fixture's function closes it.

Wire: a message is <object id:u32><size<<16 | opcode:u32> and its arguments, in the machine's byte order.
"""
import array
import os
import select
import socket
import struct
import threading

HEADER = 8
REGISTRY_BIND = 0            # wl_registry.bind(name, interface, version, new_id)
GET_REGISTRY = 1             # wl_display.get_registry(new_id)
GET_XDG_SURFACE = 2          # xdg_wm_base.get_xdg_surface(new_id, wl_surface)
GET_TOPLEVEL = 1             # xdg_surface.get_toplevel(new_id)
TOPLEVEL_CLOSE = 1           # the event xdg_toplevel.close
FDS_MAX = 28
WAIT_S = 10                  # the most the proxy waits for the editor's toplevel to exist


class CloseProxy:
    """Listen at @path, pass everything to the compositor at @upstream."""

    def __init__(self, path, upstream):
        self.path, self.upstream = path, upstream
        self.toplevel = None
        self.kinds = {1: "wl_display"}
        self.pending = b""
        self.lock = threading.Lock()
        self.client = None
        self.up = None
        self.stopped = threading.Event()
        self.toplevel_known = threading.Event()
        self.wake_in, self.wake_out = socket.socketpair()   # stop() writes here: the proxy's loop ends at once
        self.server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.server.bind(path)
        self.server.listen(1)
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def close_window(self):
        """Tell the editor its window was asked to close, as the compositor does for the close button."""
        assert self.toplevel_known.wait(WAIT_S), "the editor made no toplevel yet"
        with self.lock:
            self.client.sendall(struct.pack("=II", self.toplevel, HEADER << 16 | TOPLEVEL_CLOSE))

    def stop(self):
        """End the proxy: its sockets are closed and its thread is left to end."""
        self.stopped.set()
        self.wake_out.send(b"x")
        try:
            self.server.shutdown(socket.SHUT_RDWR)       # an accept that waits for an editor that never came
        except OSError:
            pass
        self.thread.join(WAIT_S)
        for sock in (self.client, self.up, self.server, self.wake_in, self.wake_out):
            if sock is not None:
                try:
                    sock.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
                sock.close()
        if os.path.exists(self.path):
            os.unlink(self.path)

    def _learn(self, data):
        """Read the requests in @data for the ids that lead to the toplevel."""
        self.pending += data
        while len(self.pending) >= HEADER:
            obj, word = struct.unpack_from("=II", self.pending)
            size, opcode = word >> 16, word & 0xffff
            if size < HEADER or len(self.pending) < size:
                return
            body, self.pending = self.pending[HEADER:size], self.pending[size:]
            kind = self.kinds.get(obj)
            if kind == "wl_display" and opcode == GET_REGISTRY:
                self.kinds[struct.unpack_from("=I", body)[0]] = "wl_registry"
            elif kind == "wl_registry" and opcode == REGISTRY_BIND:
                length = struct.unpack_from("=I", body, 4)[0]
                name = body[8:8 + length - 1].decode()
                self.kinds[struct.unpack_from("=I", body, len(body) - 4)[0]] = name
            elif kind == "xdg_wm_base" and opcode == GET_XDG_SURFACE:
                self.kinds[struct.unpack_from("=I", body)[0]] = "xdg_surface"
            elif kind == "xdg_surface" and opcode == GET_TOPLEVEL:
                self.toplevel = struct.unpack_from("=I", body)[0]
                self.toplevel_known.set()

    @staticmethod
    def _take(sock):
        data, anc, _flags, _addr = sock.recvmsg(65536, socket.CMSG_SPACE(FDS_MAX * 4))
        fds = array.array("i")
        for level, kind, raw in anc:
            if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
                fds.frombytes(raw[:len(raw) - len(raw) % fds.itemsize])
        return data, fds

    @staticmethod
    def _give(sock, data, fds):
        anc = [(socket.SOL_SOCKET, socket.SCM_RIGHTS, fds)] if fds else []
        sent = sock.sendmsg([data], anc)
        sock.sendall(data[sent:])
        for fd in fds:
            os.close(fd)

    def _run(self):
        try:
            self.client, _addr = self.server.accept()
            self.up = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self.up.connect(self.upstream)
        except OSError:
            return
        while not self.stopped.is_set():
            try:
                ready, _w, _x = select.select([self.client, self.up, self.wake_in], [], [])
            except (OSError, ValueError):
                return
            if self.wake_in in ready:
                return
            for sock in ready:
                try:
                    data, fds = self._take(sock)
                except OSError:
                    return
                if not data:
                    return
                if sock is self.client:
                    self._learn(data)
                    self._give(self.up, data, fds)
                else:
                    with self.lock:
                        self._give(self.client, data, fds)
