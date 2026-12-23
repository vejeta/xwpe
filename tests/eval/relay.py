"""A relay from the machine's loopback to the one address and port of the model server.

The reference lane (``qwen-cli-local``) lives in a sandbox whose network is that of its own, with exactly one
forward: a port of the host's loopback.  A model server that listens on another address of the machine (llama-server
on the docker bridge, 172.17.0.1:8089) is out of that sandbox's reach.  The runner starts a relay for the length of the
lane's runs: it listens on 127.0.0.1 at a port of its own choosing, hands every connection to the server's address and
port and to nothing else, and ends when the runner leaves.  The sandbox's one forward then points at the relay's port,
and the lane sees nothing wider than the editor's own lane does: the one server.

Standard library only; a connection is two threads that copy bytes until either side closes.
"""
import socket
import threading
import urllib.parse

LOOPBACK = "127.0.0.1"
LOOPBACK_NAMES = ("localhost", "127.0.0.1", "::1")
CONNECT_TIMEOUT_S = 5.0
CHUNK = 65536
BACKLOG = 16


def endpoint_target(endpoint):
    """``(host, port)`` of a server address such as ``http://172.17.0.1:8089/v1``."""
    parsed = urllib.parse.urlparse(endpoint)
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    return parsed.hostname, port


def is_loopback(endpoint):
    """True when the address is already the machine's own loopback: nothing to relay."""
    return endpoint_target(endpoint)[0] in LOOPBACK_NAMES


class Relay:
    """One listener on the loopback that forwards to one fixed ``(host, port)``."""

    def __init__(self, host, port):
        self.target = (host, port)
        self.sock = None
        self.port = None
        self.thread = None
        self.live = []
        self.lock = threading.Lock()
        self.running = False

    def start(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind((LOOPBACK, 0))
        sock.listen(BACKLOG)
        self.sock = sock
        self.port = sock.getsockname()[1]
        self.running = True
        self.thread = threading.Thread(target=self.accept_loop, daemon=True)
        self.thread.start()
        return self

    def accept_loop(self):
        while self.running:
            try:
                client, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self.serve, args=(client,), daemon=True).start()

    def serve(self, client):
        """Connect to the one target and copy both ways; nothing is read of what passes."""
        try:
            upstream = socket.create_connection(self.target, timeout=CONNECT_TIMEOUT_S)
        except OSError:
            client.close()
            return
        upstream.settimeout(None)
        with self.lock:
            self.live += [client, upstream]
        for source, sink in ((client, upstream), (upstream, client)):
            threading.Thread(target=self.copy, args=(source, sink), daemon=True).start()

    @staticmethod
    def copy(source, sink):
        try:
            while True:
                data = source.recv(CHUNK)
                if not data:
                    break
                sink.sendall(data)
        except OSError:
            pass
        for sock in (source, sink):
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def stop(self):
        """Close the listener and every connection it still holds."""
        self.running = False
        if self.sock is not None:
            try:
                self.sock.shutdown(socket.SHUT_RDWR)      # wakes the thread that waits in accept()
            except OSError:
                pass
            try:
                self.sock.close()
            except OSError:
                pass
            if self.thread is not None:
                self.thread.join(timeout=2)
        with self.lock:
            live, self.live = self.live, []
        for sock in live:
            try:
                sock.close()
            except OSError:
                pass

    def endpoint(self, original):
        """``original`` with its host and port replaced by this relay's."""
        parsed = urllib.parse.urlparse(original)
        return urllib.parse.urlunparse(parsed._replace(netloc="%s:%d" % (LOOPBACK, self.port)))

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.stop()
        return False
