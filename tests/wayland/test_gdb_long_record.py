"""Native-Wayland twin of tests/x11/test_gdb_long_record.py.

The test body is the X11 module's, run here under this directory's
native-wl_surface `xwpe` fixture (conftest.py): a stop is marked when gdb's
answer to the frames is a megabyte or 2 MiB long.  Single source of truth --
see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_gdb_long_record")
