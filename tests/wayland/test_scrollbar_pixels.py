"""Native-Wayland twin of tests/x11/test_scrollbar_pixels.py: the pixel
scrollbar's thumb, read from the screenshot, on this display as on X11."""
from conftest import run_x11_module

run_x11_module(__name__, "test_scrollbar_pixels")
