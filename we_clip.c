/* we_clip.c -- OS clipboard integration for xwpe (base64 + OSC 52 framing).
 *
 * Copyright (C) 2026 Juan Manuel Mendez Rey
 * Released under the GNU General Public License, version 2.
 */
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_clip.h"
#include "we_fmt.h"         /* the owner of a sentence written into storage */

/* Default OS-clipboard writer: do nothing.  A UI front-end overrides this at
 * start-up (terminal -> OSC 52, X11 -> selections); until then "copy" stays
 * internal, which is also the right behaviour for a headless build. */
static int e_clip_os_noop(const char *utf8, int len)
{
 (void)utf8;
 (void)len;
 return(E_CLIP_HANDED);          /* nobody to hand it to, nobody to tell */
}

int (*e_clip_os_set)(const char *utf8, int len) = e_clip_os_noop;

/* The last hand-over was refused; the digest of the text the selection held
   then (E_CLIP_NO_DIGEST when it could not be read). */
#define E_CLIP_NO_DIGEST 0UL
static int e_clip_refused_pending;
static unsigned long e_clip_refused_digest;

/**
 * e_clip_digest - A digest of a selection's text: its length and a hash.
 * Return: E_CLIP_NO_DIGEST for no text.
 */
static unsigned long e_clip_digest(const char *text, int len)
{
 unsigned long h = 1469598103934665603UL;
 int i;

 if (text == NULL)
  return(E_CLIP_NO_DIGEST);
 for (i = 0; i < len; i++)
  h = (h ^ (unsigned char)text[i]) * 1099511628211UL;
 return((h ^ (unsigned long)len) | 1UL);
}

/**
 * e_clip_handover_note - Keep what the writer said of the last Copy or Cut.
 * @handed: E_CLIP_HANDED or E_CLIP_REFUSED.
 *
 * What the user gets: when other programs did not get the copy, the Pastes
 * that follow give the editor's own copy for as long as the selection holds
 * the text it held at the refusal, and the other program's text as soon as
 * it holds another one.  A copy that was handed over clears it.
 */
void e_clip_handover_note(int handed)
{
 char *text;
 int len = 0;

 e_clip_refused_pending = (handed == E_CLIP_REFUSED);
 if (!e_clip_refused_pending)
  return;
 text = e_clip_os_get(&len);
 e_clip_refused_digest = e_clip_digest(text, len);
 free(text);
}

static char e_clip_unreadable_line[160];

/** e_clip_unreadable_set - Keep why the selection could not be read (NULL: it could). */
void e_clip_unreadable_set(const char *line)
{
 size_t n = line ? strlen(line) : 0;

 if (n >= sizeof e_clip_unreadable_line)
  n = sizeof e_clip_unreadable_line - 1;
 if (n > 0)
  memcpy(e_clip_unreadable_line, line, n);
 e_clip_unreadable_line[n] = '\0';
}

/**
 * e_clip_unreadable_after - Keep the line a paste tells when it took nothing.
 * @how: what happened; @got: the bytes that came first.
 *
 * What the user gets: half a text is never pasted as if it were whole, and
 * the same words say so on every display.
 */
void e_clip_unreadable_after(const char *how, size_t got)
{
 char line[sizeof e_clip_unreadable_line];

 WPE_FMT_SHOWN(line, "%s after %lu bytes of the clipboard: nothing pasted, paste again to retry",
               how, (unsigned long)got);
 e_clip_unreadable_set(line);
}

/** e_clip_unreadable_pending - Is a line kept, so the read must not go on to another selection? */
int e_clip_unreadable_pending(void)
{
 return(e_clip_unreadable_line[0] != '\0');
}

/** e_clip_unreadable_take - The line kept by the last read, once; NULL when it was read. */
const char *e_clip_unreadable_take(void)
{
 static char said[sizeof e_clip_unreadable_line];

 if (!e_clip_unreadable_line[0])
  return(NULL);
 memcpy(said, e_clip_unreadable_line, sizeof said);
 e_clip_unreadable_line[0] = '\0';
 return(said);
}

/**
 * e_clip_handover_own_stands - Is the editor's own copy still the newest?
 * @text, @len: what the selection holds now, as a Paste read it.
 *
 * Does not count Pastes: it is true while the selection's text is the one it
 * had at the refusal, and ends for good when it is another (even one the same
 * program copied anew), or was not known then.
 * Return: 1 to paste the editor's own copy, else 0.
 */
int e_clip_handover_own_stands(const char *text, int len)
{
 if (text == NULL)
  return(e_clip_refused_pending);      /* nothing of another program to paste */
 if (e_clip_refused_pending &&
     (e_clip_refused_digest == E_CLIP_NO_DIGEST || e_clip_digest(text, len) != e_clip_refused_digest))
  e_clip_refused_pending = 0;
 return(e_clip_refused_pending);
}

/**
 * e_clip_os_get_none - The OS-clipboard reader of a display that cannot read
 * the system's selection.
 * @len: left alone.
 *
 * A terminal cannot ask the system for its selection (reading OSC 52 back is
 * unreliable), so Paste, Alt-Insert and a field's Alt-paste use the editor's
 * own clipboard there.  The graphical displays install a real reader.
 * Return: NULL, always.
 */
char *e_clip_os_get_none(int *len)
{
 (void)len;
 return NULL;
}

char *(*e_clip_os_get)(int *len) = e_clip_os_get_none;

int e_clip_paste_order(int own_clipboard, int other_clipboard,
                       int other_primary, int order[2])
{
 int n = 0;

 if (own_clipboard)
  return 0;
 if (other_clipboard)
  order[n++] = E_CLIP_SEL_CLIPBOARD;
 if (other_primary)
  order[n++] = E_CLIP_SEL_PRIMARY;
 return n;
}

static const char e_b64_tab[] =
 "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int e_b64_encode(const unsigned char *in, int inlen, char *out, int outcap)
{
 int need, i, o;

 if (inlen < 0)
  return -1;
 need = 4 * ((inlen + 2) / 3) + 1;       /* +1 for the trailing NUL */
 if (outcap < need)
  return -1;

 for (i = 0, o = 0; i + 2 < inlen; i += 3)
 {
  unsigned int v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
  out[o++] = e_b64_tab[(v >> 18) & 0x3f];
  out[o++] = e_b64_tab[(v >> 12) & 0x3f];
  out[o++] = e_b64_tab[(v >> 6) & 0x3f];
  out[o++] = e_b64_tab[v & 0x3f];
 }
 if (inlen - i == 1)                      /* one byte left -> 2 chars + "==" */
 {
  unsigned int v = in[i] << 16;
  out[o++] = e_b64_tab[(v >> 18) & 0x3f];
  out[o++] = e_b64_tab[(v >> 12) & 0x3f];
  out[o++] = '=';
  out[o++] = '=';
 }
 else if (inlen - i == 2)                 /* two bytes left -> 3 chars + "=" */
 {
  unsigned int v = (in[i] << 16) | (in[i + 1] << 8);
  out[o++] = e_b64_tab[(v >> 18) & 0x3f];
  out[o++] = e_b64_tab[(v >> 12) & 0x3f];
  out[o++] = e_b64_tab[(v >> 6) & 0x3f];
  out[o++] = '=';
 }
 out[o] = '\0';
 return o;
}

/* e_clip_write_all - write the whole buffer to fd, retrying short writes.
 * Returns 0 on success, -1 if any write() fails. */
static int e_clip_write_all(int fd, const char *buf, int len)
{
 int off = 0;

 while (off < len)
 {
  ssize_t w = write(fd, buf + off, (size_t)(len - off));
  if (w < 0)
   return -1;
  off += (int)w;
 }
 return 0;
}

int e_clip_osc52_write(int fd, const char *utf8, int len)
{
 static const char head[] = "\033]52;c;";   /* ESC ] 52 ; c ;  (7 bytes) */
 char *b64, *seq;
 int b64cap, b64len, seqlen, rc;

 if (len < 0 || len > E_CLIP_OSC52_MAX)
  return -1;

 b64cap = 4 * ((len + 2) / 3) + 1;
 if (!(b64 = malloc((size_t)b64cap)))
  return -1;
 b64len = e_b64_encode((const unsigned char *)utf8, len, b64, b64cap);
 if (b64len < 0)
 {
  free(b64);
  return -1;
 }

 seqlen = 7 + b64len + 1;                     /* head + base64 + BEL */
 if (!(seq = malloc((size_t)seqlen)))
 {
  free(b64);
  return -1;
 }
 memcpy(seq, head, 7);
 memcpy(seq + 7, b64, (size_t)b64len);
 seq[7 + b64len] = '\a';                      /* BEL terminator */

 rc = e_clip_write_all(fd, seq, seqlen);

 free(seq);
 free(b64);
 return rc;
}
