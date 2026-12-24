/* we_ai_bits.c -- the permission bits many files had at one moment (we_ai_bits.h). */
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "we_ai_bits.h"
#include "we_ai_lines.h"
#include "we_fmt.h"

#define BITS_TWELVE     07777
#define BITS_CAP_FIRST  64
#define BITS_FIRST_LINE "xwpe bits 1"
#define BITS_LAST_LINE  "="

/** wpe_bits_free - Let go of the table. */
void wpe_bits_free(WpeBits *b)
{
 int i;

 for (i = 0; i < b->n; i++) free(b->file[i].path);
 free(b->file);
 memset(b, 0, sizeof *b);
}

/** bits_keep - Put a file into the table. */
static int bits_keep(WpeBits *b, const char *path, mode_t bits)
{
 char *own;

 if (b->n == b->cap) {
  int cap = b->cap ? b->cap * 2 : BITS_CAP_FIRST;
  WpeBitsFile *grown = realloc(b->file, (size_t)cap * sizeof *grown);

  if (!grown) return -1;
  b->file = grown;
  b->cap = cap;
 }
 own = strdup(path);
 if (!own) return -1;
 b->file[b->n].path = own;
 b->file[b->n++].bits = bits & BITS_TWELVE;
 return 0;
}

/** wpe_bits_add - Note the bits of one file (we_ai_bits.h). */
int wpe_bits_add(WpeBits *b, const char *path, mode_t bits)
{
 if (bits_keep(b, path, bits) != 0) return -1;
 b->looked++;
 return 0;
}

/** bits_by_name - The order of the table. */
static int bits_by_name(const void *a, const void *b)
{
 return strcmp(((const WpeBitsFile *)a)->path, ((const WpeBitsFile *)b)->path);
}

/** bits_most_common - The bits most files have; of two as common the smaller, so the same files give the same text. */
static mode_t bits_most_common(const WpeBits *b)
{
 long *count = calloc(BITS_TWELVE + 1, sizeof *count);
 mode_t best = 0, m;
 int i;

 if (!count) return b->n > 0 ? b->file[0].bits : 0;
 for (i = 0; i < b->n; i++) count[b->file[i].bits]++;
 for (m = 1; m <= BITS_TWELVE; m++) if (count[m] > count[best]) best = m;
 free(count);
 return best;
}

/** wpe_bits_settle - Keep the common bits once (we_ai_bits.h). */
void wpe_bits_settle(WpeBits *b)
{
 int i, n = 0;

 b->common = bits_most_common(b);
 for (i = 0; i < b->n; i++) {
  if (b->file[i].bits == b->common) free(b->file[i].path);
  else b->file[n++] = b->file[i];
 }
 b->n = n;
 if (n > 1) qsort(b->file, (size_t)n, sizeof *b->file, bits_by_name);
 b->settled = 1;
}

/** wpe_bits_of - The bits a file had (we_ai_bits.h). */
int wpe_bits_of(const WpeBits *b, const char *path, mode_t *bits)
{
 WpeBitsFile key;
 const WpeBitsFile *found;

 if (!b->settled || b->cut || b->looked == 0) return 0;
 key.path = (char *)path;
 key.bits = 0;
 found = b->n > 0 ? bsearch(&key, b->file, (size_t)b->n, sizeof *b->file, bits_by_name) : NULL;
 *bits = found ? found->bits : b->common;
 return 1;
}

/** wpe_bits_text - The table as text (we_ai_bits.h). */
char *wpe_bits_text(const WpeBits *b)
{
 WpeFmtText t;
 int i;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, BITS_FIRST_LINE "\nc");
 wpe_line_add_number(&t, b->common);
 wpe_line_add_number(&t, b->looked);
 wpe_line_add_number(&t, b->cut);
 wpe_fmt_add(&t, "\n");
 for (i = 0; i < b->n; i++) {
  wpe_fmt_add(&t, "f");
  wpe_line_add_number(&t, b->file[i].bits);
  wpe_line_add_word(&t, b->file[i].path);
  wpe_fmt_add(&t, "\n");
 }
 wpe_fmt_add(&t, BITS_LAST_LINE "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/** bits_take_line - One line behind the first: the common bits, or a file. */
static int bits_take_line(WpeBits *b, const char *line, const char *root, const char *as)
{
 WpeLine l;
 int rc = -1;

 if (wpe_line_begin(&l, root, as, line) == 0) {
  const char *letter = wpe_line_word(&l);

  if (strcmp(letter, "c") == 0 && !b->settled) {
   b->common = (mode_t)wpe_line_number(&l, 0, BITS_TWELVE);
   b->looked = (long)wpe_line_number(&l, 0, LONG_MAX);
   b->cut = (int)wpe_line_number(&l, 0, 1);
   b->settled = 1;
   if (wpe_line_whole(&l)) rc = 0;
  } else if (strcmp(letter, "f") == 0 && b->settled) {
   mode_t bits = (mode_t)wpe_line_number(&l, 0, BITS_TWELVE);
   const char *path = wpe_line_path(&l);

   if (wpe_line_whole(&l)) rc = bits_keep(b, path, bits);
  }
 }
 wpe_line_end(&l);
 return rc;
}

/** wpe_bits_read - The table from its text (we_ai_bits.h). */
int wpe_bits_read(WpeBits *b, const char *text, const char *root, const char *as)
{
 char *own = strdup(text), *line, *next;
 int at = 0, rc = -1;

 memset(b, 0, sizeof *b);
 for (line = own; line && *line; line = next, at++) {
  next = strchr(line, '\n');
  if (!next) break;                         /* a line that was cut: the text is not whole */
  *next++ = '\0';
  if (at == 0) {
   if (strcmp(line, BITS_FIRST_LINE) != 0) break;
  } else if (strcmp(line, BITS_LAST_LINE) == 0) {
   rc = b->settled && !*next ? 0 : -1;
   break;
  } else if (bits_take_line(b, line, root, as) != 0) break;
 }
 free(own);
 if (rc != 0) wpe_bits_free(b);
 else if (b->n > 1) qsort(b->file, (size_t)b->n, sizeof *b->file, bits_by_name);
 return rc;
}
