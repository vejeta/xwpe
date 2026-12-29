"""Native-Wayland twin of tests/x11/test_cluster_pixels.py: the pixels of a
letter and the accent typed after it, on this display as on X11."""
from conftest import run_x11_module

run_x11_module(__name__, "test_cluster_pixels")
