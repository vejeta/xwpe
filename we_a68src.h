/* The source files of an Algol 68 program, and which of them a line is in.
 *
 * a68g shows the number and the text of the line it stopped on, never the
 * file.  A program can read other files ("PR read "util.a68" PR"), so the
 * same number names a line in each of them; the text tells them apart.
 */
#ifndef WE_A68SRC_H
#define WE_A68SRC_H

/* The most files one program is followed into. */
#define WPE_A68_FILES_MAX 64

typedef struct {
	char *path;             /* where the file lies, "." and ".." folded */
	char *text;             /* what it held when the program started */
} WpeA68File;

/* The program's own source first, then the files it reads. */
typedef struct {
	int n;
	WpeA68File file[WPE_A68_FILES_MAX];
} WpeA68Files;

/**
 * wpe_a68_text - What the file at @path holds, or NULL when it cannot be
 * read or is no source's size.  The caller frees it.
 */
char *wpe_a68_text(const char *path);

/**
 * wpe_a68_files_read - Read the program at @path and every file it reads,
 * and those they read in turn.
 *
 * What was in @s is freed.  A file that cannot be read is left out.
 */
void wpe_a68_files_read(WpeA68Files *s, const char *path);

/** wpe_a68_files_free - Forget the files. */
void wpe_a68_files_free(WpeA68Files *s);

/**
 * wpe_a68_line_is - Is line @line of @text the one a68g shows as @row?
 * @row: the source line as a68g wrote it, without its number.
 * @cut: a68g had no room for the whole line, so @row is its beginning.
 *
 * a68g writes a tab as blanks and a letter outside ASCII as "\c3\a9", so
 * neither blanks nor such letters are compared.
 */
int wpe_a68_line_is(const char *text, int line, const char *row, int cut);

/**
 * wpe_a68_is_first_unit - Is the place a68g stopped on the first unit of the
 * procedure it is in?
 * @text: the source file;
 * @head: a68g's words on the call: the row of the procedure's declaration,
 *        its number first, and the row that marks "(INT n) INT:" in it;
 * @line, @row, @col: the stop: its line, a68g's row and the column marked.
 *
 * A procedure's first unit runs once in a call, so a stop on it tells a call
 * that just began from one that goes on.  It is the one right after the
 * colon that ends the procedure's heading.  0 when that cannot be told.
 */
int wpe_a68_is_first_unit(const char *text, const char *head, int line,
                          const char *row, int col);

#endif
