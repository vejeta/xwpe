# xwpe internals

Notes for contributors and porters. For user documentation see
`README.md` and `info xwpe`.

## SCREENCELL buffer model (1.6.0)

Version 1.6.0 replaced the 1993 byte-based screen buffer with
`SCREENCELL` (int ch + int attr per cell). UTF-8 is decoded via
`mbrtowc()` and stored as one value per visible column.

| Component | Before (1.5.x) | After (1.6.0) | Why |
|-----------|----------------|---------------|-----|
| Screen buffer | `char *schirm` (2 bytes/cell: char + attr) | `SCREENCELL *schirm` (int ch + int attr) | Holds decoded `wchar_t`; 1 cell = 1 visual column |
| Buffer macros | `*(schirm + 2*MAXSCOL*y + 2*x)` | `schirm[y*MAXSCOL+x].ch` | No byte offset math, supports values > 255 |
| Display loop | 1 byte per iteration | `mbrtowc()` decodes multi-byte, `i += nb` (bytes), `j++` (column) | One character per column regardless of byte count |
| Wide chars | Not handled | `wcwidth()` after decode; width=2 fills second cell | Emoji and CJK take 2 columns |
| Terminal refresh | `addch(c)` | `add_wch(&cc)` for wide, `addch(sp_chr[c])` for ACS | ncursesw native wide character output |
| Change detection | byte compare | struct field compare | Same logic, different type |
| Buffer alloc | `MALLOC(2 * MAXSCOL * MAXSLNS)` | `MALLOC(sizeof(SCREENCELL) * MAXSCOL * MAXSLNS)` | 8 bytes/cell instead of 2 |
| Save/restore | `e_gt_byte`/`e_pt_byte` | `memcpy` of SCREENCELL | Full cell preserved |
| ncurses | `-lncurses` | `-lncursesw` | Wide character API only in ncursesw |
| Resize | Not handled | `KEY_RESIZE` -> realloc + repaint | Modern terminals resize dynamically |
| Keyboard | VT100/Sun mapping | PC keyboard (PageUp, Home, End) | Original was for 1990s hardware terminals |

## Double-buffer rendering

xwpe maintains `schirm` (desired state) and `altschirm` (on-screen
state). `e_t_refresh()` (terminal) and `e_x_refresh()` (X11) compare
cell by cell and only repaint differences -- the same approach as
virtual DOM diffing in modern UI frameworks.

## Popup save/restore (PIC system)

`e_open_view()` saves the schirm region under a popup into a `PIC`
struct. `e_close_view()` restores it. The PIC does NOT save X11
border flags (`extbyte`). To compensate, `e_x_refresh()` clears
extbyte for the interior of all windows before rendering, preventing
hidden windows' borders from bleeding through.

## X11 border system

Since v1.6.3 with Xft, window borders are rendered as Unicode
box-drawing characters (U+2500 ─, U+2502 │, U+250C ┌, etc.) via
`XftDrawStringUtf8`, matching the terminal mode's ncurses ACS
rendering. The border characters are stored in SCREENCELL as ACS
indices 1-6 (set via RE1-RE6/RD1-RD6 in `we_xterm.c`).

The old NEWSTYLE `XDrawLine` system (`extbyte` array with per-cell
border flags) is disabled when Xft is active. Without Xft, the
legacy XDrawLine path is still used as fallback.

### X11 window state indicators (F R A S)

In NEWSTYLE X11 mode, four single-letter indicators appear on the
left border of each editor window (`we_wind.c:414-422`):

- **F** (y+2): File marker
- **R** (y+4): Read marker
- **A** (y+6): (historical, meaning undocumented)
- **S** (y+8): Save state (only shown when `f->ins != 8`)

These are clickable in X11 mode. They are an original Kruse/Payne
design element, not present in terminal mode (which has no room
for them in a single-column border).

### extbyte (legacy, non-Xft)

The `extbyte` flat array stores per-cell border flags (top, bottom,
left, right line segments). Known issue: no awareness of window
stacking -- hidden windows' border flags persist and must be cleared
explicitly.

## Cairo+Pango rendering backend (1.6.3)

Version 1.6.3 adds a Cairo+Pango rendering path alongside Xft.
The architecture follows Kruse's function pointer pattern: the
`WpeRenderBackend` struct (`we_render.h`) holds function pointers
for draw_rect, draw_text, draw_acs, flush, resize.  The X11 init
sets them to Cairo implementations; terminal mode ignores them.

### Text rendering: dual engine

ASCII (32-127) is rendered via **cairo_ft** -- FreeType directly
through Cairo's `cairo_show_glyphs()`.  One glyph struct on the
stack per call, no allocation, no heap pressure.

Non-ASCII (UTF-8 multibyte, emoji) falls back to **Pango** via
`pango_cairo_show_layout()`.  This is rare during normal editing
and scrolling.

Pango's `PangoLayout` corrupts the heap under heavy reuse (thousands
of `set_text` + `show_layout` per second causes `pango_layout_line_unref`
refcount underflow).  The cairo_ft path avoids this entirely for ASCII.

### Font fitting

Both Pango and cairo_ft need their font size adjusted to match
Xft's cell grid exactly.  Xft gives cells of `font_width x font_height`
pixels (typically 8x17).  Pango and FreeType at the same point size
produce different pixel dimensions.  The solution: iterative reduction
from `font_height` downward until the rendered glyph "M" fits within
the cell.

    Pango: pango_font_description_set_absolute_size(font, px * PANGO_SCALE)
    cairo_ft: cairo_matrix_init_scale(&mat, sz, sz)

### Scrollbar drag and the schirm model

The scrollbar drag loop (`e_scroll_drag_v` in `we_mouse.c`) uses
`XGrabPointer` + `MotionNotify` events with coalescing.  Each step:

1. `e_scroll_invalidate_content(f)` -- memset only the editor
   content cells in altschirm (not menu, borders, status bar)
2. `e_scroll_render_lines(f)` -- calls `e_pr_line` for visible
   lines (not `e_pr_c_line` which needs breakpoint array init)
3. `e_refresh()` -- diff renders only changed cells + chrome

Critical: `f->s->c.y` must be synced to `f->b->b.y` before calling
`e_pr_line`.  The macro `NUM_LINES_OFF_SCREEN_TOP` expands to
`f->s->c.y`, and `e_pr_line` uses it to calculate screen positions.
Without this sync, line addresses go out of range and crash.

Do NOT call `e_abs_refr()` during drag -- it memsets ALL 2400+
altschirm cells, forcing a full-screen redraw that is too slow for
60fps drag.  Do NOT call `e_pr_c_line` -- it accesses `s->brp[]`
(breakpoint array) which needs initialization from `e_abs_refr`.

### Resize flicker prevention

Four techniques combined:

- `XSetWindowBackgroundPixmap(display, window, None)` -- X server
  does not paint exposed areas
- `StaticGravity` -- X server does not move old pixels on resize
- `XCheckTypedWindowEvent` loop to compress ConfigureNotify events
- `_NET_WM_SYNC_REQUEST` protocol -- WM waits for app to finish
  painting before showing the resized window

### Window move: compositor-style recomposition

Kruse's window manager is a software compositor.  The correct screen
is the result of layering: desktop -> windows bottom-to-top -> borders
-> content.  The original `e_schirm` rebuilds this entire stack via
`e_abs_refr` (memset altschirm) each frame -- correct but slow.

The original `e_ed_kst` -> `e_change_pic` -> `e_close_view` cycle
caused TWO flushes per drag step: one showing the desktop with the
window removed, one showing the window at the new position.  The first
flush was the visible black flash.

`e_move_window_recompose` (we_wind.c) replaces this with a single-pass
compositor:

1. `e_restore_pic_to_schirm` -- restore saved background to schirm
2. `e_refresh_area` -- invalidate old rectangle in altschirm
3. `e_open_view` -- save new background from schirm
4. `e_ed_rahmen` -- draw borders at new position
5. `e_render_window_content` -- type-dispatched content (editor, file
   manager, data dialog, file dropdown)
6. `e_refresh_area` -- invalidate new rectangle
7. `e_cursor_pos_only` -- position cursor
8. `e_refresh` -- **single flush** (content + chrome + cursor)

No intermediate refreshes.  The Pixmap is fully composed before one
XCopyArea copies it to the window.  Same pattern for Wayland:
`wl_surface.commit` replaces XCopyArea, through `wpe_wlframe_present`, the
only commit of the editor's surface.

### Single-flush architecture

`fk_show_cursor` renders cursor cells to the Pixmap but does NOT flush
them individually.  The single `WpeRender.flush_all()` in `e_x_refresh`
after `fk_show_cursor` copies the complete frame.

`WpeRender.blit` (cr_blit in we_render_cairo.c) provides Pixmap-to-Pixmap
copy within the backbuffer via `XCopyArea(pixmap, pixmap)`.  Not yet
used for window move but available as an optimization for large
resolutions (4K, 12000+ cells).

### Chrome post-pass

After the cell loop, `wpe_render_chrome()` draws modern scrollbar
chrome (thin track, proportional thumb, triangular arrows) over the
scrollbar column.  Only applies to text editor windows (DTMD_ISTEXT).
Named functions: `cr_chrome_arrow_up`, `cr_chrome_arrow_down`,
`cr_chrome_track`, `cr_chrome_thumb`, `cr_chrome_vscrollbar`.

#### Chrome must follow the compositor: index by Z-LEVEL, not window number

The chrome is a SEPARATE pass from the cell compositor, so it must use
the SAME window ordering or the two disagree and scrollbars paint over
the wrong windows.  Two parallel arrays, both indexed by **z-level**
(`f[1]` = bottom of the stack ... `f[mxedt]` = top = active):

| Array | Meaning |
|-------|---------|
| `cn->f[z]`   | the `FENSTER *` at z-level `z` |
| `cn->edt[z]` | that window's NUMBER |

The cell compositor `e_repaint_desk_nopic` walks `f[1..mxedt]` and treats
`f[mxedt]` as active.  `wpe_render_chrome` MUST do the same: iterate
`WpeEditor->f[w]`, active = `(w == mxedt)`.

Bug we hit (#165): the chrome instead indexed `f[edt[w]]` (by window
NUMBER) and tested `edt[w] == edt[curedt]` for active.  That matches the
z-level walk ONLY while `edt` is the identity permutation -- i.e. while
no window has ever been raised.  After a mouse click raises a covered
window, `e_switch_window` permutes `edt`, the two passes disagree, and
the chrome reads the wrong window's geometry -> scrollbars bleed.
**Rule: any pass that draws per-window must index `f[]` by z-level and
take `f[mxedt]` as active, exactly like `e_repaint_desk_nopic`.**

#### Clipping a covered window's scrollbar: SET algebra, not even-odd

The fluid scrollbars are drawn directly to the Cairo surface, after the
cells, z-order-blind.  So each window's bars must be clipped to the part
of it still visible: its own rectangle MINUS the union of every window
stacked above it.  Helpers (we_render_cairo.c):

- `cr_window_pixel_rect(f, *r)` -- window cells -> device-pixel rect.
- `e_chrome_visible_region(ed, w)` -- `f[w]`'s rect minus the higher
  windows, as a `cairo_region_t`.
- `cr_clip_to_region(reg)` -- clip the context to that region.

**Do NOT clip with an even-odd fill-rule path** (rect_self + rect_cover1
+ rect_cover2, `CAIRO_FILL_RULE_EVEN_ODD`).  Even-odd computes the XOR of
the rectangles, which equals "self minus the covers" only while the
covering windows do not overlap EACH OTHER.  In a cascade they do: a
point under TWO higher windows lies in 3 rectangles (self + 2 covers) ->
odd -> even-odd wrongly keeps it INSIDE the clip, so window 1's scrollbar
reappears exactly in the triple-overlap band (the original #165 report:
"the scrollbar of the first window reappears where it intersects the
third").  `cairo_region_subtract_rectangle` does true integer-rectangle
set difference and a region is a list of DISJOINT rectangles, so filling
them with the default winding rule is an exact clip.  **Rule: subtract
overlapping regions with `cairo_region_t`, never with an even-odd path.**

A second, orthogonal check (`e_chrome_col/row_content_visible`) skips the
bar entirely when a window is covered down to just its border, so it
shows the plain border line instead of a lone floating scrollbar.

Regression net: `tests/x11/test_window_zoom_redraw.py` --
`test_triple_overlap_no_scrollbar_bleed` builds the exact 3-window
double-cover via Size/Move and asserts no bleed; `test_zoom_*`,
`test_cascade_*`, `test_click_reorder_*` cover the z-order paths.

### New files

| File | Purpose |
|------|---------|
| `we_render.h` | WpeRenderBackend struct, function pointer API |
| `we_render.c` | Global WpeRender instance |
| `we_render_cairo.c` | Cairo+Pango+FreeType backend, chrome post-pass |

### Build dependencies

Cairo requires: `libcairo2-dev`, `libpango1.0-dev` (pangocairo).
Detection via `PKG_CHECK_MODULES` in `configure.ac`.  When Cairo
is not available, the Xft path is used as fallback.  When X11 is
not available, ncurses terminal mode is used (unchanged).

## ncurses mouse drag and window relayout (1.6.3)

### xterm mouse mode 1002

Terminal mouse drag requires mode 1002 (`\033[?1002h`), which reports
`REPORT_MOUSE_POSITION` events while a button is held.  Mode 1000
(the default ncurses click mode) only reports press and release, not
motion.  Mode 1002 is the same protocol used by Midnight Commander,
tmux, and vim for drag operations.

Written only by the terminal's mode switch (`e_t_private_modes_on` /
`_off` in `we_term.c`): on at terminal init and whenever the editor
takes the terminal back from a program, off whenever it hands the
terminal over (`e_t_terminal_hand_over`) or gives it back at the end
(`e_t_terminal_release`).  The Run loop pauses and resumes them through
`e_t_mouse_tracking_pause` / `_resume`.  Mode 1000 is written before
1002 for terminals that have only the click mode.  SGR extended
coordinates (`\033[?1006h`) are enabled alongside mode 1002 for
terminals wider than 223 columns, where the X10 encoding cannot
represent the coordinate.

### g_mouse_buttons: global button state

```c
int g_mouse_buttons = 0;  /* bitmask: bit 0 = button 1, etc. */
```

Declared in `we_term.c`, declared `extern` in `edit.h`.  Updated
in two places:

1. `e_t_getch` KEY_MOUSE handler: decodes `BUTTON1_PRESSED` /
   `BUTTON1_RELEASED` and sets/clears bit 0.
2. `fk_t_mouse`: reads `g_mouse_buttons` to determine if a drag
   is in progress and sets `e_mouse.k` accordingly.

Why a global instead of using `e_mouse.k` directly: `e_mouse.k` is
written by `fk_t_mouse` and read by `we_mouse.c` drag loops.  When
a popup opens during a drag (e.g. F9 error popup), the popup's own
event loop consumes PRESSED/RELEASED pairs, leaving `e_mouse.k` in
an inconsistent state when the popup closes.  `g_mouse_buttons`
tracks the physical button state independently of any popup's event
consumption.

### e_mouse_flush (we_mouse.c)

Called at the exit of popup/menu event loops (`e_mess_win`,
`e_opt_kst`) to resynchronise mouse state after a popup:

1. Drain all pending `KEY_MOUSE` events from the ncurses queue
   via `getmouse()` (on the terminal only; a graphical display has no
   terminal queue).
2. Reset `g_mouse_buttons = 0`.

Without this, the first drag after a popup hangs because stale
RELEASED events are queued.  It does not write the mouse modes: they
stay on while the editor owns the terminal, and writing them here put
mouse reporting on the terminal a graphical xwpe was started from.

### Window relayout on resize (we_wind.c)

`e_relayout_windows()` handles proportional window scaling when
the terminal is resized (SIGWINCH in terminal mode, ConfigureNotify
in X11 mode).

The algorithm uses **edge-attachment detection**: for each window
coordinate (top, bottom, left, right), it checks whether the
coordinate was touching the screen edge before the resize.  Edge-
attached coordinates follow the edge (stay at row 1, or track
MAXSLNS-2).  Interior coordinates scale proportionally:

```c
int e_scale_y(int y, int old_h, int new_h)
{
    return (y * new_h + old_h / 2) / old_h;  /* round-to-nearest */
}
```

Round-to-nearest prevents ratio drift: without it, repeated 1-row
shrink/grow cycles accumulate truncation error and windows slowly
collapse toward the top.

Minimum window dimensions: 3 lines height, 10 columns width.
Minimum terminal: MAXSLNS >= 6, MAXSCOL >= 30.

### SCHIRM_INBOUNDS bounds checking (unixmakr.h)

```c
#define SCHIRM_INBOUNDS(y, x) \
    ((y) >= 0 && (y) < MAXSLNS && (x) >= 0 && (x) < MAXSCOL)
```

All schirm access macros (`e_pr_char`, `e_gt_char`, `e_gt_col`,
`e_pt_col`, `e_gt_flags`, `e_pt_flags`) check bounds before
accessing `schirm[y * MAXSCOL + x]`.  Out-of-bounds writes are
silently dropped; out-of-bounds reads return space/0.

This prevents heap corruption when dialogs or windows extend beyond
the terminal during resize.  Before SCHIRM_INBOUNDS, a dialog wider
than the terminal would write past the schirm allocation and corrupt
the heap, producing crashes that appeared random.

### Messages window positioning (we_wind.c, we_edit.c, we_prog.c)

`e_position_messages_window()` enforces a 2/3 + 1/3 vertical split
when Messages is created or repositioned:

- Editor windows occupy the top 2/3 of the screen
- Messages occupies the bottom 1/3
- If only one editor window exists, it is resized to make room
- Messages fills the full width (columns 0 to MAXSCOL-1)

Called from: `e_edit` (Messages creation), `e_run_make` (F9),
and `e_relayout_windows` (resize with Messages open).

### Dialog resize during SIGWINCH (we_opt.c, we_term.c)

Dialogs (`e_opt_kst`) are boxes of the layout owner (`we_layout.c`):
the dialog opens through `wpe_box_open` with a `CENTRED_WINDOW` rule and
a draw hook (`e_opt_box_draw`).  On a resize the owner's walk drops the
old background, places the dialog again by its rule and calls the hook;
the dialog loop then only resets the focus (`e_opt_after_resize`).  A
picker that floated over the dialog is followed by `wpe_box_redraw`
(in place, so a dialog the user moved keeps its place).

Three mechanisms prevent crashes and artifacts:

1. **SIGWINCH blocking in e_t_refresh**: `sigprocmask(SIG_BLOCK)`
   prevents a second SIGWINCH from resizing ncurses stdscr while
   `move()`/`addch()` are iterating.  The pending signal is
   delivered after `sigprocmask(SIG_SETMASK)` restores the mask.
   The iteration is also clamped to `min(MAXSLNS, LINES)` x
   `min(MAXSCOL, COLS)` as a second guard.

2. **PIC invalidation before repaint**: `e_free_all_pics()` frees
   all FENSTER PICs before `e_repaint_desk` creates fresh ones.
   Without this, `e_firstl` creates PICs with stale pre-resize
   coordinates that corrupt the PIC stack and hang F9.

3. **Dialog clipping**: when the terminal is smaller than the
   dialog's original dimensions, `e_opt_element_visible()` skips
   elements outside the frame during initial draw, and the
   interactive loop is bypassed entirely (only Esc and resize
   accepted).  `e_repaint_desk_nopic()` redraws all windows with
   frames on dialog close without creating PICs.

## Source file overview

| File | Purpose |
|------|---------|
| `edit.h` | Main header, all type definitions |
| `we_term.c` | Terminal rendering (ncurses), mouse, debug output |
| `we_xterm.c` | X11 rendering, event loop, border segments |
| `WeXterm.c` | X11 initialisation, font, color, GC setup |
| `we_wind.c` | Window management, popup save/restore, frames |
| `we_edit.c` | Editor core, undo/redo, cursor movement |
| `we_debug.c` | Debugger backends (gdb, jdb, pdb), pipe management |
| `we_prog.c` | Compiler integration, F9, Run, error parsing |
| `we_fl_unix.c` | File Manager |
| `we_mouse.c` | Mouse event handling |
| `we_menue.c` | Menu system |
| `we_opt.c` | Options dialogs |
| `WeSyntax.c` | Syntax highlighting engine |
| `we_homehold.c` | What a command of the assistant may not write when the workspace is the user's home |
| `we_testdump.c` | The state channel tests read (`XWPE_TEST_DUMP_FD`) |
| `we_testseam.c` | The one reader of the fault and crash a test asks for (`XWPE_TEST_FAULT`, `XWPE_TEST_CRASH`, guard `XWPE_TEST_SEAMS`) |

## The faults a test asks for (`XWPE_TEST_FAULT`, `XWPE_TEST_CRASH`)

A test of the running editor can refuse memory at a named point
(`XWPE_TEST_FAULT=<name>:<N>`, or `<name>:<N>@<k>` for the k-th action that
enters a point of the text's owner) or make a terminal editor crash at its
first wait for a key (`XWPE_TEST_CRASH=1`).  Both are for the test suite and
do nothing alone: they are honoured only when `XWPE_TEST_SEAMS=1` is set
too, which the test harness does for every editor it starts
(`tests/gui_owner.py`).  With the guard, a value the editor cannot read (an
unknown name, a count that is not a number from 1 to 1000000, an `@k` on a
fault that takes none, a fault whose code this build lacks) stops the
editor at start with one line on stderr and status 2, so a row never runs
against an editor that has no fault.  `XWPE_TEST_CRASH` is honoured by the
terminal editor only.

`we_testseam.c` reads the three variables once, in one function, and holds
the one table of fault names (`WPE_TEST_FAULTS` in `we_testseam.h`).  A seam
asks it for its count (`wpe_test_fault_count`) and keeps its own counter and
its own effect.  `tests/check-test-seams.sh` fails when another file names
these variables, when a fault has no seam or no row, when the owner
reads a number without an end pointer, and when a run notes the descriptors
it was started with before it reads what a test asked for (the read owner
probes this system's pipes while it notes them, and a seam that plays a
system whose pipes differ has to be armed before that probe).

## The state channel for tests (`XWPE_TEST_DUMP_FD`)

With `XWPE_TEST_DUMP_FD` naming a descriptor open for writing, the editor
writes its state there each time it is about to block for a key: the keys
taken so far, where the next key is read (`edit`, `prefix`, `menu`,
`dialog:<title>`, `message`, `filemanager`), every text window's lines,
cursor, marks, modified count and undo depth, and the search strings,
ended by `E <seq>`.  The format is in `we_testdump.h`.  A test then knows
the editor has taken its keys without a fixed wait, and reads the text
without saving.  Unset, nothing is installed.

`tests/edit_model/oracle.py` is the session that reads it,
`tests/edit_model/probe.py` checks that every kind of operation is
answered wherever its keys land, and `tests/edit_model/selfcheck.py` runs
seeded walks with checks of the editor against itself (Ctrl-U gives the
text before an operation back, marks and breakpoints stay inside the text,
the screen and the saved file are the dump's):

```sh
tests/.venv/bin/python tests/edit_model/selfcheck.py --seed 1 --ops 100
```

## CHECKHEADER: automatic header dependency tracking

Enabled by `#define CHECKHEADER` in `model.h`.  When the user presses
F9, `e_check_header()` (we_prog.c) recursively follows `#include "..."`
directives and checks if any header's mtime is newer than the object
file.  If so, recompilation is triggered.

The parser handles:
- `/* ... */` block comments (multi-line)
- `//` line comments
- `#if 0` ... `#endif` blocks (skipped, including nested conditionals)
- `#ifdef`/`#ifndef` blocks (followed conservatively -- no symbol table)

Named functions:
- `e_chk_skip_whitespace_and_comments` -- skip whitespace + both comment styles
- `e_chk_track_conditional` -- #if/#ifdef/#ifndef/#else/#endif depth tracking
- `e_chk_extract_include` -- extract path from `#include "..."`
- `e_chk_next_directive` -- advance to next preprocessor directive
- `e_chk_save_if_open` -- auto-save if the header is open in the editor

Only `#include "..."` (quoted) includes are followed.  System includes
(`#include <...>`) are ignored -- they are system headers whose
timestamps are irrelevant for project recompilation.

Unit test: `tests/test_checkheader.c` (10 cases), runs via `make check`.

## Debugger backend architecture

Debugger type is `e_deb_type`: 0=gdb, 1=sdb, 2=dbx, 3=xdb, 4=jdb,
5=pdb, 6=a68g, 7=DAP. The first seven are text backends: each uses the
same pipe infrastructure but differs in prompt detection, command
syntax, and output parsing. In X11 mode, the debugger runs via named
pipes (`npipe[0-4]`); in terminal mode, regular pipes
(`rfildes/wfildes/efildes`).

`DEB_DAP` (7) is different in kind: a Debug Adapter Protocol client that
gives source-level debugging for any language with a DAP adapter (Go via
Delve, Rust via gdb, ...). It is its own subsystem -- engine + transports
+ a per-language descriptor -- documented separately in **HACKING-DAP.md**.
This section covers only the text backends.

The **LSP client** is a sibling subsystem on the same JSON-RPC plumbing:
`we_lsp.c` is the editor-free engine (spawn a language server, initialize,
manage the open document, issue requests) and a bridge in `we_debug.c`
binds the `Alt-Q` prefix to IDE features -- completion, hover, go-to-def,
references, rename, diagnostics -- for Scala, C/C++, Python, Go and Rust.
A new server is a row in the `e_lsp_servers[]` descriptor table, not new
code. Documented separately in **HACKING-LSP.md**.

### Program output via pty (all modes)

`openpty()` creates a master/slave pair. gdb redirects the inferior's
stdout to the slave via `r > /dev/pts/N`. The parent reads from the
master fd.  After each debug step, `e_d_pty_flush_to_messages()`
drains the pty and writes new output to the Messages buffer.  The
`call (void)fflush(0)` gdb command forces the inferior to flush its
stdio buffers before draining.

This replaces the old xterm-based approach (1993-2026) where an
xterm window displayed program output.  The pty approach is used by
Eclipse CDT, VS Code, and gdbgui.  Benefits: no focus stealing, no
external window, Wayland-compatible.

### Start symbol

`e_get_start_symbol()` returns the configured entry point (default
"main").  Used by `e_mk_brk_main()` across all backends.  Ctrl-G R
and Ctrl-G T both set a breakpoint at the start symbol before
running.  Configurable via "Start sYmbol:" in Compiler-Options.

### System frame auto-skip

When gdb steps into system/library code (libc, runtime startup),
the source file is not found locally.  Instead of showing an error,
`e_read_output` sends `tbreak main` + `continue` to skip past the
system frames and stop at the next user function.

### Clean program exit

`e_read_output` detects `[Inferior ... exited` in gdb's response
and calls `e_d_quit()` cleanly instead of letting subsequent
commands produce "no process to debug" errors.

### Event-driven I/O (1.6.3)

The 1993 debugger communication was synchronous: `e_d_line_read`
blocked waiting for gdb.  When the debugged program blocked on
`fgets`/`scanf`, the IDE froze.

`wpe_fd_poll` (we_fdloop.c) multiplexes all file descriptors with
`poll()` and per-fd callbacks.  Both modes integrate with the poll
loop:

- **X11**: `e_x_getch` registers the X11 connection fd (NULL
  callback, poll-only) so keyboard events wake up poll alongside
  gdb and pty data.
- **Terminal**: `e_t_read_turn` is the one turn of the keyboard reader, the
  same in every mode.  It takes an event the decoder (`we_keydec.c`) holds,
  gives up a half arrived Esc whose 25 ms are up, feeds the decoder one token
  that `e_t_next_byte` took with no wait, and only when nothing came sleeps:
  `e_t_key_sleep` registers STDIN_FILENO and calls `wpe_fd_poll(-1)` to wait
  for any fd (a loop timer wakes it at the Esc deadline), and a held button's
  wait sleeps once in `e_fd_hold_wait`.  No read of the keyboard waits a
  number of milliseconds.  The decoder joins multi-byte UTF-8 into code points
  and keeps a half arrived letter or sequence between turns.

The incremental gdb parser (`e_d_accum_t`) processes one line per
callback instead of looping in `e_read_output`.  Three functions:
`e_d_accum_init` (register fds), `e_d_accum_line` (process one line),
`e_d_accum_complete` (parse response, flush pty, position cursor).

Program output goes through the pty.  `e_d_pty_read_to_messages`
drains the pty and appends char-by-char to the Messages buffer via
`e_d_messages_append_char` (handles \r, \n, \b, printable).
`e_d_messages_redraw` scrolls the viewport and refreshes.

After each step, `e_d_flush_inferior_stdout` sends
`call (void)fflush(0)` to gdb so that `printf` without `\n` is
visible immediately (same technique as Eclipse CDT and gdbgui).

User keyboard input during `fgets`: `e_debug_console_input`
(we_edit.c) writes to the pty master via `e_d_pty_write_utf8`.
The pty terminal discipline echoes characters back, which the pty
callback displays in Messages.

### Dead key compose and UTF-8 input (1.6.3)

XIM/ibus does not always compose dead keys (the dead key event is
consumed by `XFilterEvent` but `XmbLookupString` returns the base
character uncomposed).  xterm, GTK, and Qt all implement their own
compose fallback.

`wpe_keysym_dead_compose` and `wpe_keysym_dead_step` (we_keymap.c) are
the static compose table covering acute, grave, diaeresis, tilde,
circumflex, and cedilla for all Latin-1 accented characters, and the
step that holds the dead key between its event and the base character
event; modifier keys do not drop it.  Both input method owners run the
step inside their lookup when they have no Compose context:
`e_x_im_lookup` (we_xim.c) on X11 and `wpe_wl_im_lookup` (we_wlim.c) on
native Wayland, where libxkbcommon's Compose table of the locale is used
first.  `tests/check-wayland-input-method.sh` keeps the Compose calls and
the reading of a key's text in we_wlim.c.

`e_codepoint_to_utf8` (we_edit.c) converts a Unicode codepoint to
1-4 UTF-8 bytes.  Used by the editor (e_ins_nchar with multi-byte
buffer), the debug console (e_d_pty_write_utf8), and dialog fields
(e_dialog_encode_char).

Dialog text fields (e_schreib_leiste in we_e_aus.c) were refactored
for UTF-8: `e_schr_nchar` decodes multi-byte sequences for rendering,
cursor movement uses `e_utf8_prev`/`e_utf8_next`, and backspace/delete
operate on whole codepoints.  Helper functions: `e_utf8_charlen`,
`e_utf8_decode_at`, `e_utf8_visual_width`.

## The PIC view lifecycle (and how to not double-free it)

Every window keeps an off-screen backing view, `f->pic`, a `PIC` whose
`buf` is a full-screen `SCREENCELL` array (~19 KB).  `e_open_view`
allocates it; `e_close_view` restores the saved background and frees it.

The repaint path re-creates these views: `e_rep_win_tree` /
`e_x_repaint_desk` -> `e_firstl` -> `e_ed_kst` -> `e_change_pic`, and
`e_change_pic` closes the *existing* `f->pic` (with `e_close_view`) before
opening a fresh one.  That design has one hard invariant:

> **Never free a window's view without immediately NULLing the pointer.**
> If you `free(f->pic)` but leave `f->pic` dangling, the next repaint hands
> the freed pointer to `e_change_pic` -> `e_close_view`, which either
> double-frees it ("free(): invalid pointer", SIGABRT) or reads the
> freed-and-reused struct (garbage coordinates -> out-of-bounds index ->
> SIGSEGV).

Always release a view through the one helper that cannot forget the NULL:

```c
void e_free_view(PIC **pp);   /* frees pp->buf and *pp, then sets *pp = NULL */
```

Used by every bulk view-release: `e_switch_window`, `e_ed_cascade`,
`e_ed_tile` (we_wind.c) and `e_x_repaint_desk` (we_xterm.c).  Four separate
sites grew the same `free(...->pic); /* forgot NULL */` bug over the years;
routing them all through `e_free_view` makes the whole class impossible by
construction.  Do not hand-write `free(cn->f[i]->pic)` -- call the helper.

## Debugging crashes and memory bugs

xwpe is interactive, so crashes usually surface during a soak test rather
than in the pyte suite.  Tools, cheapest first:

### coredumpctl (already enabled on most systemd distros)

`/proc/sys/kernel/core_pattern` pipes cores to `systemd-coredump`.  After
*any* crash:

```sh
coredumpctl info <PID>      # quick: prints the stack trace summary
coredumpctl gdb  <PID>      # full gdb on the core; then: bt full, frame N, p *pic
```

Rule: **do not rebuild between the crash and the analysis.**  The core's
addresses only resolve against the exact binary that crashed (build-id
match); a rebuilt `we` gives a garbage backtrace.  To keep a core for later:

```sh
coredumpctl dump <PID> --output /tmp/xwpe.core
gdb -q -batch -ex 'bt full' -ex 'frame 0' -ex 'info locals' we /tmp/xwpe.core
```

A real example: a `./xwpe` SIGSEGV resolved in seconds to
`e_close_view (we_wind.c:468)` with `pic->a = {1762978608, 32531}` --
obviously a freed-and-reused `PIC`, i.e. a use-after-free in the repaint
path (fixed via `e_free_view`, see above).

### gdb wrapper (native speed, auto-backtrace)

```sh
gdb -q -batch -ex run -ex 'bt full' -ex 'info registers' \
    --args ./xwpe docs/examples/debug_test.c
```

Use during the soak test when you can reproduce on demand; it prints the
backtrace the instant it crashes, no core needed.

### AddressSanitizer build (best for use-after-free / heap bugs)

ASan reports *both* the alloc/free site and the bad-access site at the
moment of the bug, before it degrades into a confusing garbage-coordinate
crash.  ~2x slowdown -- fine interactively.

```sh
tests/run-tests.sh --asan-build   # builds in .asan-build/, copies we-asan here
ln -sf we-asan xwpe-asan          # X11 mode (basename starting with 'x')
```

The build runs in `.asan-build/`, a copy of the sources configured with this
tree's own options, and only `we-asan` is written back, so `./we` stays the
normal binary and the tree keeps working while the sanitizer build runs.  The
script links `wpe-asan` (terminal mode) itself, and repeats are incremental.
Building by hand instead needs a copy of the tree: `make clean` plus a
sanitizer `make` in the working tree leave `./we` missing, or holding a
sanitizer build, for the minutes that takes.

The mode is chosen from argv[0] (we_unix.c): a basename starting with `x`
selects X11.  Run with leak detection off (X11/pango/glib leak at exit,
noise here) and the report sent to a file (the TUI clobbers stderr):

```sh
ASAN_OPTIONS="detect_leaks=0:log_path=/tmp/xwpe-asan:abort_on_error=1" \
    ./xwpe-asan docs/examples/debug_test.c
# on a heap bug, read /tmp/xwpe-asan.<pid>  (abort_on_error also leaves a
# core for coredumpctl)
```

The PIC use-after-free above would have printed
"freed by e_x_repaint_desk / used by e_close_view" directly.

### valgrind (deepest, slowest ~20-50x)

```sh
valgrind --leak-check=full --track-origins=yes ./xwpe file 2>vg.log
```

Catches invalid reads/writes even when they do not segfault, and finds
leaks.  The 24-year debugger memory leak was found this way, driven through
gdb sessions by a headless pyte harness (a clean Alt-X exit so valgrind
prints its report).  See the pyte tests in `tests/` and the leak-hunt
write-up for the driving technique.

#### Reading the report: what is actionable, what is noise

A leak sweep (1.6.3) ran a full debug session under valgrind for every
backend and both front-ends, driven headless through a pty (wpe) or xdotool
(xwpe) with a clean Alt-X exit:

| run | definitely + indirectly lost |
|-----|------------------------------|
| wpe + gdb / pdb / jdb | 0 bytes, 0 errors (after the brp/c_sw fixes) |
| xwpe (X11) + gdb      | per-operation clean; init-only remainder (below) |

Triage rules learned:
- **Per-operation / per-frame leaks are the real bugs.** A block lost once per
  window close, per debug step, or per repaint is what to chase.  The two
  found this way -- `s->brp` and `c_sw`, leaked at every window close -- are
  fixed in e_close_window.  The fluid-scrollbar chrome allocates a
  `cairo_region_t` every frame (e_chrome_visible_region) and the sweep
  confirmed it is balanced -- 0 region leaks.
- **One-time init leaks at exit are benign and usually NOT worth a freeze.**
  In X11, `cr_init_pango_font` (the Pango layout/font) and `WpeXtermInit` (X
  colour/key tables) are allocated once and never freed -- the OS reclaims
  them instantly.  The render backend even has `cr_cleanup` written but
  nothing calls it (X11's WpeDisplayEnd is WpeNullFunction).  Wiring a real
  X11 teardown belongs on 1.6.4, not a one-liner in the shared e_exit.
- **Most X11 "definitely lost" is library, not xwpe.** fontconfig, pangoft2,
  pango and Xlib keep global caches they never free at exit (~1.6 MB here).
  Universal to any Pango/X program; unfixable in xwpe.  Filter the stacks for
  `we_*` / `e_*` frames before believing a number.

Drivers used for the sweep live outside the repo (xwpe-dev/), not in tests/:
valgrind is too slow (~30x) for the default `run-tests.sh` net.

## Data files and `XWPE_LIB` (1.6.5)

xwpe loads several data files at runtime: `syntax_def` (highlighting rules),
the in-app help (`help.xwpe`, `help.key`) and the option file (`xwperc`).  The
search is in `e_lib_dir()` (we_unix.c):

    XWPE_LIB (if set and non-empty)   ->   else LIBRARY_DIR (configure prefix)

`LIBRARY_DIR` is baked in by `configure` to the install prefix.  `XWPE_LIB`
overrides it so an *uninstalled* build finds its data files:
`XWPE_LIB="$(pwd)" ./wpe foo.c`.  All the data-file call sites route through
`e_lib_dir()` -- the `WpeSyntaxGetSystem` macro (WeProg.h) and the
`e_mkfilename(e_lib_dir(), ...)` opens in we_edit.c / we_fl_fkt.c / we_opt.c.

Caveat: `syntax_def` keeps its name in the build tree, but the help files are
`help.xwpe_eng` / `help.key_eng` there and only get their final names on
`make install`; so `XWPE_LIB`=build-tree gives full highlighting but Help needs
an install (or renamed copies).  Personal override still wins for syntax:
`~/.xwpe/syntax_def` is tried before the system path (`WpeSyntaxGetPersonal`),
which is the classic "stale personal copy shadows the new rules" trap.

`contrib/xwpe-env` is a shell-aware helper (the `brew shellenv` idiom): it emits
`export` / `set -gx` for bash/zsh/fish and sets `XWPE_LIB`, plus `JAVA_HOME`
(Homebrew, macOS `java_home`, or `/usr/lib/jvm`), clangd's keg-only `PATH`, and
the Coursier app dir.  Invoke via `sh` so a lost +x bit never matters:
`eval "$(sh contrib/xwpe-env)"` (bash/zsh) or
`sh contrib/xwpe-env --shell fish | source` (fish).

## Portability: macOS and the BSDs (1.6.5)

The tree builds the terminal `wpe` on macOS/BSD, not just Linux.  The gotchas
that bit, all now handled:

- **openpty()'s header differs.**  `<pty.h>` is glibc-only; macOS/BSD use
  `<util.h>`, some BSDs `<libutil.h>`.  `configure` probes all three
  (`AC_CHECK_HEADERS`) and we_dap.c / we_prog.c / we_debug.c pick via
  `HAVE_*_H`.  The link is found by `AC_SEARCH_LIBS([openpty],[util])` -- libc
  on macOS, `-lutil` on Linux/BSD.
- **`WEXITSTATUS` needs an lvalue.**  macOS expands it to `*(int*)&(x)`, so
  `WEXITSTATUS(pclose(pp))` does not compile -- store the status first
  (we_prog.c).
- **Terminal mouse without X11/GPM.**  The `MOUSE` macro (model.h) gated
  `struct mouse` on X11 or GPM only; a `--without-x --without-gpm` build left it
  undefined while we_term.c's ncurses KEY_MOUSE path uses it.  `MOUSE` now also
  keys off `NCURSES` (ncurses has its own xterm mouse, independent of X11/GPM).
- **Run from the build dir.**  `make` creates the `wpe`/`xwpe`/`xwe` symlinks
  next to `we` (`all-local` in Makefile.am), since the mode is chosen by
  `argv[0]` basename; no `make install` needed to get `./wpe`.

macOS terminal note (not a build issue): Terminal.app sends Option as accented
characters, not a Meta/Esc prefix, so the whole `Alt-Q` layer looks dead --
enable "Use Option as Meta key", or use iTerm2/kitty (which also ship modern
terminfo).  Documented in README.

The X11 `xwpe` build runs on **macOS under XQuartz** too (Homebrew libX11 +
Xft/Cairo), with three X11-specific gotchas, all now handled in `WeXterm.c`:

- **WM_NAME dropped.**  `XmbSetWMProperties` silently omits WM_NAME/WM_ICON_NAME
  when the libX11 locale module is incomplete (the Homebrew build) -- window
  managers, `wmctrl` and `xdotool --name` then cannot find the window.  We now
  also set the legacy STRING props (`XStoreName`/`XSetIconName`) and the EWMH
  `_NET_WM_NAME`/`_NET_WM_ICON_NAME` (UTF8_STRING) directly.
- **altMask parser was off by one.**  The `xwpe*altMask: modN` X-resource read
  the digit at index 4 (`"mod1"[4]` is past the string), so `mod1`..`mod5` were
  ignored and Alt stayed on the built-in default.  Fixed to scan past `"mod"` +
  whitespace.  Matters on macOS, where XQuartz delivers Alt on a different mod
  than the Linux default, so the resource is how you point Alt at the right key.
- **Pango metrics vs the seed grid.**  `cr_init_pango_font()` overwrites
  `font_width/height` with Pango's real metrics; on macOS they differ enough
  from the seed values that a dialog opened before the first `ConfigureNotify`
  (the start-up File Manager) rendered squashed.  We refit `MAXSCOL`/`MAXSLNS`
  to the real font right after `wpe_render_cairo_init()`.  On Linux the seed and
  Pango metrics nearly coincide, so the bug never surfaced there.

The headless X11 GUI suite (`tests/x11/`) is portable to XQuartz: it picks the
window manager (`matchbox` on CI, `twm` from XQuartz -- with a minimal NoTitle /
RandomPlacement / NoGrabServer rc), the XWD decoder (ImageMagick 6 `convert`, or
IM7 `magick`+`xwdtopnm` since IM7 dropped the XWD delegate), pins the window to a
fixed geometry so coordinate scans match under either WM, finds the window by
WM_CLASS (the Homebrew `xdotool --name` regex is broken), and probes
`otool`/`ldd` for the libvterm linkage.  66/66 pass on both XQuartz and matchbox.

## Platform differences have one owner

Three parts. `configure.ac` sets the feature macros (`AC_USE_SYSTEM_EXTENSIONS`
writes them into `config.h`, which the build force-includes before every file)
and probes each system fact once, as `WPE_HAS_<NAME>` (always 0 or 1) with a
line in the summary that says what a "no" turns off. `we_platform.h` turns the
facts into the vocabulary the sources use: the header that declares `openpty`,
the time fields of `struct stat` (`WPE_STAT_MTIM`), the longest path the system
takes (`WPE_PLATFORM_PATH_MAX`), `wpe_platform_die_with_parent`. `tests/procinfo.py`
is the Python side (`build_has`, `parent_death_signal`), reading the same
`config.h`.

No file outside `we_platform.h` names an operating system, includes a header
that exists on only some systems, sets a feature macro, or tests a fact with
`#ifdef`; `tests/check-platform.sh` checks the first three. To add a fact:
probe it in `configure.ac` with `WPE_FACT`, add its `xwpe_say_*` summary line,
read it as `#if WPE_HAS_X`, and write in the `#else` what the user loses. A
test that needs a facility some system lacks compiles everywhere and prints
`SKIP: <row>: needs <fact>`.

Find runs one engine on every system: PCRE2 (`libpcre2-8`, 10.42 or later, a
hard dependency with no fallback path), reached only through
`we_rowfind.c`, with the dialect translator `we_rowfind_dialect.c` between
the typed text and the engine. `configure.ac` asks `pkg-config` for the
library and measures by running it whether the JIT is there; the summary says
`Find engine: PCRE2 <version>, JIT yes|no`. There is no fact to probe about
what `\b`, `\w` or `.` mean: the translator spells every construct whose
reading moved between PCRE2 versions, so the answer is the same on every
system, in every locale, with or without the JIT. A text that would run for
minutes is stopped by the owner's own step and memory budget (the same count
under the JIT and under the interpreter) and Find says a sentence.
`tests/test_rowfind.c` and `tests/test_rowfind_dialect.c` take the library's
flags from the same `PCRE2_CFLAGS` and `PCRE2_LIBS` that `configure` measured
for the editor (`Makefile.am` names them for each test program; no script
checks that). The static rules of `tests/check-one-owner.sh` and of
`tests/check-platform.sh` fail the build when code outside the owner calls
the library or the C library's `regcomp`, when the options of a compile are
not the pinned ones, and when the JIT stack could grow.

The engine never sees a byte that is not UTF-8: the search owner stands a code
point of its own in for every glyph the screen shows as no character
(`standin_of_glyph`), so there is no second engine and no locale switch. A
byte that is no UTF-8 is one character to Find, its own and not its Latin-1
letter, on every system. The stand-ins are U+10FE80 to U+10FEFF for the bytes
0x80 to 0xFF and U+10FE7F for every sequence of the right shape that is no
scalar (so a Find text that holds an overlong form finds a surrogate, by
design); a file that holds those code points itself reads as the byte they
stand for. The engine's text and its column tables are kept for the last row
and compared with a `memcmp`, so a backward search over a long row pays for
the window of each step.

The check scripts read an object's symbols through one file, `tests/objsyms.sh`
(the old name `tests/nm-undefined.sh` is a one-line shim to it):
`nm_undefined_names`, `nm_defined_names`, `symbol_source_name` (`__error`,
`__errno` and `__errno_location` are all `errno_location`; NetBSD's
`__fstat50` is `fstat`) and `section_kind`. No check script calls `nm` with an
option beyond `-g` or `-u`, or parses `nm` lines itself: `nm --defined-only`
does not exist on OpenBSD. `tests/check-platform.sh` row 3 holds a fixture of
every format seen (GNU, FreeBSD, OpenBSD, NetBSD, llvm, Mach-O).

Note: under `_GNU_SOURCE`, glibc 2.38 and later bind `strtol`, `sscanf` and
friends to the C23 versions, which read `0b...` as binary for base 0 or 2 and
add `%b`. A base-0 `strtol` or a `%i` scan on user text would take that
spelling; none does today.

A system whose path limit is lower than the editor's buffers (1024 on macOS
and the BSDs, 4096 here) answers ENAMETOOLONG from `realpath` and `lstat`;
the start plan treats that as "longer than the system allows", never as a
missing tail (`startplan_system_refused_path`). `test_startplan` simulates
that system with the linker's `--wrap`.

## Starting programs: one owner (`we_child.c`)

Every program the editor starts (a build, the Run program, a debugger, a
language server, an assistant tool) is started, watched and ended by
`we_child.c`: one `fork`, one `exec`, in `wpe_child_exec`. The owner also
decides which descriptors the program keeps. Without that, a program inherits
everything the editor has without close-on-exec: what a desktop launcher or a
CI runner left open when it started the editor, and what the editor's libraries
and the assistant's and debug adapter's connections opened later.

Who decides which descriptors a child keeps: one list, one step, after the
`dup2`s. `wpe_child_keep_list` names, from the spec's io kind, the descriptors
above 2 the child keeps (today only the program's side of a debugger's pty).
`wpe_child_close_others` then closes every other descriptor above 2, after
`wpe_child_io` set 0, 1 and 2 and before the exec. `close_range` does it where
the system has it, `closefrom` where it has only that (never on glibc, whose
`closefrom` lists `/proc`), and a loop up to the hard descriptor limit (at most
65536) otherwise, which is macOS. A caller never names a descriptor by number;
a kind that needs one adds a line to the keep list. Between `fork` and `exec`
the step calls nothing that is unsafe in a child of a threaded process (the
graphical build runs Pango's font thread): the limit is read before the fork.

What a child may call between `fork` and `exec`: only what
`tests/child-exec-safe.allow` names, that is system calls, the signal calls,
`memcpy` and `execvp` (which takes no lock and allocates nothing: measured on
glibc, a stack buffer on musl and the BSDs; a libc whose `execvp` allocates
brings the PATH search back into the parent), and the compiler's and the
libc's own symbols (`__errno_location`, `__stack_chk_fail`, marked RUNTIME).
The parent prepares every byte (the command line a build echoes, every
sentence the child may have to say with the text of each reason; for an errno
with no prepared text the child composes `error <digits>` with plain stores)
and every descriptor. The child carries them, writes
each sentence itself from those bytes, and reports a start that failed as two
integers on a pipe; the editor reads that pipe when the child's end is
delivered and traces it (`child report <program> <stage> <errno>`, with
`XWPE_UI_TRACE` set). The child also takes no handler of the editor's: the
parent blocks every signal around the fork, and the child's first step sets
every signal that has a handler to its default. The graphical build runs
Pango's font thread, so this is a present requirement, not discipline: a lock
that thread held at the fork stays held in the child, and a child that waits on
it never runs its program. `tests/check-child-exec.sh` reads every symbol
reachable from `wpe_child_exec`, the helpers it calls included. A line of the
allow file is marked optional only for a safe call whose spelling depends on
how the compiler inlines (`memcpy`, and the checked twins of `memcpy` and `open`); every
other line is checked for staleness, except one whose fact is false in this
build (a `close_range` line on a system without it), which is exempt and
printed. `tests/test_child_exec.py` and its X11 and Wayland twins
run a failed start and show the font thread in each backend.

`tests/test_childfds.c` is built twice, once with the system's calls and once
with `WPE_CHILD_CLOSE_LOOP_ONLY`, so Linux proves the loop; the loop build
prints what the step cost, which is how a macOS run measures it.
`tests/check-child-fds.sh` fails on a second exec site, on a start that can
skip the step, and on a `close_range` or `closefrom` outside the one function.
The editor's own habit of keeping a start-up file open is a separate row
(`tests/test_child_fds.py`): a file read once is closed once.

## The Wayland surface: one owner of its size (`we_wlframe.c`)

The compositor closes an editor whose frame does not fit the configure it
answers: weston requires a maximized buffer to be the configured size and a
fullscreen one to be no larger, and a window that nothing acknowledged never
appears. `we_wlframe.c` is the only code that allocates the wl_shm buffer,
acknowledges a configure, attaches, damages and commits the editor's surface,
and owns the queue the surface's events arrive on. The listeners in
`we_wayland.c` only record (`wpe_wlframe_note_toplevel`, `wpe_wlframe_note_configure`).

States: UNBOUND (no configure yet), PENDING (a configure waits), FITTED (the
buffer fits, not shown), APPLIED (shown). The invariant: a buffer is committed
only if it fits the configure it answers, and the acknowledgement and the first
conforming commit are one step (`wpe_wlframe_present` in state FITTED), taken at
a top-level point, never inside a listener.

Why a private queue: the editor polls the pointer from inside a repaint
(`fk_w_mouse`), and that read of the connection used to deliver a configure in
the middle of a relayout. The `xdg_surface` and `xdg_toplevel` events now wait on
the frame owner's own `wl_event_queue`, and only `wpe_wlframe_apply` (the top of
the key loop, the bring-up) and `wpe_wlframe_serve` (the editor waiting for a
command run in a window of its own) dispatch it. `xdg_wm_base` ping and pong stay
on the default queue. The pump reads the connection through
`wpe_wlsock_read` (we_wlsock.c: prepare, poll, look, one `read_events`), never through
libwayland's dispatch loop: that loop polls again until an event for the default
queue arrives, so a configure that comes alone would leave the editor blocked in
it, with the window unanswered and the end request unserved. A present that still finds a configure waiting is withheld
and counted (`withheld` in the trace); a count above 0 is a bug, except after a wait
(File > Shell) that left a size change pending, whose closing repaint is withheld and
shown again by the next apply. `serve` answers a
configure that leaves the buffer's size alone (a focus change) at once and leaves
a size change for the key loop, as X11 notes a `ConfigureNotify` and lays out at
its loop top.

What size is committed, `wpe_wlframe_fit_size`: MAXIMIZED and FULLSCREEN get the
bound exactly, with a black strip past the last cell (X11's `BlackPixel`
remainder); RESIZING is snapped to whole cells, never above the bound; a window
with no state is snapped, at least 30x6 cells (X11's `PResizeInc` and `PMinSize`,
announced here with `xdg_toplevel.set_min_size`); a 0x0 configure or none at all
means the editor's own size. A buffer that is replaced without the grid changing
is drawn again before it is shown.

Evidence: `XWPE_WL_FRAME_TRACE=/path` appends one line per configure, apply, ack,
commit and refusal. `WAYLAND_DEBUG=1` on the editor gives libwayland's own wire
log, which `tests/wayland/test_surface_bound.py` parses for the protocol's
invariants. `tests/test_wlframe.c` runs the state machine with the compositor
replaced by a recorder. `tests/check-wayland-frame.sh` fails when another file
commits, acknowledges, sizes the buffer or owns the queue, or when a configure
listener does more than record; the cursor's own surface, which has no xdg role,
is the one line of `tests/wayland-frame.allow`.

### The lost display: one owner of the connection's end

The compositor (or the X server) can go away under a running editor: it
crashes, the session ends, or a protocol error closes the connection. The
editor then ends as it does on SIGHUP, so the user keeps the work.

- `e_display_lost(what, why)` (`we_unix.c`) is one more reason for the end
  request that SIGTERM and SIGHUP already use. It copies the two texts, sets
  `wpe_end_signal = WPE_END_DISPLAY_LOST`, wakes the fd loop and returns, so a
  display library may call it from inside its error handler. `wpe_end_on_wake`
  then runs `e_exit_session(1)` (every window with unsaved changes goes to its
  `.ESV` file), prints `xwpe: connection to <what> lost: <why>` and the
  `File ... saved!` lines, and exits with code 1 (Xlib's own code). The end
  runs at the editor's next wait, never in the middle of a paint or inside
  Xlib. When the editor is not up yet, or cannot wait, the line is printed and
  the editor exits at once. A second call while an end is under way only
  keeps that end going.
- Wayland: `wl_conn_dispatch`, `wl_conn_roundtrip` and `wl_conn_flush`
  (`wpe_wl_conn_flush`, which the frame owner's commit also calls) in
  `we_wayland.c` are the only code that does libwayland I/O. A failure there
  goes to `wl_conn_lost`, which reads the reason from libwayland (the
  protocol error's interface and code, else `strerror`) and sets
  `WpeWl.lost`. After that every function of the section returns at once (the
  blocking dispatch still waits in `e_fd_key_wait`, so the end request is
  served and nothing spins), present commits nothing, and `clip_pipe_drain`
  stops on `POLLHUP`. Before the backend is published a failure keeps the old
  way out (fall back to X11).
- X11: `XSetIOErrorHandler(e_x_io_error)` in `WpeXInit` (`WeXterm.c`) calls
  `e_x_conn_lost`, the one owner of the connection after the server is gone.
  It marks `WpeXInfo.lost` and calls `e_display_lost`. With libX11 1.7 or
  later, `XSetIOErrorExitHandler` (found by configure) installs an exit
  handler that returns, so the process lives on to save. What keeps the later
  calls off the broken connection is the owner's flag, not a property of that
  libX11: dropping requests once the I/O error handler has returned is what
  one version does, and on a stack that keeps sending them the first call that
  reaches libXrender ends the editor with SIGSEGV, so the save never runs.
  Every call that can put a request on the wire or wait for a reply therefore
  asks `e_x_conn_usable(what)` first, returns the "nothing happened" value its
  caller already handles (no key, no button, no event, no present), and names
  what it refused in `$XWPE_UI_TRACE`, one line a call. The loops that paint a
  cell, a window or a rectangle at a time, and the stages of a back buffer
  remake, ask the silent `e_x_conn_step_usable()` once a step instead, because
  Xlib runs the handler inside whichever call flushed or waited for a reply
  and that call then goes on; a trace line a cell would cost more than the
  paint. The step is asked a cell and not a row: one request into libXrender
  on a display that is gone is the crash, so a row left to finish after the
  loss is a row of them. The one call inside which Xlib found the loss cannot
  be guarded by anyone, only its next step.
  The two waits that read events are the places that find out, so they are
  exempt call by call and not as whole functions: `e_x_wait_for_event` (the
  one X11 wait, used by the key reader, a drag and a held button) flushes
  first, looks at the queue, and sleeps in the shared loop only when nothing
  that wakes the caller is queued, or until the display is lost. The flush
  comes first because libX11's flush reads the socket into Xlib's own queue:
  a key that arrived between a look and the flush would sit there while the
  editor slept on an empty socket. No other X11 code may reach the fd wait
  (`tests/check-x11-lost-owner.sh` names it). `e_x_getch`'s loop may hold two
  `XPending` and one `XNextEvent`, each of them after the test
  that ends the wait, and nothing else. Once lost, `e_x_getch` asks
  `e_x_wait_if_lost`, which serves the editor's own `e_fd_key_wait` and
  touches no Xlib call (`wl_conn_dispatch` is the model), so nothing of its
  dispatch switch runs after the loss, and the drag ends.
  The other thing a dead display must not do is report a held button: the
  editor polls the pointer in loops that wait for a release (a click on the
  menu bar, the text or a scrollbar track), and a release never comes. The
  X11 pointer owners (`e_x_poll_buttons`, `fk_x_mouse`) ask the guard and
  report no button once the connection is gone, and check the result of
  `XQueryPointer`, so a failed query cannot leave stale data; `fk_w_mouse`
  does the same on Wayland once `WpeWl.lost`. That is the fix of the spin at
  full speed; the hold's wait reporting the loss is only defence for the
  drag. Without the exit handler the handler must not return, so it runs the
  end itself (`e_display_lost_exit`, which also runs an end a signal asked for
  and ends the children of an end already running): the one platform-forced
  divergence. `e_x_display_end` refuses the teardown once the connection is
  gone and leaves the resources to the process exit, since Xlib forbids calls
  from inside its handler and `XCloseDisplay` on a broken connection is
  undefined. The Wayland end does run its teardown.
- `tests/check-x11-lost-owner.sh` holds the X11 half of the invariant: a
  function of `we_xterm.c`, `WeXterm.c`, `we_xbackbuf.c`, `we_render_cairo.c`
  or `we_render_glyphs.h` that holds a call which can reach the server is an
  owner, is guarded as its first `if`, or is a counted line of
  `tests/x11-lost-owner.allow` (`startup`, `local`, `dead` or `below`, the
  last verified against every caller). A call through the renderer's table
  (`WpeRender.draw_rect` and its fellows) counts as one at the caller, not
  where the address was taken, and so does a call of a helper that reaches the
  server: the guard has to be the first thing that can send, and its `return`
  has to return. The owners are exempt call by call and position by position,
  so a new X call in `e_x_getch` is an offence and so is an exempt one moved
  before the test that ends the wait. Every undefined `X*`, `Xft*`,
  `cairo_*` or `pango_cairo_*` symbol of the four objects must be a call the
  source scan saw, so a macro cannot hide one. The canaries that prove the
  scanner sees each of these run at the start of every run, not only under
  `--selftest`. Rows:
  `tests/x11/test_display_lost.py`, which loses the server inside a scrollbar
  drag and asserts the four refusals of the drag's end, the key reader's
  entry, its pointer poll and the teardown in trace order,
  `tests/test_xbackbuf.c`, which loses it in the middle of a remake, and
  `tests/test_xcells.c`, which counts the requests of a refresh on both routes
  and loses the server at one cell of a row.
- `tests/check-wayland-frame.sh` rules 4 and 5 hold the rest: libwayland's
  dispatch, roundtrip and flush only in the `wl_conn_*` functions,
  `XSetIOErrorHandler` once, `e_display_lost` defined and declared once and
  called from `wl_conn_lost` and `e_x_conn_lost` only (counted lines of
  `tests/wayland-frame.allow`). Rows: `tests/wayland/test_display_lost.py` and
  `tests/x11/test_display_lost.py`, each on a display of its own that the row
  ends, with rows that lose the display at a debugger stop (also while the
  debugger is slow to quit), during a scrollbar drag and with a button held on
  the menu bar, the text and a scrollbar track. The path of
  `e_display_lost_exit` is only run by a libX11 without the exit handler. The
  X11 rows pass in a build made without `HAVE_XSETIOERROREXITHANDLER`, but no
  row tells whether its last step (ending the children of an end already
  running) ran, so that half is checked by hand (see `WAYLAND-TESTING.txt`).

## File Manager geometry (1.6.5)

The File Manager box used to be hardcoded (`f->a=(11,2)`, `f->e=+55,+20`) --
fixed and pinned near the top-left.  `e_fm_centered_geometry()` (we_fl_unix.c)
now sizes it to ~3/4 of the screen, clamps to a sane min (~56x21) / max (78x30),
and centres it.  Nothing else changed: every inner widget already derives from
the window box, because `NUM_COLS_ON_SCREEN` / `NUM_LINES_ON_SCREEN` (edit.h)
are defined window-relative (`f->e.x - f->a.x`, `f->e.y - f->a.y`), so the
dir-tree and file-list boxes, the field widths and the button hints all scale
off `f->a`/`f->e` for free.
