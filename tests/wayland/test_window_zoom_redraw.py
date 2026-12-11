"""Native-Wayland twin of tests/x11/test_window_zoom_redraw.py: a covered
window's pixel scrollbar does not bleed through the window above it (zoom,
three overlapping windows, a click that reorders, a cascade), on this display
as on X11.  The rows were guards of nothing here until the pixel scrollbar was
drawn by this backend."""
from conftest import run_x11_module

run_x11_module(__name__, "test_window_zoom_redraw")
