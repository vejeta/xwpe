"""The path of the endpoint the user wrote is the path that is asked, however long.

A gateway can carry an account, a project and a deployment in its address.  A path
of 512 bytes or more did not fit the room it was read into, and the request went
to /v1 of the same host without a word.  A listener on this machine records the
path of every request.
"""
import http.server
import threading

import pytest
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_until

pytestmark = requires("enable-ai")

WAIT_S = 20


class _Recorder(http.server.BaseHTTPRequestHandler):
    def _answer(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.server.paths.append(self.path)
        body = b'{"error":{"message":"recorded"}}'
        self.send_response(400)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    do_GET = do_POST = _answer

    def log_message(self, *args):
        pass


def _paths_asked(tmp_path, backend, tail, last):
    """The paths of every request of one chat turn at the endpoint http://HOST@tail, once one holds @last."""
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _Recorder)
    srv.paths = []
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": backend, "XWPE_AI_MODEL": "m",
           "XWPE_AI_ENDPOINT": "http://127.0.0.1:%d%s" % (srv.server_address[1], tail),
           "ANTHROPIC_API_KEY": "test-key-not-real", "OPENAI_API_KEY": ""}
    try:
        with WpeSession(str(tmp_path), "int x;\n", filename="a.c", env_extra=env) as s:
            s.key(ALT.AI)
            s.key("a")
            s.key("hi")
            s.key("\r", delay=1.0)
            assert wait_until(s, lambda: any(last in p for p in srv.paths), WAIT_S, what="the request"), srv.paths
    finally:
        srv.shutdown()
        srv.server_close()
    return srv.paths


# @scenario SC-ai-endpoint-long-path
@pytest.mark.parametrize("backend,last", [("openai", "/chat/completions"), ("claude", "/messages")])
@pytest.mark.parametrize("size", [40, 511, 512, 3000])
def test_the_path_of_the_endpoint_is_asked_whole(tmp_path, backend, last, size):
    path = ("/" + "/".join("p%04d" % i for i in range(size // 6 + 1)))[:size - 1] + "z"
    paths = _paths_asked(tmp_path, backend, path + "/", last)
    wrong = [p[:60] for p in paths if not p.startswith(path + "/")]
    assert not wrong, "asked elsewhere: %r" % wrong
    assert path + last in paths, [len(p) for p in paths]


# @scenario SC-ai-endpoint-query
@pytest.mark.parametrize("tail,want", [("/gw/v2?version=7", "/gw/v2/chat/completions?version=7"),
                                       ("/gw/v2/?version=7", "/gw/v2/chat/completions?version=7"),
                                       ("/?version=7", "/v1/chat/completions?version=7"),
                                       ("/gw/v2/?next=/a/", "/gw/v2/chat/completions?next=/a/"),
                                       ("?version=7", "/v1/chat/completions?version=7"),
                                       ("?next=/a/b", "/v1/chat/completions?next=/a/b")])
def test_a_query_of_the_endpoint_stays_behind_the_path(tmp_path, tail, want):
    """A gateway that wants its version after a "?": the request's own path goes before it."""
    assert want in _paths_asked(tmp_path, "openai", tail, "chat/completions")
