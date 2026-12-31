/* we_clip.h -- OS clipboard integration for xwpe.
 *
 * Two layers:
 *  - pure helpers (base64, OSC 52 framing) with no editor/X11 dependency, so
 *    they unit-test standalone;
 *  - a backend seam (function pointers) that the X11 and terminal UIs fill in,
 *    defaulting to no-op so a headless / --without-x build links clean.
 *
 * Copyright (C) 2026 Juan Manuel Mendez Rey
 * Released under the GNU General Public License, version 2.
 */
#ifndef WE_CLIP_H
#define WE_CLIP_H

#include <stddef.h>

/* e_b64_encode - standard RFC 4648 base64.
 *
 * Encodes in[0..inlen) into out as a NUL-terminated base64 string.  Used to
 * frame clipboard text for OSC 52 (terminal) where the payload must be ASCII.
 *
 * @in:     bytes to encode (may contain NULs / UTF-8).
 * @inlen:  number of input bytes (>= 0).
 * @out:    destination buffer.
 * @outcap: capacity of out; must be >= 4*((inlen+2)/3) + 1.
 * Return: encoded length excluding the NUL, or -1 if outcap is too small.
 */
int e_b64_encode(const unsigned char *in, int inlen, char *out, int outcap);

/* e_clip_osc52_write - put text on the OS clipboard from a terminal.
 *
 * Frames text as the OSC 52 "set clipboard" sequence
 *   ESC ] 52 ; c ; base64(text) BEL
 * and writes it to fd (the controlling tty).  The terminal emulator performs
 * the real OS-clipboard write, so this works locally AND over SSH, with no X11
 * and no helper process.  Supported by kitty, foot, wezterm, iTerm2, xterm
 * (allowWindowOps) and tmux (set-clipboard on).
 *
 * @fd:   tty file descriptor to write the escape to.
 * @utf8: clipboard text (UTF-8), need not be NUL-terminated.
 * @len:  number of bytes of utf8.
 * Return: 0 on success; -1 if len exceeds the emulator-safe cap
 *         (E_CLIP_OSC52_MAX) or the write fails.  Callers must surface the cap
 *         to the user (status line) -- never silently truncate.
 */
int e_clip_osc52_write(int fd, const char *utf8, int len);

/* Emulator-safe cap on the pre-base64 payload.  Most terminals bound OSC 52
 * around 74-100 KB of base64; we cap the raw text well under that. */
#define E_CLIP_OSC52_MAX 74000

/* Backend seam: the active UI front-end installs its OS-clipboard writer here.
 * e_clip_os_set(text, len) puts `len` bytes of UTF-8 on the system clipboard --
 * the terminal front-end frames it as OSC 52 (we_term.c), the X11 front-end
 * owns the X selections (we_xterm.c).  Defaults to a no-op, so a headless /
 * --without-x build links and "copy" simply does not reach the OS.  The
 * editor's Copy/Cut call it right after filling the internal clipboard, which
 * is what makes a plain ^C / ^Ins also land on the OS clipboard. */
extern int (*e_clip_os_set)(const char *utf8, int len);

/* Return of a writer: it took the text (or there is nothing to hand it to) /
   it could not (no memory, the display gone, a text the terminal's sequence
   cannot carry). */
#define E_CLIP_HANDED   1
#define E_CLIP_REFUSED  0

/* What a Copy or a Cut learned from the writer, kept until the next Paste:
   e_clip_handover_note(E_CLIP_REFUSED) says another program did not get the
   copy; the Pastes then give the editor's own copy for as long as the
   selection holds the text it held at the refusal (e_clip_handover_own_stands),
   and what another program copies after that. */
void e_clip_handover_note(int handed);
int  e_clip_handover_own_stands(const char *text, int len);

/* A selection another program holds that the reader could not take whole (its
   owner stopped half way, Esc, no answer, too big): the reader says why in
   one line with e_clip_unreadable_set, and the Paste that asked tells it and
   pastes nothing, never "The clipboard is empty".  _take answers once: the
   line, or NULL. */
void e_clip_unreadable_set(const char *line);
void e_clip_unreadable_after(const char *how, size_t got);  /* the line of a reader that took @got bytes */
const char *e_clip_unreadable_take(void);
int e_clip_unreadable_pending(void);     /* a line is kept, not yet taken */

/* e_clip_os_get - fetch the OS clipboard for Paste.  Returns a malloc'd,
 * NUL-terminated UTF-8 string (caller frees) and sets *len to its byte length,
 * or NULL to mean "use xwpe's own internal clipboard" -- which is what the
 * caller does when e_clip_paste_order finds nothing to read (the editor owns
 * CLIPBOARD, or no other application offers a selection), or in a terminal
 * (OSC 52 read is unreliable, so console Paste stays internal + the
 * emulator's own paste).  The X11 and Wayland front-ends install the real
 * readers; the default returns NULL. */
extern char *(*e_clip_os_get)(int *len);

/* The reader of a display that cannot read the system's selection: returns
 * NULL, so Paste uses the editor's own clipboard.  The terminal names it in
 * its fills. */
char *e_clip_os_get_none(int *len);

/* The two system selections a paste can read. */
#define E_CLIP_SEL_CLIPBOARD 1   /* the Ctrl-C / Ctrl-V selection */
#define E_CLIP_SEL_PRIMARY   2   /* the select-to-copy selection */

/**
 * e_clip_paste_order - Choose which system selection a paste reads, and in
 * which order.
 * @own_clipboard: the editor owns CLIPBOARD.
 * @other_clipboard: another application owns CLIPBOARD.
 * @other_primary: another application owns PRIMARY.
 * @order: receives the selections to try, first to last.
 *
 * Ctrl-V and Alt-Insert paste the newest thing the user copied: the text of
 * another application's Ctrl-C, even when the editor still owns PRIMARY from
 * an earlier copy.  While the editor owns CLIPBOARD its own clipboard is the
 * newest, and another application's PRIMARY never wins over it.  With nobody
 * owning CLIPBOARD, another application's PRIMARY is read.  The same rule
 * serves X11 and Wayland.
 *
 * Return: how many entries of @order (0 to 2) are filled; 0 means the paste
 * uses the editor's own clipboard.
 */
int e_clip_paste_order(int own_clipboard, int other_clipboard,
                       int other_primary, int order[2]);

#endif /* WE_CLIP_H */
