#!/bin/sh
# check-one-owner.sh -- the editor has one owner of input and of waiting.
#
# The keyboard, the display connection and every child descriptor are read
# only by the main loop (we_fdloop.c) or by a callback it invoked.  A second
# reader is how a key typed while the debugger answers ended up in the wrong
# place, and how a silent child hung the editor.  This script fails the
# build when code outside the owners calls the functions that wait or read
# on their own.
#
#   check-one-owner.sh [--strict] [--allow FILE] [--srcdir DIR] [--nm NM]
#                      [--list] [OBJECT...]
#
# Two parts:
#   1. The symbol scan: `nm -u` of every object of the editor (the compiler
#      produced the list, so a macro or a wrapper cannot hide a call).
#   2. The source scan, for what a symbol cannot show: a descriptor number
#      (fd 0) and a key read through the display's function-pointer table.
#
# Default mode lets the offenders named in the allow file stand, each with
# its number of call sites: the number may only fall, and a line that no
# longer matches anything is an error, so the file shrinks as the offenders
# go and a new one fails at once.  --strict ignores the file (except lines
# whose pass is "keep": a permanent exception, with its reason) and is the
# goal.  --list prints what was found, as allow-file lines to start from.
#
# Environment (set by `make check`): NM, ONE_OWNER_OBJECTS, srcdir.
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no usable nm.

STRICT=0
ALLOW=
LIST=0
SRCDIR=${srcdir:-.}
NMTOOL=${NM:-nm}
OBJECTS=
HERE=$(dirname "$0")
BAD=1
SKIP=77
. "$HERE/objsyms.sh"

while [ $# -gt 0 ]; do
  case $1 in
    --strict) STRICT=1 ;;
    --allow) shift; ALLOW=$1 ;;
    --srcdir) shift; SRCDIR=$1 ;;
    --nm) shift; NMTOOL=$1 ;;
    --list) LIST=1 ;;
    *) OBJECTS="$OBJECTS $1" ;;
  esac
  shift
done
WAIT_OBJECTS=
if [ -z "$OBJECTS" ]; then
  OBJECTS=$ONE_OWNER_OBJECTS
  # The sync layers (we_dap_sync.c, we_lsp_sync.c, we_bsp_sync.c) are not in
  # the editor: the tests link them, one object per test program.  Make names
  # them CHILD_WAIT_OBJECTS, and they are read with the editor's rules.
  WAIT_OBJECTS=$CHILD_WAIT_OBJECTS
fi
[ -n "$ALLOW" ] || ALLOW=$HERE/one-owner.allow

if [ "$NMTOOL" = ":" ] || ! command -v "$NMTOOL" >/dev/null 2>&1; then
  echo "check-one-owner: SKIP, no nm ($NMTOOL)"
  exit $SKIP
fi

# What this build contains (tests/build-config.sh asks the binary once): an
# object of a feature the build does not have is not built, which is not the
# same as a scan that cannot see it.  Sourcing prints the build's line.
[ $LIST -eq 1 ] && WPE_BUILD_QUIET=1
. "$HERE/build-config.sh"

. "$(dirname "$0")/workdir.sh"
work_dir one-owner $BAD
. "$HERE/strip-cache.sh"

# Who may import what.  "symbol-regex  objects allowed to import it".
# Kept as one table so the rule and the exceptions read together.
cat > "$WORK/rules" <<'EOF'
poll|ppoll|select|pselect|epoll_wait|epoll_pwait|kevent|kqueue|kqueue1|nanosleep|usleep|sleep we_fdloop.o
getch|wgetch|get_wch|wget_wch|ungetch we_term.o
XNextEvent|XPeekEvent|XWindowEvent|XMaskEvent|XIfEvent|XCheckMaskEvent|XCheckTypedEvent|XCheckTypedWindowEvent|XPutBackEvent we_xterm.o
XPending|XEventsQueued|XCheckWindowEvent|XCheckIfEvent|XFlush we_xterm.o WeXterm.o
wl_display_dispatch|wl_display_roundtrip|wl_display_dispatch_pending we_wayland.o
wl_display_dispatch_queue|wl_display_dispatch_queue_pending|wl_display_roundtrip_queue we_wayland.o we_wlframe.o
wl_display_prepare_read_queue|wl_display_prepare_read|wl_display_read_events|wl_display_cancel_read|wl_display_get_fd we_wlsock.o
fork|vfork|forkpty|openpty|posix_spawn|posix_spawnp|popen|pclose|system|execv|execvp|execve|execl|execlp|execle|setsid|setpgid|setpgrp|waitpid|wait|wait3|wait4|pidfd_open|killpg|kill we_child.o
close_range|closefrom we_child.o
WpeXInfo we_xterm.o WeXterm.o we_render_cairo.o we_xbackbuf.o
XCopyArea|XCreatePixmap|XFreePixmap we_xbackbuf.o
e_add_undo we_buffer.o we_edit.o
wpe_child_start we_child.o we_startplan.o we_contain.o
wpe_child_capture|wpe_child_probe|wpe_child_run_to_file|wpe_child_capture_plan|wpe_child_probe_plan|wpe_child_run_to_file_plan we_child.o we_startplan.o
regcomp|regexec|regfree|regerror
wpe_rowfind_row we_block.o we_fl_unix.o
wpe_rowfind_row_back we_block.o
setlocale we_unix.o
e_strstr|e_ustrstr|e_rstrstr|e_urstrstr
towlower|towupper|towctrans|towlower_l|towupper_l|towctrans_l
refresh|wrefresh|doupdate|endwin|resizeterm|def_prog_mode|reset_prog_mode|reset_shell_mode we_term.o
tcsetattr|tcgetattr we_term.o we_child.o
e_mouse_tracking_enable|e_mouse_tracking_disable we_term.o
wpe_http_open|wpe_http_request|wpe_http_wait we_ai_http_sync.o
wpe_symbols_open|wpe_symbols_jump|wpe_symbols_close we_cmdpal.o
wpe_symbols_scan we_symwin.o
wpe_symbols_scan_buffer|wpe_symbols_row|wpe_symbols_rows_free we_progn.o
EOF

# Who has the terminal has one owner, the terminal session of we_term.c: the
# editor's screen is written through curses only in e_t_flush, and the
# terminal's settings (the line discipline, the alternate screen, the mouse and
# keyboard modes) are changed only by its transitions, so nothing writes to a
# terminal the editor has handed to a program or given back.  The three rules
# above name the calls: curses' screen and mode calls, the terminal's
# attributes (the child's pty in we_child.c and the debugger's own pty, an
# allow line, are not the user's terminal), and the mouse modes, which only the
# terminal's mode switch and the Run loop's pause write.  The source rules
# below count the rest: refresh and tputs outside the two writers, and the
# terminal reset that used to end the editor.

# A program the editor starts for the user comes from a start plan
# (we_startplan.c), which shows and asks about what a folder decided: only
# the plan's owner starts a child, and the short commands' calls are its
# too once they take plans.  The sites not converted yet are counted lines
# of the allow file, each with the pass that converts it.

# The symbols of the front file have one owner (we_symbols.c): only it asks
# the language server for a file's outline (the e_lsp_file_symbols_ calls),
# and only the palette (we_cmdpal.c) opens, takes from, jumps through and
# closes a list.  A second importer is a second owner of the request and of
# the list's life.  No allow line exists for either rule.  The scan of a
# buffer has one owner too (we_symwin.c): the palette's list and Show
# Definition's search (we_progn.c) both read a text through
# wpe_symbols_scan_buffer and its row reader, and only we_symwin.c calls
# the scan itself, so the two cannot disagree on what a file defines.

# The display's connection has one owner: the X11 backend.  Any other name
# that starts like an Xlib, Xft or Xrm call, a cairo-xlib call or one of the
# backend's own functions is a symbol only that backend may import; what
# shared code needs from the display it asks the display table for
# (edit.h), which every display fills.  "name-prefix-regex  objects allowed
# to import it".  An exact rule above wins for a name it already lists.
cat > "$WORK/prefixrules" <<'EOF'
X[A-Za-z] we_xterm.o WeXterm.o we_render_cairo.o we_xbackbuf.o we_xim.o
cairo_xlib_ we_render_cairo.o
e_x_ we_xterm.o WeXterm.o we_render_cairo.o we_xbackbuf.o we_xim.o
e_lsp_file_symbols_ we_symbols.o
wpe_symbols_(open|count|at|names|cut|unlisted|jump|close) we_cmdpal.o
pcre2_ we_rowfind.o
EOF

# The source scan: "word-regex  source files allowed to contain it".
# fd 0 and the display's key getters belong to the displays; the loop's own
# wait helper belongs to the code that waits on a display or the mouse.  The
# key taken without waiting (e_u_key_take) is also the screen owner's, through
# its key hook in we_edit.c.
# Bytes for a child go through wpe_fd_write (we_fdloop.c): a plain write(
# is allowed only where it writes no child's input -- the signal handlers'
# wake pipes and the crash log, which must stay async-signal-safe (we_unix.c,
# we_child.c), and OSC 52 to the terminal (we_clip.c).  fdopen( on a child's
# descriptor would be the way round that rule with stdio, so it is allowed
# nowhere.  `write` and `fdopen` are call forms: counted where the source
# calls them, so lsp_write_all( or fwrite( is not one.
# wpe_fd_wait_serving is the wait of a command that has the editor's
# terminal or window until it ends; e_shell_run is its one entry, so every
# place that hands the user's terminal or window to a command is a counted
# line of the allow file, with its reason.
cat > "$WORK/srcrules" <<'EOF'
read(0
STDIN_FILENO we_term.c
fileno(stdin) we_term.c
e_u_key_take we_term.c we_xterm.c we_wayland.c we_unix.c we_edit.c
e_u_handed_key we_term.c we_unix.c we_edit.c
e_u_take_resize we_xterm.c we_wayland.c we_unix.c we_edit.c
e_kbhit we_term.c we_xterm.c we_wayland.c
e_t_kbhit we_term.c
e_x_kbhit we_xterm.c
e_w_kbhit we_wayland.c
wpe_fd_wait_for we_xterm.c we_wayland.c we_gpm.c we_fdloop.c
wpe_fd_end_wait we_fdloop.c
wpe_fd_wait_serving we_fdloop.c
wpe_ai_wait_run we_ai_wait.c
e_shell_run
SYS_pidfd_open
write we_fdloop.c we_unix.c we_child.c we_clip.c
fdopen
KEY_F we_keymap.c
XK_ we_keymap.c
XKB_KEY_ we_keymap.c
e_getch we_paint.c
wpe_modal_active we_paint.c
g_lsp_modal_depth we_paint.c
g_lsp_ui_suspended we_paint.c
wpe_chrome_suppress we_paint.c
wpe_paint_idle we_paint.c
wpe_paint_in_callback we_paint.c
wpe_paint_modal_depth we_paint.c we_layout.c we_term.c we_xterm.c we_wayland.c we_render_cairo.c we_chrome.c we_testdump.c
e_u_refresh we_unix.c we_edit.c we_term.c we_xterm.c we_wayland.c we_xbackbuf.c we_testdump.c
e_x_ we_xterm.c WeXterm.c we_render_cairo.c we_xbackbuf.c we_xim.c
mxlines_write we_buffer.c
bf_alloc we_buffer.c
pos_field we_buffer.c
pos_prefix we_buffer.c
pos_whole we_buffer.c
pos_address we_buffer.c
term_raw_read
display_key_literal
term_output
ris_literal
mouse_mode_call we_term.c
e_switch_screen we_main.c we_term.c
e_undo_sw
e_redo_sw
lsp_units_field we_lsp_pos.c
e_lsp_units_make we_lsp_pos.c
lsp_char_key we_lsp_pos.c
PCRE2_NOTEOL we_rowfind.c
ROWFIND_WORD_CHAR we_rowfind.c
isalnum we_fl_fkt.c we_progn.c we_synrow.c we_errpat.c
uselocale
newlocale
WPE_ROWFIND_STANDIN_BASE we_rowfind.c
WPE_ROWFIND_STANDIN_BAD_GLYPH we_rowfind.c
wpe_rowfind_fold we_rowfind.c
PCRE2_CASELESS
PCRE2_MATCH_UNSET_BACKREF
pcre2_dfa_match
pcre2_maketables
pcre2_set_character_tables
REG_ICASE
EOF

# The language server's columns have one owner (we_lsp_pos.c): the units a
# server counts a line in (UTF-16 code units unless it agreed to UTF-8) are
# made, read and written only there, and every other file holds them as the
# opaque e_lsp_units, so an int cannot be handed where units are meant, and
# units cannot be used as a byte column.  Three rules close the gaps the
# compiler leaves: the field of the type (lsp_units_field), its one
# constructor (e_lsp_units_make, a call form), and the JSON key itself
# (lsp_char_key: the string "character" outside we_lsp_pos.c is a position
# read into an int, which the type alone cannot see; it is counted on the
# source with comments blanked and strings kept).  The rules have no allow
# line, so no allow-file entry can go stale for them; an allow line added
# later needs the stale check of the allow file like any other.

# The text a window shows has one owner (we_buffer.c): every line the editor
# adds or removes goes through its splice, which keeps the window's undo,
# modified mark, block marks, breakpoint rows and colours in step.  The
# symbol rule above names the one undo recorder the editor's char kinds
# still call; the old line primitives and undo functions are in the
# deleted-symbol list further down.  The source rules name a direct write of
# a buffer's line count (mxlines_write), a direct allocation of its line
# table (bf_alloc), and the global covers of the old undo (e_undo_sw,
# e_redo_sw): a cover is the owner's, per buffer (e_buffer_cover_begin), so
# the global one is allowed nowhere.  A new helper that adds lines some other
# way writes mxlines or reallocates bf, and is seen here.  This section is
# strict in every mode: no line of the allow file may stand for it unless
# it is a permanent exception with its reason.

# Where the cursor and the marks stand has one owner as well (we_buffer.c):
# a position is a row and a byte column, and every write of one goes through
# the owner's calls (e_buffer_cursor_set, e_buffer_mark_set, ...), which end
# in the rule that a position is the first byte of a glyph or a row's end.
# Four source rules name the writes: a field of a position assigned or
# stepped (pos_field), stepped with a prefix operator (pos_prefix), a whole
# position assigned (pos_whole), and the address of one handed out
# (pos_address), so a helper that writes through a pointer cannot hide.
# The regexes are in pos_rule_re, spelled with brackets because awk -v eats
# backslashes; a self-test runs them over a fixture before the scan.  Until
# the last writer is converted the offenders are counted lines of the allow
# file; the count may only fall.

# Who may draw has one decision (we_paint.c, wpe_paint_show): a site does not
# ask whether the screen is free and then draw.  Three counted names say how
# many sites still do.  wpe_paint_idle( outside we_paint.c is a site that
# draws or goes on with work that draws behind its own test; the allow file
# counts each file's and the number may only fall.  wpe_paint_in_callback( and
# wpe_paint_modal_depth( outside the owner, the displays, the layout and the
# test dump have no allowed site: a private test of "a box is up" is back.
# The one flush (wpe_paint_flush, which e_refresh() expands to) is the only
# caller of the display's refresh outside the displays and the hook that
# gives the owner its desk (e_u_refresh is counted for the same reason).
#
# The screen has one owner (we_paint.c): a box, a menu or a prefix that
# reads keys says so to it, and content from outside the user's keys is
# drawn only when it says the editor is idle.  A key loop of its own is an
# e_getch( call (a call form: the macro reads through the display's table);
# a second flag of "a box is up" is one of the old names.  Callbacks need no
# rule of their own: the loop (we_fdloop.c) runs every descriptor's and every
# timer's callback between the two hooks the owner sets, so whoever
# registers one, it is bracketed; the canary below sees the owner stop
# setting them.

# The key table owns the names a platform gives its keys: curses' KEY_F(n)
# (a call form), X's XK_* and xkbcommon's XKB_KEY_* (prefix forms: every
# name that starts so).  A display that spells one of them is decoding a key
# on its own, which is how the three displays came to disagree.  What stays
# in a display is a counted line of the allow file with its reason.

# normalise: the name as the source spells it.  One leading "_" (Mach-O),
# a "$..." suffix (macOS versioned names) and "@..." (versioned ELF).  The
# fortified "__poll_chk" form is folded to "poll" by nm_undefined_names in
# tests/objsyms.sh, and a libc-private spelling (NetBSD's __nanosleep50 for
# nanosleep) by its objsyms_source_name, so a rule and a keep line find the
# call on every system.  Reads imports on stdin, prints names.
normalise() {
  nm_undefined_names | awk "$OBJSYMS_AWK_LIB"'
    {
      n = $0
      sub(/@.*/, "", n)
      sub(/\$.*/, "", n)
      print n
      s = objsyms_source_name(n)
      if (s != n) print s
      if (n ~ /^_/) { m = n; sub(/^_/, "", m); print m }
    }'
}

# blank C comments and string literals, so a word in prose is not a call.
strip_c() {
  strip_cached 2 "$1"
}

# count the places a word is used: symbol-regex, stripped source.
count_uses() {
  awk -v re="(^|[^A-Za-z0-9_])($1)[ \t]*[(]" '
    { s = $0; while (match(s, re)) { n++; s = substr(s, RSTART + RLENGTH) } }
    END { print n + 0 }' "$2"
}
# count the places a whole regex matches: regex, stripped source.
count_uses_re() {
  awk -v re="$1" '
    { s = $0; while (match(s, re)) { n++; s = substr(s, RSTART + RLENGTH) } }
    END { print n + 0 }' "$2"
}
count_words() {
  awk -v re="(^|[^A-Za-z0-9_])($1)([^A-Za-z0-9_]|$)" '
    { s = $0; while (match(s, re)) { n++; s = substr(s, RSTART + RLENGTH - 1) } }
    END { print n + 0 }' "$2"
}

# count the places a name is assigned (not compared): name, stripped source.
count_assign() {
  awk -v re="(^|[^A-Za-z0-9_])($1)[ \t]*=[^=]" '
    { s = $0; while (match(s, re)) { n++; s = substr(s, RSTART + RLENGTH) } }
    END { print n + 0 }' "$2"
}

# The regex of one position rule, in the bracket spelling awk -v keeps
# whole: the only backslash is \t inside [ \t], which -v turns into a tab on
# purpose.  POS_IDENT is an identifier that does not end in "fb" (a colour
# table handle, whose "fa" field is a colour and no position).  The cursor
# is written as b, or as a path that ends in ->b, ->bz, ...
POS_IDENT='([A-Za-z0-9_]|[A-Za-z0-9_]*([A-Za-eg-z0-9_][A-Za-z0-9_]|f[A-Zac-z0-9_]))'
POS_NAMES="pos_field pos_prefix pos_whole pos_address"
pos_rule_re() {
  case $1 in
    pos_field) printf '%s\n' '(->|[.])(b|mark_begin|mark_end|ks|fa|fe|pt[[][^]]*[]])[.](x|y)[ \t]*[)]?[ \t]*([+][+]|--|[+]=|-=|=[^=])' ;;
    pos_prefix) printf '%s\n' '([+][+]|--)[ \t]*[(]?[A-Za-z0-9_>.-]*(->|[.])(b|mark_begin|mark_end|ks|fa|fe|pt[[][^]]*[]])[.](x|y)' ;;
    pos_whole) printf '%s\n' "(->|[.])(mark_begin|mark_end|ks)[ \\t]*=[^=]|(^|[^A-Za-z0-9_])([A-Za-z0-9_>.-]*(->|[.]))?$POS_IDENT(->|[.])(fa|fe)[ \\t]*=[^=]|->pt[[][^]]*[]][ \\t]*=[^=]|(^|[^A-Za-z0-9_])(b|[A-Za-z0-9_>.-]*->b[a-z]?)->b[ \\t]*=[^=]" ;;
    pos_address) printf '%s\n' "&[A-Za-z0-9_>.-]*(->|[.])(mark_begin|mark_end|ks)([^A-Za-z0-9_.[]|\$)|&([A-Za-z0-9_>.-]*(->|[.]))?$POS_IDENT(->|[.])(fa|fe)([^A-Za-z0-9_.[]|\$)|&(b|[A-Za-z0-9_>.-]*->b[a-z]?)->b([^A-Za-z0-9_.[]|\$)|&[A-Za-z0-9_>.-]*->pt[[]" ;;
  esac
}

# The field of the language server's units, in the bracket spelling awk -v
# keeps whole: a read or write of it through . or ->.
lsp_units_rule_re() {
  printf '%s\n' '(->|[.])units_on_wire([^A-Za-z0-9_]|$)'
}

# The terminal's keyboard has one reader.  In we_term.c a byte or curses key
# code comes off the keyboard in e_t_next_byte and nowhere else, and nothing
# is pushed back to curses: the decoder, the mouse poll and the Hit-CR wait
# all take their tokens through it, so no reader takes the bytes of a keyboard
# protocol's report apart or leaves its end behind as text.  The scan reads
# comment-stripped source and tracks the function a line is in (a definition
# is a line that starts in column 1 and has a "(").
TERM_READ_OWNERS="e_t_next_byte"
# A read(2) of fd 0 by number, wherever it is: the terminal's bytes taken
# around its reader.
READ_STDIN_RE='(^|[^A-Za-z0-9_])read[ \t]*[(][ \t]*0[ \t]*,'
count_raw_reads() {
  awk -v owners=" $TERM_READ_OWNERS " '
    /^[A-Za-z_]/ && /[(]/ { fn = $0; sub(/[ \t]*[(].*/, "", fn); sub(/.*[ \t*]/, "", fn) }
    {
      s = $0
      while (match(s, /(^|[^A-Za-z0-9_])(fk_getch|getch|wgetch|mvgetch|ungetch|get_wch|wget_wch)[ \t]*[(]/)) {
        if (index(owners, " " fn " ") == 0) n++
        s = substr(s, RSTART + RLENGTH)
      }
    }
    END { print n + 0 }' "$1"
}

# The terminal's output has three writers in we_term.c: e_t_flush puts the
# editor's screen on the terminal (curses' refresh, wrefresh or doupdate,
# stdio's flush without curses), e_t_putp sends a terminfo string (tputs or
# putp) and e_t_raw_string sends one around a letter that is written past
# curses, because terminals differ in its width (the cursor's place, the wrap
# of a row).  All refuse while the terminal is handed over or given back, so a
# call of curses' refresh or of tputs anywhere else in the file is a write the
# gate does not see: the screen entered again after it was left.  Counted on
# comment-stripped source with the same tracking of the function a line is in
# as the reader rule; e_putp, fk_putp and term_refresh are the callers of the
# writers, not writers.
TERM_OUTPUT_OWNERS="e_t_flush e_t_putp e_t_raw_string"
# The mouse modes are written by e_mouse_tracking_enable and _disable, and
# those are called only by the terminal session (we_term.c).  The symbol rule
# sees a call from another object; a call inside we_mouse.c, which defines
# them, is no undefined symbol, so the source rule counts the calls: an
# indented line that names one (a definition starts in column 1).
count_mouse_mode_calls() {
  awk '
    /^[A-Za-z_#]/ { next }
    {
      s = $0
      while (match(s, /(^|[^A-Za-z0-9_])e_mouse_tracking_(enable|disable)[ \t]*[(]/)) {
        n++
        s = substr(s, RSTART + RLENGTH)
      }
    }
    END { print n + 0 }' "$1"
}
# The full terminal reset (ESC c) that ended the editor, spelled in octal or in
# hex, in the bracket spelling awk -v keeps whole (four backslashes in the
# shell become the two of the regex).  The editor gives the terminal back
# string by string; a reset would wipe the shell's own screen and, on a
# graphical display, is a write to a terminal the editor never owned.
RIS_LITERAL_RE='\\\\033c|\\\\x1[bB]c'
count_term_output() {
  awk -v owners=" $TERM_OUTPUT_OWNERS " '
    /^[A-Za-z_]/ && /[(]/ { fn = $0; sub(/[ \t]*[(].*/, "", fn); sub(/.*[ \t*]/, "", fn) }
    {
      s = $0
      while (match(s, /(^|[^A-Za-z0-9_])(refresh|wrefresh|doupdate|tputs|putp)[ \t]*[(]/)) {
        if (index(owners, " " fn " ") == 0) n++
        s = substr(s, RSTART + RLENGTH)
      }
    }
    END { print n + 0 }' "$1"
}

# A display decodes no key by spelling it: an escape-sequence literal (ESC [
# or ESC O, in octal or hex), or a case label of a Ctrl or Alt key code, in
# we_term.c, we_xterm.c, we_wayland.c or WeXterm.c, is a key read on the
# display's own, which is how the displays came to disagree.  What the
# display writes to the terminal is not read, and is a counted line of the
# allow file with its reason.  The source is read with comments blanked and
# strings kept; the pattern is for grep, which keeps the backslashes whole.
DISPLAY_KEY_LITERAL='\\033[[O]|\\x1[bB][[O]|case[[:space:]]+(Ctrl|Alt)[A-Za-z0-9]*[[:space:]]*:'
strip_comments() {
  strip_cached 1 "$1"
}
count_display_literals() {
  grep -Eo "$DISPLAY_KEY_LITERAL" "$1" | wc -l | tr -d ' '
}

# the names of the function pointers a header declares with extern, one per
# line: "extern int (*name)(...);".
declared_slots() {
  awk '
    /^[ \t]*extern[ \t]/ {
      s = $0
      while (match(s, /\(\*[A-Za-z_0-9]+\)[ \t]*\(/)) {
        n = substr(s, RSTART + 2, RLENGTH - 2)
        sub(/\).*/, "", n)
        print n
        s = substr(s, RSTART + RLENGTH)
      }
    }' "$1"
}

# a call of the import, as the source writes it: a function of the getch
# family is mostly used through ncurses macros and the editor's fk_getch.
call_pattern() {
  case $1 in
    getch|wgetch) echo "(fk_|mv|mvw)?w?getch" ;;
    get_wch|wget_wch) echo "(mv|mvw)?w?get_wch" ;;
    *) echo "$1" ;;
  esac
}

: > "$WORK/imports"     # object symbol   (every import of a ruled name)
: > "$WORK/found"       # object symbol count   (the offenders)
: > "$WORK/problems"
mkdir "$WORK/stripped"

problem() { echo "$*" >> "$WORK/problems"; }

# What a build without a feature could not check, named: "skip canary" lines
# for the scans, and one word per line for everything not built here.
: > "$WORK/skips"
: > "$WORK/notbuilt"

# named_object OBJECT WHAT -- the path of the object a scan is about to read,
# among the objects of this run.  An object of a feature this build lacks is
# a named skip (WHAT is what was not checked); an object every build has, or
# one of a feature this build has, that is missing from the list is a problem:
# the object list is wrong and the scan is blind.  Returns 1 after saying
# which, so the caller moves on.
named_object() {
  res=$(wpe_object_of "$1" "$OBJECTS")
  case $res in
    unknown)
      problem "object list has no $1 (the scan is blind)"
      return 1 ;;
    "not-built "*)
      echo "skip canary: $1 $2: $(wpe_not_built_reason "${res#not-built }")" >> "$WORK/skips"
      echo "${res#not-built }" >> "$WORK/notbuilt"
      return 1 ;;
  esac
  echo "$res"
}

# --- the self-test of the position rules: a rule that matches nothing is
# indistinguishable from a clean source, so each one is run over a fixture
# first.  "+" lines must match the four rules exactly once in all, "-"
# lines (code that looks like a position write and is not) none, and every
# rule must match at least one "+" line.
cat > "$WORK/posfixture" <<'EOF'
+ b->b.x = 1;
+ f->b->b.y++;
+ (b->b.x)--;
+ mf->b->b.x += 2;
+ --wf->b->b.y;
+ s->mark_begin = p;
+ s->mark_end.x += n;
+ s->fa.y--;
+ sch->ks.y = 0;
+ s->pt[3] = q;
+ b->b = at;
+ op->bz->b = e;
+ f(&sch->mark_begin);
+ g(&b->b);
+ h(&f->s->fe);
+ k(&s->pt[n]);
+ sch->fa = e_set_pnt(0, 0);
+ s->pt[0].x = 1;
+ s->pt[n].y += 2;
+ ++s->pt[1].x;
- if (b->b.x == 1)
- x = s->pt[2].x;
- if (s->pt[0].y == 1)
- x = s->mark_begin.x;
- f->b = MALLOC(n);
- c->b = 4;
- ep->b = NULL;
- d->b = b;
- c = &fb->fa;
- y = fb->fa.fb;
- p = &b->bf[0];
- sscanf(v, "%d", &c->b);
- g(&seg.b);
- c = &f->fb->fa;
- fb->fa = e_s_x_clr(15,5);
- u_fb->fa = e_n_t_clr(A_REVERSE);
- if (b->b.x != len)
- e_set_pnt(b->b.x, b->b.y)
- x = b->b.x - 1;
EOF
: > "$WORK/posmatched"
while IFS= read -r fixline; do
  fixkind=${fixline%% *}
  fixtext=${fixline#* }
  printf '%s\n' "$fixtext" > "$WORK/posline"
  fixsum=0
  for fixrule in $POS_NAMES; do
    fixn=$(count_uses_re "$(pos_rule_re "$fixrule")" "$WORK/posline")
    [ "$fixn" -gt 0 ] && [ "$fixkind" = "+" ] && echo "$fixrule" >> "$WORK/posmatched"
    fixsum=$((fixsum + fixn))
  done
  if [ "$fixkind" = "+" ] && [ "$fixsum" -ne 1 ]; then
    problem "canary: the position rules match \"$fixtext\" $fixsum times, not once (a rule is blind or double)"
  elif [ "$fixkind" = "-" ] && [ "$fixsum" -ne 0 ]; then
    problem "canary: the position rules match \"$fixtext\" $fixsum times, and it is no position write (a rule is too wide)"
  fi
done < "$WORK/posfixture"
for fixrule in $POS_NAMES; do
  grep -qx "$fixrule" "$WORK/posmatched" ||
    problem "canary: position rule $fixrule matches nothing in its fixture (the rule is blind)"
done

# --- the self-test of the units rule: each line is "<matches> <text>", the
# number of times the rule must match the text.  The first column counts the
# whole line, so a line with two reads counts two.  The rule must match at
# least one positive line, or it is blind.
cat > "$WORK/unitsfixture" <<'EOF'
1 u.units_on_wire = 3;
1 p->units_on_wire
1 return u.units_on_wire;
2 if (a.units_on_wire == b.units_on_wire)
0 units_on_wire_count = 0;
0 x.units = 1;
0 wire->units
EOF
unitsmatched=0
while IFS= read -r fixline; do
  fixwant=${fixline%% *}
  fixtext=${fixline#* }
  printf '%s\n' "$fixtext" > "$WORK/unitsline"
  fixn=$(count_uses_re "$(lsp_units_rule_re)" "$WORK/unitsline")
  [ "$fixn" -eq "$fixwant" ] ||
    problem "canary: the units rule matches \"$fixtext\" $fixn times, not $fixwant (the rule is blind or too wide)"
  [ "$fixn" -gt 0 ] && unitsmatched=1
done < "$WORK/unitsfixture"
[ $unitsmatched -eq 1 ] ||
  problem "canary: the units rule matches nothing in its fixture (the rule is blind)"

# --- the self-test of the keyboard rules: the same blindness check.  The
# fixture has two raw reads outside the owners (one of them a call of ungetch)
# and, among the lines that only look like one, an owner's read, a name that
# ends in getch, and a comment.  The display-literal fixture has four hits and
# three lines that are not.
cat > "$WORK/readerfixture.c" <<'EOF'
static int e_t_next_byte(int w)
{
 c = getch();
 return(c);
}
int e_other(void)
{
 c = fk_getch();
 ungetch(c);
 x = e_t_getch();
 /* getch( in a comment */
}
EOF
strip_c "$WORK/readerfixture.c" > "$WORK/readerfixture.stripped"
[ "$(count_raw_reads "$WORK/readerfixture.stripped")" -eq 2 ] ||
  problem "canary: the reader rule counts $(count_raw_reads "$WORK/readerfixture.stripped") raw reads in its fixture, not 2 (the rule is blind or too wide)"
# The output fixture has two writes outside the owners (a refresh and a tputs)
# and, among the lines that only look like one, the owners' own calls, the
# callers of the two writers, a name that ends in refresh and a comment.
cat > "$WORK/outputfixture.c" <<'EOF'
static int e_t_flush(void)
{
 return(refresh());
}
static int e_t_putp(const char *s)
{
 tputs(s, 1, f);
 return(1);
}
int e_other(void)
{
 refresh();
 tputs(x, 1, f);
 e_putp(y);
 term_refresh();
 e_t_refresh();
 /* doupdate( in a comment */
}
EOF
strip_c "$WORK/outputfixture.c" > "$WORK/outputfixture.stripped"
[ "$(count_term_output "$WORK/outputfixture.stripped")" -eq 2 ] ||
  problem "canary: the output rule counts $(count_term_output "$WORK/outputfixture.stripped") writes in its fixture, not 2 (the rule is blind or too wide)"
cat > "$WORK/mousemodefixture.c" <<'EOF'
void e_mouse_tracking_enable(void)
{
 e_mouse_tracking_enable();
 e_t_mouse_tracking_enable();
 /* e_mouse_tracking_disable( in a comment */
 if (x) e_mouse_tracking_disable();
}
EOF
strip_c "$WORK/mousemodefixture.c" > "$WORK/mousemodefixture.stripped"
[ "$(count_mouse_mode_calls "$WORK/mousemodefixture.stripped")" -eq 2 ] ||
  problem "canary: the mouse-mode rule counts $(count_mouse_mode_calls "$WORK/mousemodefixture.stripped") calls in its fixture, not 2 (the rule is blind or too wide)"
cat > "$WORK/risfixture.c" <<'EOF'
 fputs("\033c", stderr);
 write(1, "\x1bc", 2);
 puts("\033[2J");
 /* "\033c" in a comment */
 x = "\033cat";
EOF
strip_comments "$WORK/risfixture.c" > "$WORK/risfixture.stripped"
[ "$(count_uses_re "$RIS_LITERAL_RE" "$WORK/risfixture.stripped")" -eq 3 ] ||
  problem "canary: the reset rule counts $(count_uses_re "$RIS_LITERAL_RE" "$WORK/risfixture.stripped") literals in its fixture, not 3 (the rule is blind or too wide)"
cat > "$WORK/stdinfixture.c" <<'EOF'
 ret = read(0, &c, 1);
 (void)read( 0 , &c, 1);
 n = read(fd, &c, 1);
 n = pread(0, &c, 1, 0);
EOF
[ "$(count_uses_re "$READ_STDIN_RE" "$WORK/stdinfixture.c")" -eq 2 ] ||
  problem "canary: the read(0 rule counts $(count_uses_re "$READ_STDIN_RE" "$WORK/stdinfixture.c") reads of fd 0 in its fixture, not 2 (the rule is blind or too wide)"
cat > "$WORK/literalfixture.c" <<'EOF'
 puts("\033[2J");
 x = "\033OP";
 switch (c) { case CtrlK: break; }
 switch (c) { case AltX : break; }
 c = e_t_getch();
 /* "\033[" in a comment */
 y = Alt1 + CtrlA;
EOF
strip_comments "$WORK/literalfixture.c" > "$WORK/literalfixture.stripped"
[ "$(count_display_literals "$WORK/literalfixture.stripped")" -eq 4 ] ||
  problem "canary: the display-literal rule counts $(count_display_literals "$WORK/literalfixture.stripped") hits in its fixture, not 4 (the rule is blind or too wide)"

mkdir "$WORK/commented"
commented_source() {
  src=$SRCDIR/$1
  out=$WORK/commented/$1
  [ -f "$src" ] || return 1
  [ -f "$out" ] || strip_comments "$src" > "$out"
  echo "$out"
}

stripped_source() {
  src=$SRCDIR/${1%.o}.c
  out=$WORK/stripped/${1%.o}.c
  [ -f "$src" ] || return 1
  [ -f "$out" ] || strip_c "$src" > "$out"
  echo "$out"
}

# sync_layer_name OBJECT - the name the rules and the allow file know an
# object by.  A test links a source under its own name (automake names the
# object test_dap-we_dap_sync.o), so the prefix of the program is dropped:
# the sync layer's rules are those of we_dap_sync.o, whichever test it is in.
sync_layer_name() {
  name=$(basename "$1")
  case $name in
    test_*-we_*) echo "we_${name#*-we_}" ;;
    *) echo "$name" ;;
  esac
}

# apply_symbol_rules BASE SYMS FOUND IMPORTS - read the undefined names in the
# file SYMS as those of the object BASE: every name a rule lists is noted in
# IMPORTS, and one the object is not allowed to import is a line of FOUND with
# its number of call sites.  The scan of every object and the planted
# offenders of the self-test below go through this one function.
apply_symbol_rules() {
  base=$1
  syms=$2
  found_out=$3
  imports_out=$4
  while read -r re allowed; do
    for sym in $(printf '%s\n' "$re" | tr '|' ' '); do
      grep -qx "$sym" "$syms" || continue
      echo "$base $sym" >> "$imports_out"
      case " $allowed " in *" $base "*) continue ;; esac
      pat=$(call_pattern "$sym")
      count=1
      if file=$(stripped_source "$base"); then
        case $sym in
          WpeXInfo) count=$(count_words "$pat" "$file") ;;   # data: uses, not calls
          *) count=$(count_uses "$pat" "$file") ;;
        esac
        [ "$count" -gt 0 ] || count=1   # reached through a macro: at least one
      fi
      echo "$base $sym $count" >> "$found_out"
    done
  done < "$WORK/rules"
  # the names a prefix rule covers, but not those an exact rule listed
  while read -r prefix allowed; do
    for sym in $(grep -E "^($prefix)" "$syms"); do
      grep -qx "$base $sym" "$imports_out" && continue
      echo "$base $sym" >> "$imports_out"
      case " $allowed " in *" $base "*) continue ;; esac
      count=1
      if file=$(stripped_source "$base"); then
        count=$(count_uses "$sym" "$file")
        [ "$count" -gt 0 ] || count=1   # a function pointer's value, not a call
      fi
      echo "$base $sym $count" >> "$found_out"
    done
  done < "$WORK/prefixrules"
}

# The planted offenders of the search owner's symbol rules: an object that is
# not the owner importing a PCRE2 name, the C library's regex, or the case
# mapping is named; the owner importing PCRE2 is not, and importing regcomp
# is.  The rule tables above are read as they are, so a table that lost the
# lines fails here and not only when a real object offends.
cat > "$WORK/planted.syms" <<'EOF'
pcre2_compile_8
regcomp
towlower
EOF
: > "$WORK/planted.found"
: > "$WORK/planted.imports"
apply_symbol_rules we_planted.o "$WORK/planted.syms" "$WORK/planted.found" "$WORK/planted.imports"
apply_symbol_rules we_rowfind.o "$WORK/planted.syms" "$WORK/planted.found" "$WORK/planted.imports"
[ "$(sort "$WORK/planted.found" | tr '\n' ';')" = "we_planted.o pcre2_compile_8 1;we_planted.o regcomp 1;we_planted.o towlower 1;we_rowfind.o regcomp 1;we_rowfind.o towlower 1;" ] ||
  problem "canary: the owner's symbol rules name $(sort "$WORK/planted.found" | tr '\n' ';') for the planted objects (pcre2_ only in we_rowfind.o, no regcomp and no towlower anywhere)"

# --- 1. the symbol scan
: > "$WORK/waits"       # sync layer objects whose imports were read and that wait on the loop
for obj in $OBJECTS $WAIT_OBJECTS; do
  base=$(sync_layer_name "$obj")
  if [ ! -f "$obj" ]; then
    problem "missing object $obj: build the editor first"
    continue
  fi
  "$NMTOOL" -u "$obj" 2>/dev/null | normalise | sort -u > "$WORK/syms"
  if grep -qxE "wpe_fd_wait_for|wpe_fd_poll" "$WORK/syms"; then
    echo "$base" >> "$WORK/waits"
  fi
  apply_symbol_rules "$base" "$WORK/syms" "$WORK/found" "$WORK/imports"
done

# --- the canary: a scanner that sees nothing must fail, not pass
# The sync layers wait through the loop's calls, so an object of each that was
# read shows wpe_fd_wait_for or wpe_fd_poll among its imports; one that does
# not was never read (CHILD_WAIT_OBJECTS empty, wrong names, or the layer
# stopped waiting on the loop).  Only when the objects came from make.
if [ -n "$WAIT_OBJECTS" ] || { [ -n "$ONE_OWNER_OBJECTS" ] && [ "$OBJECTS" = "$ONE_OWNER_OBJECTS" ]; }; then
  # Every top level we_*_sync.c is a layer, except the file that waits for
  # something else (an HTTP socket): a new layer left out of
  # CHILD_WAIT_OBJECTS is named here and by check-child-wait.sh.
  for src in "$SRCDIR"/we_*_sync.c; do
    [ -f "$src" ] || continue
    layer=$(basename "$src" .c).o
    [ "$layer" = we_ai_http_sync.o ] && continue
    grep -qx "$layer" "$WORK/waits" ||
      problem "canary: no object of $layer was read for a wait (CHILD_WAIT_OBJECTS, or the layer no longer waits on the loop)"
  done
fi
grep -qx "we_fdloop.o poll" "$WORK/imports" ||
  problem "canary: poll not seen in we_fdloop.o (LTO objects, wrong nm, or an empty object list)"
grep -qx "we_term.o wgetch" "$WORK/imports" ||
  problem "canary: wgetch not seen in we_term.o (LTO objects, wrong nm, or an empty object list)"
grep -qx "we_term.o endwin" "$WORK/imports" ||
  problem "canary: endwin not seen in we_term.o (the terminal-session scan is blind)"
grep -qx "we_term.o tcsetattr" "$WORK/imports" ||
  problem "canary: tcsetattr not seen in we_term.o (the terminal-session scan is blind)"
grep -qx "we_child.o fork" "$WORK/imports" ||
  problem "canary: fork not seen in we_child.o (LTO objects, wrong nm, or an empty object list)"
grep -qx "we_child.o waitpid" "$WORK/imports" ||
  problem "canary: waitpid not seen in we_child.o (LTO objects, wrong nm, or an empty object list)"
if named_object WeXterm.o XOpenDisplay >/dev/null; then
  grep -qx "WeXterm.o XOpenDisplay" "$WORK/imports" ||
    problem "canary: XOpenDisplay not seen in WeXterm.o (the prefix scan of the X11 connection is blind)"
fi

# Every child talker must send through the loop's writer: one that does not
# import wpe_fd_write is talking to its child some other way.  And it must
# close its child's input through wpe_fd_close, which forgets the queue:
# a plain close() leaves queued bytes for whatever next gets that number.
for talker in we_debug.o we_lsp.o we_dap.o we_bsp.o; do
  obj=$(named_object $talker "wpe_fd_write") || continue
  "$NMTOOL" -u "$obj" 2>/dev/null | normalise > "$WORK/talker"
  grep -qx wpe_fd_write "$WORK/talker" ||
    problem "canary: $talker does not import wpe_fd_write (a child is written some other way)"
  grep -qx wpe_fd_close "$WORK/talker" ||
    problem "canary: $talker does not import wpe_fd_close (a child's input is closed with its bytes still queued)"
done
# Every display decodes its keys through the one table: a display that does
# not import wpe_key_code has gone back to a ladder of its own, which the
# name scan below would not see while it spells no new name.
for display in we_term.o we_xterm.o we_wayland.o; do
  obj=$(named_object $display wpe_key_code) || continue
  "$NMTOOL" -u "$obj" 2>/dev/null | normalise > "$WORK/display"
  grep -qx wpe_key_code "$WORK/display" ||
    problem "canary: $display does not import wpe_key_code (keys are decoded some other way)"
done
# The screen's owner: the key loop shows what waited behind a box through
# it, and the dialog engines tell it they own the screen.  An object that
# stops importing these has gone back to a flag or a replay of its own.
canary_import() {
  obj=$(named_object "$1" "$2") || return 0
  "$NMTOOL" -u "$obj" 2>/dev/null | normalise | grep -qx "$2" ||
    problem "canary: $1 does not import $2 ($3)"
}
canary_import we_paint.o wpe_loop_hooks_set "the loop's callbacks are not bracketed by the owner"
# Which key was pressed has one owner (we_keymap.c): the terminal's decoder
# (we_keydec.c) reads an escape sequence's tail, the keyboard protocols'
# reports among them, through its decode, and X11 and Wayland turn a chord
# into a code through its character table.
canary_import we_keydec.o wpe_key_decode_csi_with "the terminal reads a key report some other way"
canary_import we_xterm.o wpe_key_code_char "X11 decides a Ctrl or Alt chord some other way"
canary_import we_wayland.o wpe_key_code_char "Wayland decides a Ctrl or Alt chord some other way"
# A box that moved onto the layout owner (we_layout.c) opens through
# wpe_box_open, which tells the screen's owner for it.
for engine in we_ai_ui.o we_debug.o we_menue.o we_opt.o we_wind.o; do
  canary_import $engine wpe_box_open "a box owns the screen without opening through the layout owner"
done
# The menu bar, the prefixes, the move/size loop and every box (dialogs and
# their text fields, dropdowns, error boxes, pickers, the colour menu, the
# assistant's boxes and its changeset review) read their keys through the
# owner's bracket; the Run loop and a short command's Esc take a key
# through the owner's one key peek, which every display answers alike.
for loop in we_menue.o we_wind.o we_opt.o we_unix.o we_ai_ui.o; do
  canary_import $loop wpe_paint_modal_getch "a key loop reads its keys around the owner"
done
# A tip any key closes gives a paste to the text under it.
canary_import we_debug.o wpe_paint_tip_getch "a tip reads its key around the owner"
# A field and a list that finds names take a paste's keys too.
for loop in we_e_aus.o we_fl_fkt.o we_cmdpal.o; do
  canary_import $loop wpe_paint_field_getch "a key loop reads its keys around the owner"
done
# The prefix keys' letter (Alt-Q, the debug prefix, Ctrl-T) is read through
# the owner's letter read, which throws a resize notice away instead of
# taking it for the letter; the prefix of we_edit.c is its caller there.
canary_import we_edit.o wpe_paint_letter_getch "a prefix key reads its letter around the owner"
# A question of the assistant (the changeset review among them) reads its answer
# through the assistant's net, wpe_ai_question_key, which reads through the
# owner's question reader (it drops what was typed before the question was shown)
# and ignores what a user who was typing could answer.  The review imports the
# net and not the owner's reader; the net is the one assistant object that
# imports the owner's reader.  The canary names a file that reads around the net.
canary_import we_ai_ws.o wpe_ai_question_key "a question reads its answer around the net"
canary_import we_ai_ui.o wpe_paint_ask_key "the net does not read through the owner"
# Gone for good: the second flags, idle tests and replays the screen's owner
# replaced, and the old key test each display answered its own way.  An
# object that exports one again has brought back a flag or a replay of its
# own beside the owner.  (A replay body the owner runs may keep its name as
# a file's own static function: it is not exported.)
DELETED_SYMBOLS="e_build_ui_idle e_lsp_ui_safe ai_editor_idle
  e_lsp_modal_enter e_lsp_modal_leave e_lsp_modal_sync_chrome
  wpe_ai_deliver_held_reply e_build_deliver_held e_d_start_deliver_held
  e_d_run_deliver_held_stop e_u_kbhit"
defined_names() {
  "$NMTOOL" -g "$1" 2>/dev/null | nm_defined_names
}
for obj in $OBJECTS; do
  [ -f "$obj" ] || continue
  defined_names "$obj" > "$WORK/defined"
  for sym in $DELETED_SYMBOLS; do
    grep -qx "$sym" "$WORK/defined" &&
      problem "deleted symbol: $(basename "$obj") defines $sym again (the screen has one owner, we_paint.c)"
  done
done
# The canary of that rule: a scanner that lists no definitions sees nothing.
if obj=$(named_object we_paint.o wpe_paint_modal_getch); then
  defined_names "$obj" | grep -qx wpe_paint_modal_getch ||
    problem "canary: wpe_paint_modal_getch not seen defined in we_paint.o (the deleted-symbol scan is blind)"
fi
# K3, the key loop's turn.  Work that reads keys starts from the user's own key
# or from the key loop's turn, which the owner runs in wpe_paint_turn.  Two
# functions call it, once each: the top of e_eingabe (we_edit.c) and the menu
# bar's service of the empty desk (we_menue.c).  The File Manager's and the
# lists' own loops are served inside their key read by the owner, not by a
# call.  The three displays ask the owner's wait mark whether the loop must go
# round (wpe_paint_wait_notice) and none of them reads the desk's top count
# itself (e_window_top_count), which is how the rule was written three times.
# Until the owner defines wpe_paint_turn the older rule stands: the key loop
# shows what waited behind a box through wpe_paint_replay_if_idle.
TURN_SYMBOL=wpe_paint_turn
TURN_CALLERS="we_edit.o we_menue.o"
# FILE:FUNCTION, one call each (the header says why).
TURN_CALL_SITES="we_edit.c:e_eingabe we_menue.c:WpeMainmenuServeDesk"
NOTICE_SYMBOL=wpe_paint_wait_notice
TOP_COUNT_SYMBOL=e_window_top_count
DISPLAY_OBJECTS="we_term.o we_xterm.o we_wayland.o"
# importers_of SYMBOL -- the names of the objects of this run that import it.
importers_of() {
  for obj in $OBJECTS; do
    [ -f "$obj" ] || continue
    if "$NMTOOL" -u "$obj" 2>/dev/null | normalise | grep -qx "$1"; then
      basename "$obj"
    fi
  done
}
# turn_owner_defined -- the screen's owner defines the turn.
turn_owner_defined() {
  obj=$(named_object we_paint.o "$TURN_SYMBOL") || return 1
  defined_names "$obj" | grep -qx "$TURN_SYMBOL"
}
# check_turn_callers -- no object but the key loop imports the turn.  The loop
# over every object is the negative half: a scan that lists nobody sees
# nothing, so a known import is looked for first (it runs on every build).
check_turn_callers() {
  for who in $(importers_of "$TURN_SYMBOL"); do
    case " $TURN_CALLERS " in
      *" $who "*) ;;
      *) problem "turn: $who imports $TURN_SYMBOL (only $TURN_CALLERS may run a key loop's turn)" ;;
    esac
  done
  for caller in $TURN_CALLERS; do
    canary_import "$caller" "$TURN_SYMBOL" "a key loop does not run the turn some other way"
  done
}
# turn_calls_by_function FILE -- "FUNCTION COUNT" for each function of FILE
# that calls the turn, comments and literals blanked.
turn_calls_by_function() {
  strip_c "$1" | awk -v sym="$TURN_SYMBOL" '
    /^[A-Za-z_][A-Za-z0-9_ \t\*]*[ \t\*]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/ && $0 !~ /;[ \t]*$/ {
      head = $0; sub(/\(.*/, "", head); sub(/[ \t]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/); fn = parts[k]
    }
    {
      rest = $0
      while ((i = index(rest, sym "(")) > 0) {
        before = substr(rest, i - 1, 1)
        if (i == 1 || before !~ /[A-Za-z0-9_]/) count[fn]++
        rest = substr(rest, i + length(sym) + 1)
      }
    }
    END { for (f in count) print f, count[f] }'
}
# check_turn_call_sites -- one call of the turn in each of the functions named
# in TURN_CALL_SITES and none anywhere else outside the owner.  The named
# functions are also the canary: a scan that sees no call in them is blind.
check_turn_call_sites() {
  for src in "$SRCDIR"/we_*.c; do
    base=${src##*/}
    [ "$base" = we_paint.c ] && continue
    turn_calls_by_function "$src" > "$WORK/turncalls.$base"
    while read -r fn count; do
      case " $TURN_CALL_SITES " in
        *" $base:$fn "*) [ "$count" = 1 ] ||
          problem "turn: $base $fn calls $TURN_SYMBOL $count times (once)" ;;
        *) problem "turn: $base $fn calls $TURN_SYMBOL (only $TURN_CALL_SITES may)" ;;
      esac
    done < "$WORK/turncalls.$base"
  done
  for site in $TURN_CALL_SITES; do
    base=${site%%:*}
    fn=${site#*:}
    grep -q "^$fn 1\$" "$WORK/turncalls.$base" 2>/dev/null ||
      problem "turn: $base $fn does not call $TURN_SYMBOL once (the key loop must run the turn)"
  done
}
# check_display_notice -- every display takes the wait mark from the owner and
# none compares the desk's top count on its own.
check_display_notice() {
  for display in $DISPLAY_OBJECTS; do
    canary_import "$display" "$NOTICE_SYMBOL" "a display decides some other way that the loop goes round"
    importers_of "$TOP_COUNT_SYMBOL" | grep -qx "$display" &&
      problem "turn: $display imports $TOP_COUNT_SYMBOL (the wait notice is the owner's, not a display's own comparison)"
  done
}
if named_object we_menue.o wpe_paint_modal_getch >/dev/null; then
  importers_of wpe_paint_modal_getch | grep -qx we_menue.o ||
    problem "canary: the import scan does not see we_menue.o import wpe_paint_modal_getch (the turn-caller scan is blind)"
fi
if named_object we_ai_ws.o wpe_ai_question_key >/dev/null; then
  importers_of wpe_paint_ask_key | grep -qx we_ai_ws.o &&
    problem "net: we_ai_ws.o imports wpe_paint_ask_key (a question reads its answer around the net)"
fi
if turn_owner_defined; then
  check_turn_callers
  check_turn_call_sites
  check_display_notice
else
  canary_import we_edit.o wpe_paint_replay_if_idle "what came behind a box is shown some other way"
fi
# The one flush: the owner defines it, e_refresh() expands to it, and the
# three counted names above are seen by a scanner that is not blind.
if obj=$(named_object we_paint.o wpe_paint_flush); then
  defined_names "$obj" | grep -qx wpe_paint_flush ||
    problem "canary: wpe_paint_flush not defined in we_paint.o (the editor's flush does not pass the owner)"
fi
grep -q '^#define e_refresh()[ 	]*wpe_paint_flush()' "$SRCDIR/unixmakr.h" ||
  problem "canary: e_refresh() does not expand to wpe_paint_flush() in unixmakr.h (a flush goes round the owner)"
cat > "$WORK/paintfixture.c" <<'EOF'
/* wpe_paint_idle() named in a comment is no site */
static void a(void) { if (wpe_paint_idle()) draw(); }
static void b(void) { if (wpe_paint_idle ()) draw(); }
static void c(void) { if (wpe_paint_modal_depth() > 0) hold(); }
static void d(void) { return (*e_u_refresh)(); }
EOF
strip_c "$WORK/paintfixture.c" > "$WORK/paintfixture.stripped"
[ "$(count_uses wpe_paint_idle "$WORK/paintfixture.stripped")" -eq 2 ] ||
  problem "canary: the idle-test rule counts $(count_uses wpe_paint_idle "$WORK/paintfixture.stripped") sites in its fixture, not 2 (the rule is blind or too wide)"
[ "$(count_uses wpe_paint_modal_depth "$WORK/paintfixture.stripped")" -eq 1 ] ||
  problem "canary: the modal-depth rule does not see its fixture's call (the rule is blind)"
[ "$(count_words e_u_refresh "$WORK/paintfixture.stripped")" -eq 1 ] ||
  problem "canary: the refresh rule does not see its fixture's use (the rule is blind)"
if debugsrc=$(stripped_source we_debug.o); then
  [ "$(count_uses wpe_paint_idle "$debugsrc")" -gt 0 ] ||
    problem "canary: the source scan sees no wpe_paint_idle( in we_debug.c (the idle-test rule is blind)"
fi
canary_import we_unix.o wpe_paint_take_key "a key is taken without waiting some other way"
# The Run loops take the user's keys through the screen owner's loop read, which
# also hears of a resize for them; the plain take is no longer theirs.
canary_import we_prog.o wpe_paint_loop_user_key "the Run loop takes a key without the owner's loop read"
# The terminal's mode owner: the Run loop turns the mouse reports off and on
# through the terminal session, which writes them only while the terminal is
# the editor's.  A loop that goes back to the mouse module's own calls has
# stopped asking the owner (the symbol rule above would also name it).
canary_import we_prog.o e_t_mouse_tracking_pause "the Run loop's mouse modes are written some other way"
# The display's colours: the User Screen asks the display table for the
# palette, and the Cairo renderer reads the colours the X server allocated.
# Neither asks the server again, so no object imports XQueryColor, which
# would read the default colormap and miss a private one.
canary_import we_vterm.o e_u_palette_rgb "the User Screen reads the palette some other way"
canary_import we_render_cairo.o e_x_palette_rgb16 "the Cairo renderer reads the colours some other way"
# The debugger asks the display table to give the editor the keyboard at a
# start and to raise it at a stop; it names no display's function.
canary_import we_debug.o e_u_focus_editor "a debug start gives the keyboard back some other way"
canary_import we_debug.o e_u_raise_editor "a debug stop raises the editor some other way"
# Alt-Insert, Alt-Delete and a dialog field's Alt-paste go through the one
# clipboard path (Paste and Copy), which every display fills; the editor
# keys and the field name those functions and no display's copy of them.
canary_import we_edit.o e_edt_einf "Alt-Insert pastes some other way than Paste"
canary_import we_edit.o e_edt_copy "Alt-Delete copies some other way than Copy"
canary_import we_e_aus.o e_clip_pull_os_into_buffer "a field pastes the selection some other way"
# The text's owner: Enter and the line wrap add their lines through it, and
# the character and block kinds record through it.  The owner itself is
# pure by its imports: an editor symbol in it is a display, a dialog or the
# debugger pulled into the one file the C test links alone.
canary_import we_edit.o e_buffer_split_line "Enter adds lines some other way"
canary_import we_edit.o e_buffer_insert_blank "the line wrap adds lines some other way"
canary_import we_edit.o e_buffer_record_push "the char kinds record some other way"
canary_import we_edit.o e_buffer_undo "Undo replays some other way"
canary_import we_block.o e_buffer_txn_commit "the block code moves lines some other way"
canary_import we_edit.o e_buffer_record_text "a char record copies its text some other way"
# The positions' owner: the painter puts a cursor that is off a glyph on one
# through it.  It proves a call exists, not that no raw write is left; that
# is the self-test's and the counted lines' work.  The block code and the
# mouse join this list when they stop writing the cursor in place.
canary_import we_edit.o e_buffer_cursor_set "the cursor is put on a glyph some other way"
if obj=$(named_object we_buffer.o purity); then
  "$NMTOOL" -u "$obj" 2>/dev/null | normalise > "$WORK/owner"
  for sym in e_error e_schirm e_refresh WpeEditor e_sc_nw_txt e_sc_txt e_brk_recalc \
             e_make_breakpoint e_getch e_switch_window e_set_pnt; do
    grep -qx "$sym" "$WORK/owner" &&
      problem "we_buffer.o imports $sym (the buffer owner is no longer pure)"
  done
  grep -qx malloc "$WORK/owner" ||
    problem "canary: malloc not seen in we_buffer.o (the purity scan is blind)"
fi
# Gone for good: the line primitives, the whole-buffer rebuilds, the output
# appenders and the global undo covers the text's owner replaced.  No object
# of the editor defines one again (`nm -g`, read by nm_defined_names): a function that
# adds or removes lines on its own beside the owner has come back.  A name
# may stay as a file's own static function; it is not exported.
DELETED_BUFFER_SYMBOLS="e_new_line e_del_line e_buffer_set_text
  e_buffer_insert_raw e_replace_buffer_undoable e_rudo_whole_buffer
  e_p_red_buffer print_to_end_of_buffer e_build_drop_last_row e_brk_recalc
  e_remove_undo e_undo_sw e_redo_sw"
for obj in $OBJECTS; do
  [ -f "$obj" ] || continue
  defined_names "$obj" > "$WORK/defined"
  for sym in $DELETED_BUFFER_SYMBOLS; do
    grep -qx "$sym" "$WORK/defined" &&
      problem "deleted symbol: $(basename "$obj") defines $sym again (the text has one owner, we_buffer.c)"
  done
done
# The canary of that rule: a scanner that lists no definitions sees nothing.
if obj=$(named_object we_buffer.o e_buffer_splice); then
  defined_names "$obj" | grep -qx e_buffer_splice ||
    problem "canary: e_buffer_splice not seen defined in we_buffer.o (the deleted-symbol scan of the text is blind)"
fi
DELETED_DISPLAY_SYMBOLS="e_x_clear_area e_x_vterm_user_screen e_x_vterm_load_palette
  e_x_change e_d_x_focus_to_editor e_x_reclaim_focus
  e_x_cp_X_to_buffer e_x_copy_X_buffer e_x_paste_X_buffer
  e_t_copy_X_buffer e_t_paste_X_buffer"
for obj in $OBJECTS; do
  [ -f "$obj" ] || continue
  defined_names "$obj" > "$WORK/defined"
  for sym in $DELETED_DISPLAY_SYMBOLS; do
    grep -qx "$sym" "$WORK/defined" &&
      problem "deleted symbol: $(basename "$obj") defines $sym again (shared code asks the display table, edit.h)"
  done
  "$NMTOOL" -u "$obj" 2>/dev/null | normalise | grep -qx XQueryColor &&
    problem "deleted symbol: $(basename "$obj") imports XQueryColor (the editor's colours come from the display's palette)"
done
# The fill scan: every display assigns every slot of the display table, with
# an implementation or a named function that does nothing, so no slot is
# empty when shared code calls it.  A slot one kind of display reads is an
# exception with its kind: "graphical" ones must be assigned by X11 and
# Wayland, "console" ones by the terminal, "none" by no display.  A slot the
# headers declare and no table lists is a problem too: a new service needs
# its fills before it is used.
FILLS=$(echo fk_u_locate fk_u_cursor fk_u_cursor_shown fk_u_putchar u_bioskey e_frb_u_menue \
  e_s_u_clr e_n_u_clr e_pr_u_col_kasten fk_mouse fk_u_grab_pointer \
  fk_u_hold_wait e_u_refresh e_u_getch e_u_sys_ini e_u_sys_end \
  WpeMouseChangeShape WpeMouseRestoreShape e_u_d_switch_out \
  e_u_switch_screen e_u_deb_out e_u_system e_u_key_take e_u_type_ahead_drop e_u_type_ahead_settle e_u_typed_take e_u_typed_look e_u_key_hold WpeDisplayEnd \
  e_clip_os_set e_u_focus_editor e_u_raise_editor e_u_palette_rgb e_u_key_facts \
  e_u_serve_display e_u_repaint_resized e_clip_os_get WpeDisplayReleaseFromHandler)
# "kind  slot  reason"
cat > "$WORK/fillexcept" <<'EOF'
graphical e_u_screen_reset read under WpeIsXwin (we_opt.c) and by the X11 backend
graphical e_u_setlastpic read under WpeIsXwin (we_wind.c) and by the X11 backend
console e_u_handed_key read by the screen owner's wait while the terminal is handed to a command; the graphical displays run a command in a window of its own
console e_u_paste_given_back read by the giving-back door of the keys a waiting box kept; a paste is plain keys on the graphical displays
console e_u_half_key_ms read by the screen owner's turn before it opens a box; a window system reports whole keys
console e_u_paste_text_take read by the key loop for a paste that streams; the graphical displays hand a clipboard over whole
console e_u_keys_read_ahead read by the test dump before it says the editor waits; only the terminal reader reads ahead
graphical e_u_take_resize read by the screen owner's loops; the terminal's decoder takes its size inside every read
console e_u_s_sys_ini read under !WpeIsXwin (we_fl_unix.c) and from e_system (we_prog.c)
console e_u_s_sys_end read under !WpeIsXwin (we_fl_unix.c) and from e_system (we_prog.c)
none e_paste_end_hook not a display slot: the hook the paste owner sets
none e_paste_pace_hook not a display slot: the hook the paste owner sets, asked by the terminal reader
EOF
fill_check() {   # source file, slot
  if [ -f "$SRCDIR/$1" ]; then
    [ -f "$WORK/stripped/$1" ] || strip_c "$SRCDIR/$1" > "$WORK/stripped/$1"
    [ "$(count_assign "$2" "$WORK/stripped/$1")" -gt 0 ] ||
      problem "fill: $1 does not assign $2"
  else
    problem "canary: $1 not found under $SRCDIR (the fill scan is blind)"
  fi
}
for slot in $FILLS; do
  for display in we_term.c we_xterm.c we_wayland.c; do
    fill_check $display $slot
  done
done
while read -r kind slot reason; do
  case $kind in
    graphical) for display in we_xterm.c we_wayland.c; do fill_check $display $slot; done ;;
    console) fill_check we_term.c $slot ;;
  esac
done < "$WORK/fillexcept"
: > "$WORK/declared"
for header in edit.h we_clip.h; do
  if [ -f "$SRCDIR/$header" ]; then
    strip_c "$SRCDIR/$header" > "$WORK/stripped/$header"
    declared_slots "$WORK/stripped/$header" >> "$WORK/declared"
  else
    problem "canary: $header not found under $SRCDIR (the fill scan is blind)"
  fi
done
[ "$(wc -l < "$WORK/declared" | tr -d ' ')" -ge 20 ] ||
  problem "canary: fewer than 20 function-pointer slots found in edit.h and we_clip.h (the slot scan is blind)"
while read -r slot; do
  case " $FILLS " in *" $slot "*) continue ;; esac
  grep -qE "^[a-z]+ $slot " "$WORK/fillexcept" && continue
  problem "fill: $slot is declared as a slot but is in no table (dead, or a new service without its fills)"
done < "$WORK/declared"
# The language server's columns: the owner is built and defines its
# conversions, the bridge and the engine import them (a file that stops
# importing one has gone back to reading a column on its own), and each of
# the three source rules sees what it guards in the owner itself.
if obj=$(named_object we_lsp_pos.o "the owner's definitions"); then
  defined_names "$obj" > "$WORK/defined"
  for sym in e_lsp_units_of e_lsp_col_of e_lsp_units_read e_lsp_position_json \
             e_lsp_text_offset e_lsp_text_index_col e_lsp_semantic_decode; do
    grep -qx "$sym" "$WORK/defined" ||
      problem "canary: $sym not defined in we_lsp_pos.o (the owner of the server's columns is incomplete)"
  done
fi
canary_import we_debug.o e_lsp_units_of "the bridge no longer converts the server's columns"
canary_import we_debug.o e_lsp_text_index_col "the bridge no longer converts the server's columns"
canary_import we_lsp.o e_lsp_units_read "the engine reads a position without the owner"
canary_import we_lsp.o e_lsp_position_json "the engine writes a position without the owner"
canary_import we_lsp.o e_lsp_text_index_offset "the engine edits text by a position without the owner"
canary_import we_lsp.o e_lsp_encoding_parse "the engine reads the negotiated encoding without the owner"
if lsppos=$(stripped_source we_lsp_pos.o); then
  [ "$(count_uses e_lsp_units_make "$lsppos")" -gt 0 ] ||
    problem "canary: the source scan sees no e_lsp_units_make( in we_lsp_pos.c (the call-form rule is blind)"
  [ "$(count_uses_re "$(lsp_units_rule_re)" "$lsppos")" -gt 0 ] ||
    problem "canary: the source scan sees no units_on_wire in we_lsp_pos.c (the field rule is blind)"
else
  problem "canary: we_lsp_pos.c not found under $SRCDIR"
fi
# A thread is started by wpe_thread_start (we_thread.h): it gives the thread a
# signal stack of its own and leaves the fault signals open, so a crash in it
# still hands the terminal back.
grep -q '\<pthread_create[[:space:]]*(' "$SRCDIR/we_thread.h" ||
  problem "canary: the source scan sees no pthread_create( in we_thread.h (the thread rule is blind)"
# The sources and headers of DIR that start a thread of their own, one name a
# line.  A header counts: an inline function in it starts the thread as well.
thread_starters() {
  # only a file that holds one of the words is worth stripping
  for src in $(grep -lE 'pthread_create|thrd_create' "$1"/*.c "$1"/*.h 2>/dev/null); do
    [ "${src##*/}" = we_thread.h ] && continue
    strip_c "$src" > "$WORK/thread.stripped"
    [ "$(count_uses 'pthread_create|thrd_create' "$WORK/thread.stripped")" -eq 0 ] ||
      echo "${src##*/}"
  done
}
mkdir "$WORK/threadfixture"
cat > "$WORK/threadfixture/posix.c" <<'EOF'
 rc = pthread_create(&th, NULL, run, arg);
EOF
cat > "$WORK/threadfixture/iso.h" <<'EOF'
static inline int go(thrd_t *th) { return thrd_create (th, run, 0); }
EOF
cat > "$WORK/threadfixture/quiet.c" <<'EOF'
 /* pthread_create(&th) is the owner's */
 wpe_thread_start(&th, 0, run, arg);
EOF
cp "$WORK/threadfixture/posix.c" "$WORK/threadfixture/we_thread.h"
seen=$(thread_starters "$WORK/threadfixture" | tr '\n' ' ')
[ "$seen" = "posix.c iso.h " ] ||
  problem "canary: the thread rule names \"$seen\" in its fixture, not posix.c and iso.h (blind or too wide)"
for name in $(thread_starters "$SRCDIR"); do
  problem "offender: $name starts a thread around wpe_thread_start (we_thread.h)"
done
if lsppos=$(commented_source we_lsp_pos.c); then
  [ "$(count_uses_re '"character"' "$lsppos")" -gt 0 ] ||
    problem "canary: the source scan sees no \"character\" key in we_lsp_pos.c (the key rule is blind)"
else
  problem "canary: we_lsp_pos.c not found under $SRCDIR"
fi

# The search over a row has one owner (we_rowfind.c): PCRE2 is called only
# there (the symbol rule: every pcre2_ name is imported by we_rowfind.o
# alone), and the C library's own engine (regcomp, regexec, regfree, regerror)
# is imported by no object at all, so no caller decides what the engine sees,
# what a character, a word or an empty hit is, and no second engine comes back
# beside the one.  PCRE2_NOTEOL, the flag that keeps $ for the end of a line
# and not of a wrapped row, and the word character of Whole Words
# (ROWFIND_WORD_CHAR) are the owner's.
# The canaries: the symbol scan must see a pcre2_ name imported by the owner's
# object, and the source scan must see the flag in its source, or a blind
# scanner would pass for a clean tree.
#
# The case of a search is the owner's too, and the engine never folds: Case
# sensitive off is the fold the owner writes into the Find text and the row
# (wpe_rowfind_fold, the carried table), so the engine is compiled without
# PCRE2_CASELESS (named in no source of the product, and the options are one
# constant, pinned below), and the C library's case mapping (towlower,
# towupper, towctrans and their _l forms) is imported by no object at all, so
# a second fold, which would give other hits on another system, cannot come in
# beside the table.  The table's function is named in we_rowfind.c alone.  The
# canary: the source scan must see that function in the owner's source.
grep -q "^we_rowfind.o pcre2_" "$WORK/imports" ||
  problem "canary: no pcre2_ name seen in we_rowfind.o (the search owner is not built, or the symbol scan is blind)"
if rowfind=$(stripped_source we_rowfind.o); then
  [ "$(count_words PCRE2_NOTEOL "$rowfind")" -gt 0 ] ||
    problem "canary: the source scan sees no PCRE2_NOTEOL in we_rowfind.c (the source rules of the search owner are blind)"
  [ "$(count_words ROWFIND_WORD_CHAR "$rowfind")" -gt 0 ] ||
    problem "canary: the source scan sees no ROWFIND_WORD_CHAR in we_rowfind.c (the word rule of the search owner is blind)"
  [ "$(count_words wpe_rowfind_fold "$rowfind")" -gt 0 ] ||
    problem "canary: the source scan sees no wpe_rowfind_fold in we_rowfind.c (the case rule of the search owner is blind)"
else
  problem "canary: we_rowfind.c not found under $SRCDIR"
fi

# The owner, its dialect and their headers read nothing of the process's
# locale: the answer to a Find is the same under every locale, so none of
# them names setlocale or nl_langinfo (uselocale, newlocale and the case
# mapping are refused above for every file).  A header is scanned as a source
# is, because a #define there is as much a reading of the locale as a call in
# a .c file.  The canaries: a fixture with two planted names, a comment and a
# string that only talk of them is counted exactly, a header fixture whose
# #define names one is counted exactly, and each owner file is found.
ROWFIND_LOCALE_RE='setlocale|nl_langinfo'
cat > "$WORK/localefixture.c" <<'EOF'
 setlocale(LC_ALL, "");
 cs = nl_langinfo(CODESET);
 /* setlocale( in a comment */
 puts("nl_langinfo in a string");
 my_setlocale_name = 1;
EOF
strip_c "$WORK/localefixture.c" > "$WORK/localefixture.stripped"
[ "$(count_words "$ROWFIND_LOCALE_RE" "$WORK/localefixture.stripped")" -eq 2 ] ||
  problem "canary: the owner's locale rule counts $(count_words "$ROWFIND_LOCALE_RE" "$WORK/localefixture.stripped") names in its fixture, not 2 (the rule is blind or too wide)"
cat > "$WORK/localefixture.h" <<'EOF'
#define ROWFIND_CODESET nl_langinfo(CODESET)
/* setlocale in a comment */
#define ROWFIND_NOTE "setlocale"
EOF
strip_c "$WORK/localefixture.h" > "$WORK/localefixture-h.stripped"
[ "$(count_words "$ROWFIND_LOCALE_RE" "$WORK/localefixture-h.stripped")" -eq 1 ] ||
  problem "canary: the owner's locale rule counts $(count_words "$ROWFIND_LOCALE_RE" "$WORK/localefixture-h.stripped") names in its header fixture, not 1 (the rule is blind or too wide)"
for owner_file in we_rowfind.o we_rowfind_dialect.o; do
  if owner_source=$(stripped_source "$owner_file"); then
    [ "$(count_words "$ROWFIND_LOCALE_RE" "$owner_source")" -eq 0 ] ||
      problem "${owner_file%.o}.c names setlocale or nl_langinfo (Find means the same in every locale)"
  else
    problem "canary: ${owner_file%.o}.c not found under $SRCDIR"
  fi
done
for owner_header in we_rowfind.h we_rowfind_dialect.h we_rowfind_fold.h; do
  if [ -f "$SRCDIR/$owner_header" ]; then
    strip_c "$SRCDIR/$owner_header" > "$WORK/stripped/$owner_header"
    [ "$(count_words "$ROWFIND_LOCALE_RE" "$WORK/stripped/$owner_header")" -eq 0 ] ||
      problem "$owner_header names setlocale or nl_langinfo (Find means the same in every locale)"
  else
    problem "canary: $owner_header not found under $SRCDIR"
  fi
done

# The options every search is compiled with are one constant, pinned here to
# its text, and every pcre2_compile( call takes that constant as its options:
# a literal, another expression or the constant with a flag ORed on (a
# caseless one, above all) is a second reading of the text.  The scan reads
# the comment-stripped source as one statement stream, so a call split over
# lines is read whole.  What this still cannot see: a function pointer to
# pcre2_compile, or a macro that stands for the call.  The canaries: a
# fixture with a wrong constant, a literal, a split call with other flags and
# a comment is judged exactly, and the owner's source holds a call.
ROWFIND_OPTIONS_PINNED='(PCRE2_UTF | PCRE2_UCP | PCRE2_DOTALL | PCRE2_DOLLAR_ENDONLY)'
options_define_text() {
  awk '$1 == "#define" && $2 == "ROWFIND_PCRE2_OPTIONS" {
         sub(/^#define[ \t]+ROWFIND_PCRE2_OPTIONS[ \t]+/, "")
         sub(/[ \t]+$/, "")
         print; exit
       }' "$1"
}
loose_compile_options() {
  awk '
    { all = all " " $0 }
    END {
      s = all
      while (match(s, /(^|[^A-Za-z0-9_])pcre2_compile[ \t]*[(]/)) {
        rest = substr(s, RSTART + RLENGTH)
        n = length(rest)
        depth = 1
        arg = 1
        third = ""
        for (i = 1; i <= n; i++) {
          c = substr(rest, i, 1)
          if (c == "(") depth++
          else if (c == ")" && --depth == 0) break
          if (c == "," && depth == 1) { arg++; continue }
          if (arg == 3) third = third c
        }
        gsub(/^[ \t]+|[ \t]+$/, "", third)
        if (third != "ROWFIND_PCRE2_OPTIONS") print "call " ++calls ": pcre2_compile takes \"" third "\" as its options"
        s = rest
      }
    }' "$1"
}
cat > "$WORK/optionsfixture.c" <<'EOF'
#define ROWFIND_PCRE2_OPTIONS (PCRE2_UTF | PCRE2_UCP | PCRE2_CASELESS)
 code = pcre2_compile(text, n, ROWFIND_PCRE2_OPTIONS, &e, &o, NULL);
 code = pcre2_compile(text, n, 0, &e, &o, NULL);
 /* pcre2_compile(text, n, 0, &e, &o, NULL) in a comment */
 code = pcre2_compile((PCRE2_SPTR)text, n,
                      PCRE2_UTF | PCRE2_CASELESS, &e, &o, NULL);
EOF
strip_c "$WORK/optionsfixture.c" > "$WORK/optionsfixture.stripped"
loose_compile_options "$WORK/optionsfixture.stripped" > "$WORK/optionsfixture.named"
[ "$(wc -l < "$WORK/optionsfixture.named" | tr -d ' ')" -eq 2 ] &&
  grep -q 'takes "0" as its options' "$WORK/optionsfixture.named" &&
  grep -q 'takes "PCRE2_UTF | PCRE2_CASELESS" as its options' "$WORK/optionsfixture.named" ||
  problem "canary: the options rule does not name exactly the two planted calls (a literal, a split call with other flags) in its fixture (the rule is blind or too wide)"
[ "$(options_define_text "$WORK/optionsfixture.stripped")" != "$ROWFIND_OPTIONS_PINNED" ] ||
  problem "canary: the options rule takes the planted wrong constant for the pinned one (the rule is blind)"
if [ -n "${rowfind:-}" ]; then
  [ "$(options_define_text "$rowfind")" = "$ROWFIND_OPTIONS_PINNED" ] ||
    problem "we_rowfind.c: ROWFIND_PCRE2_OPTIONS is \"$(options_define_text "$rowfind")\", not $ROWFIND_OPTIONS_PINNED"
  [ "$(count_uses pcre2_compile "$rowfind")" -gt 0 ] ||
    problem "canary: the source scan sees no pcre2_compile( in we_rowfind.c (the options rule is blind)"
  loose_compile_options "$rowfind" | while IFS= read -r hit; do
    problem "we_rowfind.c $hit (the options are ROWFIND_PCRE2_OPTIONS, pinned in one place)"
  done
fi

# The JIT stack is never growable: every pcre2_jit_stack_create( call takes
# the same expression for its start size and its maximum, so a row that needs
# more stack than the bound allows is refused with a sentence and the library
# never grows the stack in a call (the growth path is where a stack overflow
# of the library's own lay).  The scan reads the comment-stripped source as one
# statement stream, so a call split over lines is read whole.  The canaries: a
# fixture with a growable stack, a fixed one, a split call and a comment is
# judged exactly, and the owner's source holds a call.
loose_jit_stacks() {
  awk '
    { all = all " " $0 }
    END {
      s = all
      while (match(s, /(^|[^A-Za-z0-9_])pcre2_jit_stack_create[ \t]*[(]/)) {
        rest = substr(s, RSTART + RLENGTH)
        n = length(rest)
        depth = 1
        arg = 1
        first = ""
        second = ""
        for (i = 1; i <= n; i++) {
          c = substr(rest, i, 1)
          if (c == "(") depth++
          else if (c == ")" && --depth == 0) break
          if (c == "," && depth == 1) { arg++; continue }
          if (arg == 1) first = first c
          else if (arg == 2) second = second c
        }
        gsub(/^[ \t]+|[ \t]+$/, "", first)
        gsub(/^[ \t]+|[ \t]+$/, "", second)
        calls++
        if (first != second) print "call " calls ": pcre2_jit_stack_create starts at \"" first "\" and may grow to \"" second "\""
        s = rest
      }
    }' "$1"
}
cat > "$WORK/jitfixture.c" <<'EOF'
 stack = pcre2_jit_stack_create((size_t)size, (size_t)size, NULL);
 stack = pcre2_jit_stack_create(32 * 1024, size, NULL);
 /* pcre2_jit_stack_create(1, 2, NULL) in a comment */
 stack = pcre2_jit_stack_create(size,
                                2 * size, NULL);
EOF
strip_c "$WORK/jitfixture.c" > "$WORK/jitfixture.stripped"
loose_jit_stacks "$WORK/jitfixture.stripped" > "$WORK/jitfixture.named"
[ "$(wc -l < "$WORK/jitfixture.named" | tr -d ' ')" -eq 2 ] &&
  grep -q 'starts at "32 \* 1024" and may grow to "size"' "$WORK/jitfixture.named" &&
  grep -q 'starts at "size" and may grow to "2 \* size"' "$WORK/jitfixture.named" ||
  problem "canary: the JIT stack rule does not name exactly the two planted growable calls in its fixture (the rule is blind or too wide)"
if [ -n "${rowfind:-}" ]; then
  [ "$(count_uses pcre2_jit_stack_create "$rowfind")" -gt 0 ] ||
    problem "canary: the source scan sees no pcre2_jit_stack_create( in we_rowfind.c (the JIT stack rule is blind)"
  loose_jit_stacks "$rowfind" | while IFS= read -r hit; do
    problem "we_rowfind.c $hit (the JIT stack is fixed: its start size is its maximum)"
  done
fi

# The search owner's test reads PCRE2 with the same pinned options as the
# owner (REF_OPTIONS, written again there on purpose, so a drift of either is
# a failing row) and never asks it to fold: PCRE2_CASELESS is named in no
# product source (the rule above) and in no line of the test.
if [ -f "$SRCDIR/tests/test_rowfind.c" ]; then
  strip_c "$SRCDIR/tests/test_rowfind.c" > "$WORK/rowfindtest.stripped"
  [ "$(count_uses pcre2_compile "$WORK/rowfindtest.stripped")" -gt 0 ] ||
    problem "canary: the source scan sees no pcre2_compile( in tests/test_rowfind.c (the test-reference rule is blind)"
  [ "$(count_words PCRE2_CASELESS "$WORK/rowfindtest.stripped")" -eq 0 ] ||
    problem "tests/test_rowfind.c names PCRE2_CASELESS (the engine never folds case: the reference reads the owner's own fold)"
  [ "$(count_words REF_OPTIONS "$WORK/rowfindtest.stripped")" -gt 0 ] ||
    problem "canary: the source scan sees no REF_OPTIONS in tests/test_rowfind.c (the test-reference rule is blind)"
  ref_options=$(awk '$1 == "#define" && $2 == "REF_OPTIONS" { sub(/^#define[ \t]+REF_OPTIONS[ \t]+/, ""); sub(/[ \t]+$/, ""); print; exit }' "$WORK/rowfindtest.stripped")
  [ "$ref_options" = "$ROWFIND_OPTIONS_PINNED" ] ||
    problem "tests/test_rowfind.c: REF_OPTIONS is \"$ref_options\", not $ROWFIND_OPTIONS_PINNED"
else
  problem "canary: tests/test_rowfind.c not found under $SRCDIR"
fi

# The call-form branch of the source scan must see the writer's own write(.
if fdloop=$(stripped_source we_fdloop.o); then
  [ "$(count_uses write "$fdloop")" -gt 0 ] ||
    problem "canary: the source scan sees no write( in we_fdloop.c (the call-form branch is blind)"
else
  problem "canary: we_fdloop.c not found under $SRCDIR"
fi

# --- 2. the source scan
for obj in $OBJECTS; do
  base=$(basename "$obj")
  file=$(stripped_source "$base") || continue
  c=${base%.o}.c
  while read -r word allowed; do
    case " $allowed " in *" $c "*) continue ;; esac
    case $word in
      'read(0') n=$(count_uses_re "$READ_STDIN_RE" "$file") ;;
      'fileno(stdin)') n=$(count_uses "fileno[ \t]*[(][ \t]*stdin" "$file") ;;
      wpe_fd_wait_for|wpe_fd_end_wait|wpe_fd_wait_serving|wpe_ai_wait_run|e_shell_run|write|fdopen|KEY_F|e_getch|e_lsp_units_make|wpe_paint_idle|wpe_paint_in_callback|wpe_paint_modal_depth) n=$(count_uses "$word" "$file") ;;
      lsp_units_field) n=$(count_uses_re "$(lsp_units_rule_re)" "$file") ;;
      lsp_char_key) n=$(count_uses_re '"character"' "$(commented_source "$c")") ;;
      XK_|XKB_KEY_|e_x_) n=$(count_words "$word[A-Za-z0-9_]+" "$file") ;;
      mxlines_write) n=$(count_uses_re 'mxlines[ \t]*[)]?[ \t]*([+][+]|--|[+]=|-=|=[^=])|([+][+]|--)[ \t]*[(]?[A-Za-z0-9_>.-]*mxlines' "$file") ;;
      pos_field|pos_prefix|pos_whole|pos_address) n=$(count_uses_re "$(pos_rule_re "$word")" "$file") ;;
      bf_alloc) n=$(count_uses_re 'bf[ \t]*=[ \t]*([(][ \t]*STRING[ \t]*[*][ \t]*[)][ \t]*)?(MALLOC|malloc|REALLOC|realloc|calloc)[ \t]*[(]|(REALLOC|realloc)[ \t]*[(][^,]*bf[ \t]*,' "$file") ;;
      term_raw_read)
        [ "$c" = we_term.c ] || continue
        n=$(count_raw_reads "$file") ;;
      display_key_literal)
        case $c in we_term.c|we_xterm.c|we_wayland.c|WeXterm.c) ;; *) continue ;; esac
        n=$(count_display_literals "$(commented_source "$c")") ;;
      term_output)
        [ "$c" = we_term.c ] || continue
        n=$(count_term_output "$file") ;;
      ris_literal) n=$(count_uses_re "$RIS_LITERAL_RE" "$(commented_source "$c")") ;;
      mouse_mode_call) n=$(count_mouse_mode_calls "$file") ;;
      *) n=$(count_words "$word" "$file") ;;
    esac
    [ "$n" -gt 0 ] && echo "$base $word $n" >> "$WORK/found"
  done < "$WORK/srcrules"
done

sort -u "$WORK/found" -o "$WORK/found"

if [ $LIST -eq 1 ]; then
  cat "$WORK/found"
  awk '{ print "# " $0 }' "$WORK/problems"   # a comment line in an allow file
  exit 0
fi

# --- compare with the allow file
: > "$WORK/allowed"
if [ -f "$ALLOW" ]; then
  # The count is a number, or a number and @word (1@with-x) for a line on an
  # always-built object whose code is behind a feature: split here, once.
  awk '
    function split_count(field,   at) {
      at = index(field, "@")
      if (at == 0) { count = field; word = "-"; return }
      count = substr(field, 1, at - 1)
      word = substr(field, at + 1)
    }
    /^[ \t]*(#|$)/ { next }
    {
      if (NF < 4 || $3 !~ /^[0-9]+(@[A-Za-z0-9-]+)?$/) { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1; next }
      key = $1 " " $2
      if (key in seen) { print "duplicate allow line for " key > "/dev/stderr"; bad = 1; next }
      seen[key] = 1
      split_count($3)
      print $1, $2, count, $4, word
    }
    END { exit bad }' "$ALLOW" > "$WORK/allowed" ||
    problem "the allow file $ALLOW has malformed or duplicate lines"
else
  [ $STRICT -eq 1 ] || problem "no allow file at $ALLOW"
fi

# The screen's section is strict in every mode: no box, menu or flag of its
# own waits for a later pass, so an allow line for one of its names must be
# a permanent exception with its reason.
SCREEN_WORDS="e_getch wpe_modal_active g_lsp_modal_depth g_lsp_ui_suspended wpe_chrome_suppress"
awk -v words=" $SCREEN_WORDS " '
  $4 != "keep" && index(words, " " $2 " ") {
    print "the screen section is strict: the allow line \"" $1 " " $2 "\" (" $4 ") may only be a keep line"
  }' "$WORK/allowed" >> "$WORK/problems"

# The text's section is strict in every mode as well: every name of the
# owner's rules and deleted list is allowed only as a permanent exception.
BUFFER_WORDS="e_new_line e_del_line e_buffer_set_text e_buffer_insert_raw
  e_replace_buffer_undoable e_rudo_whole_buffer e_p_red_buffer
  print_to_end_of_buffer e_build_drop_last_row e_brk_recalc e_add_undo
  e_remove_undo e_undo_sw e_redo_sw mxlines_write bf_alloc
  pos_field pos_prefix pos_whole pos_address"
awk -v words=" $(echo $BUFFER_WORDS) " '
  $4 != "keep" && index(words, " " $2 " ") {
    print "the text section is strict: the allow line \"" $1 " " $2 "\" (" $4 ") may only be a keep line"
  }' "$WORK/allowed" >> "$WORK/problems"

# In strict mode only permanent exceptions stand.
if [ $STRICT -eq 1 ]; then
  awk '$4 == "keep"' "$WORK/allowed" > "$WORK/allowed.keep"
  mv "$WORK/allowed.keep" "$WORK/allowed"
fi

# A line on a feature object this build lacks, or behind a feature it lacks
# (the @word suffix), is not stale: it is not built here, and is said so.
: > "$WORK/allowed.live"
while read -r aobj asym acount apass aword; do
  if [ "$aword" != - ] && ! wpe_built "$aword"; then
    echo "$aword" >> "$WORK/notbuilt"
    continue
  fi
  case $aobj in
    *.o)
      afeature=$(wpe_feature_of_object "$aobj")
      if [ -n "$afeature" ] && ! wpe_built "$afeature"; then
        echo "$afeature" >> "$WORK/notbuilt"
        continue
      fi ;;
  esac
  echo "$aobj $asym $acount $apass" >> "$WORK/allowed.live"
done < "$WORK/allowed"
mv "$WORK/allowed.live" "$WORK/allowed"

awk '
  FILENAME == ARGV[1] { al[$1 " " $2] = $3; pass[$1 " " $2] = $4; next }
  {
    key = $1 " " $2; seen[key] = 1
    if (!(key in al)) {
      print "offender: " $1 " uses " $2 " (" $3 " site(s))"; bad = 1
    } else if ($3 + 0 > al[key] + 0) {
      print "more than allowed: " $1 " " $2 " has " $3 " site(s), the allow file says " al[key] " (" pass[key] ")"; bad = 1
    } else if ($3 + 0 < al[key] + 0) {
      print "fewer than the allow file says: " $1 " " $2 " has " $3 " site(s), lower the line from " al[key] " (" pass[key] ")"; bad = 1
    }
  }
  END {
    for (k in al) if (!(k in seen)) { print "stale entry, delete it: " k " (" pass[k] ")"; bad = 1 }
    exit bad
  }' "$WORK/allowed" "$WORK/found" > "$WORK/report"
status=$?

if [ -s "$WORK/problems" ] || [ $status -ne 0 ]; then
  [ $STRICT -eq 1 ] && echo "check-one-owner --strict: FAIL"
  [ $STRICT -eq 0 ] && echo "check-one-owner: FAIL"
  cat "$WORK/problems" "$WORK/report" "$WORK/skips" 2>/dev/null
  if [ $STRICT -eq 1 ]; then
    echo "objects with an offender:"
    awk '{ print $1 }' "$WORK/found" | sort -u | tr '\n' ' '
    echo
  fi
  exit $BAD
fi
cat "$WORK/skips"
echo "check-one-owner: ok ($(wc -l < "$WORK/found" | tr -d ' ') allowed offender line(s)$(wpe_not_built_note "$WORK/notbuilt"))"
exit 0
