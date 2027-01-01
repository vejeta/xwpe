/* we_lineend.h -- the one owner of a file's line endings.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Saving a file changes only the lines the user changed.  A buffer has one
   line-ending style, decided when its file is read and kept with it; a
   carriage return that is not part of a CR LF break is a byte of the text.
   A UTF-8 byte order mark that starts a file is its signature, not text: it
   is kept with the buffer and written back first by a save of the whole
   text.  Nothing but this owner turns file bytes into rows or rows into file
   bytes. */

#ifndef WE_LINEEND_H
#define WE_LINEEND_H

#include "we_buffer.h"

/* BUFFER.eol.  Zero is LF, so a buffer nobody set (Messages, help, the
   assistant's panes, the clipboard window) is LF. */
#define E_EOL_LF              0
#define E_EOL_CRLF            1

/* The letter of the bottom frame: A as it always was, D for CR LF. */
#define E_EOL_LETTER_LF       'A'
#define E_EOL_LETTER_CRLF     'D'
#define E_EOL_LETTER_COL      2    /* cells right of the frame's left corner */
#define E_EOL_LETTER_BOM      'B'  /* the file starts with a byte order mark */
#define E_EOL_BOM_COL         1    /* its cell: left of the style letter */

/* BUFFER.final_break.  Zero is NONE: a buffer nobody set records no break. */
#define E_FINAL_BREAK_NONE    0
#define E_FINAL_BREAK_HAD     1

/* How bytes become rows. */
typedef enum {
 E_EOL_KEEP,   /* a file to be written back as it was: rule 2, every CR kept as
                  text unless it is part of a CR LF break of an all-CRLF file */
 E_EOL_ROWS,   /* text the buffer's own rows made (e_eol_text with E_EOL_LF):
                  split on LF only, every CR kept; the exact inverse */
 E_EOL_NORMALIZE, /* text that never came from the buffer (a program's
                  output): a CR before an LF is part of the break, a CR
                  anywhere else is text */
 E_EOL_CLIPBOARD /* text another program copied, to be pasted as a block:
                  as E_EOL_NORMALIZE, and a line break that ends the text
                  is kept, as the empty row after it, which is where the
                  editor's own copy of whole lines ends its block */
} WpeEolPolicy;

/* What the bytes of a file said about themselves. */
typedef struct WpeEolInfo {
 int eol;          /* E_EOL_CRLF when every break is CR LF (and there is one), else E_EOL_LF */
 int final_break;  /* E_FINAL_BREAK_HAD: the last byte is a line break */
 int breaks;       /* how many line breaks: 0 means the file says nothing of a style */
 int mixed;        /* 1: CR LF and bare LF both occur */
 int lone_cr;      /* how many CR bytes are not before an LF */
 int nul;          /* how many NUL bytes were dropped (a row is a C string) */
 int bom;          /* E_BOM_HAD: the bytes began with the UTF-8 byte order mark,
                      which was kept out of the text */
} WpeEolInfo;

/* BUFFER.bom and WpeEolInfo.bom.  Zero is NONE: a buffer nobody set has no
   mark to write. */
#define E_BOM_NONE            0
#define E_BOM_HAD             1
/* The bytes of the UTF-8 byte order mark: enough of a file to tell whether
   it starts with one. */
#define E_EOL_SIGNATURE_BYTES 3

/* What a window does with a file's bytes it takes whole. */
typedef enum {
 E_EOL_FILE_SAVED,  /* it now shows exactly what the file holds: the
                       signature follows the bytes, mark or no mark */
 E_EOL_FILE_TAKEN   /* it takes them as a change of its own: a leading mark
                       is the signature, bytes without one keep the
                       signature the file was read with */
} WpeEolFileBytes;

STRING *e_eol_lines(const unsigned char *bytes, size_t n, WpeRowWidth w, WpeEolPolicy policy,
                    WpeEolInfo *info, int *count);
size_t  e_eol_normalize(char *out, const char *in, size_t len);
int     e_eol_replace_all(BUFFER *b, const char *text, WpeBufferStep step, WpeEolPolicy policy);
int     e_eol_replace_with_file(BUFFER *b, const char *bytes, WpeBufferStep step,
                                WpeEolPolicy policy, WpeEolFileBytes kind);
#define E_EOL_MAX_COLUMNS 0     /* rows as wide as the buffer's Max. Columns */
int     e_eol_append_text(BUFFER *b, const char *text, int skip_blank, int cols, WpeEolPolicy policy);
int     e_eol_append_rows(BUFFER *b, const char *text, WpeEolPolicy policy);
void    e_eol_nul_sentence(int count, char *buf, size_t size);
int     e_eol_read_file_into(FILE *fp, BUFFER *b, int x, int y, int manpage,
                             WpeEolInfo *info, POINT *end);
int     e_eol_read_bytes_into(const unsigned char *bytes, size_t n, BUFFER *b, int x, int y,
                              int manpage, WpeEolInfo *info, POINT *end);
size_t  e_eol_text(BUFFER *b, int ya, int xa, int ye, int xe, int eol, int keep_final,
                   char **out);
int     e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final);

/* A digest of bytes, taken from the pieces as they go to a file and never
   from the file afterwards.  Shared by the write owner (a window's digest of
   what it wrote) and the line-ending owner (which writes the rows). */
typedef struct {
 unsigned long hash;    /* WPE_BYTE_SUM_START, then h * 33 + byte for every byte */
 unsigned long bytes;   /* how many bytes went in */
 void        (*tick)(void *arg);  /* called by the row walk every E_EOL_TICK_ROWS rows, so a
                                     long write can look up from its work; NULL for none */
 void         *tick_arg;
} WpeByteSum;
/* How many rows the walk of a long write goes between two ticks. */
#define E_EOL_TICK_ROWS 64
#define WPE_BYTE_SUM_START 5381UL
#define WPE_BYTE_SUM_STEP  33UL

static inline void wpe_byte_sum_begin(WpeByteSum *s)
{
 s->hash = WPE_BYTE_SUM_START;
 s->bytes = 0;
 s->tick = NULL;
 s->tick_arg = NULL;
}

static inline void wpe_byte_sum_add(WpeByteSum *s, const unsigned char *p, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++)
  s->hash = s->hash * WPE_BYTE_SUM_STEP + p[i];
 s->bytes += (unsigned long)n;
}

/* The digest a window keeps: never 0, which says "no digest". */
static inline unsigned long wpe_byte_sum_value(const WpeByteSum *s)
{
 return(s->hash == 0 ? 1 : s->hash);
}

int     e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final,
                           WpeByteSum *sum);
int     e_eol_signed_text(int bom, const char *text, char **made);
size_t  e_eol_signature_len(const char *text);
int     e_eol_default(const ECNT *cn);
void    e_eol_set_default(ECNT *cn, int data_key);
int     e_eol_data_key(const ECNT *cn);
void    e_eol_buffer_fresh(BUFFER *b, const ECNT *cn);
void    e_eol_buffer_adopt(BUFFER *b, const ECNT *cn, const WpeEolInfo *info);
const char *e_eol_name(const BUFFER *b);
int     e_eol_frame_letter(const BUFFER *b);
size_t  e_eol_block_text(BUFFER *b, int ya, int xa, int ye, int xe, char **out);
char   *e_eol_buffer_text(BUFFER *b);
int     e_eol_other(const BUFFER *b);
int     e_eol_bom_letter(const BUFFER *b);
void    e_eol_bom_toggle(BUFFER *b);
int     e_eol_change(BUFFER *b, int eol);

#endif
