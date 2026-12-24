/* we_ai_bits.h -- the permission bits many files had at one moment.

   The checkpoint of a run looks at every file git tracks, and the review asks for each what its bits were.
   Nearly all of them have the same bits, so those are kept once, and by name only the files that differ: a
   project of a hundred thousand files is a few lines.

   A file that is not in the table had the common bits.  So the table answers only for names that were in the
   list it was made from, and its caller asks for no other.

   The text is one line for the common bits and how many files were looked at, and one for each other file.  It
   is foreign to its reader, as every line of the checkpoint's folder is.

   Plain C with the lines and the format owner, so a unit test links it with nothing of the editor. */
#ifndef WE_AI_BITS_H
#define WE_AI_BITS_H

#include <sys/types.h>

typedef struct {
 char  *path;
 mode_t bits;
} WpeBitsFile;

typedef struct {
 WpeBitsFile *file;      /* while files are added, all of them; once it is settled those that differ, by name */
 int          n, cap;
 long         looked;    /* how many files were looked at */
 mode_t       common;    /* the bits of every other file */
 int          settled;
 int          cut;       /* not every file was looked at: the review says so */
} WpeBits;

/** wpe_bits_add - Note the twelve bits of one file.  Return: 0, or -1 out of memory. */
int wpe_bits_add(WpeBits *b, const char *path, mode_t bits);

/** wpe_bits_settle - Every file was added: keep the most common bits once and the others by name. */
void wpe_bits_settle(WpeBits *b);

/** wpe_bits_of - The bits a file of the list had.  Return: 1 with @bits, 0 when nothing was looked at or it was cut. */
int wpe_bits_of(const WpeBits *b, const char *path, mode_t *bits);

/** wpe_bits_text - The table as text, malloc'd, NULL out of memory. */
char *wpe_bits_text(const WpeBits *b);

/**
 * wpe_bits_read - The table from its text.
 * @b: receives it; free it with wpe_bits_free.  @root/@as: the workspace, and the other name it was opened by, or NULL.
 * Return: 0, or -1 when the text is not whole or names a file outside the workspace (@b is then empty).
 */
int wpe_bits_read(WpeBits *b, const char *text, const char *root, const char *as);

void wpe_bits_free(WpeBits *b);

#endif /* WE_AI_BITS_H */
