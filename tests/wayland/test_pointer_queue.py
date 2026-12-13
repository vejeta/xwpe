"""Native-Wayland twin of tests/x11/test_pointer_queue.py: the same bodies, run
under this directory's native-wl_surface `xwpe` fixture."""
from conftest import run_x11_module

run_x11_module(__name__, "test_pointer_queue")
