/* we_ai_toolread.h -- how a file or a kept result is shown to the model: by lines.
 *
 * The model reads a file or the rest of a long command result a window at a
 * time: numbered lines, a default number of them, a note that says how many
 * lines there are and what to ask for next.  It then asks for lines 201-260
 * instead of the whole file, and a file of three thousand lines costs the
 * window a few hundred lines, not the file.  This file is the one place that
 * parses such a request ("path:201-260") and cuts a text into that window;
 * read_file, read_files and read_result all go through it.
 *
 * Plain C over libc, so a unit test builds it alone.
 */
#ifndef WE_AI_TOOLREAD_H
#define WE_AI_TOOLREAD_H

#include <stddef.h>

/* How many numbered lines one read gives when the model names no range. */
#define WPE_AI_READ_LINES 200
/* The most bytes of one read's lines, so a few very long lines cannot fill the window. */
#define WPE_AI_READ_BYTES_MAX 32768
/* The most bytes of a file the editor holds to look for the lines asked for. */
#define WPE_AI_READ_SCAN_MAX (4 * 1024 * 1024)
/* The most files one read_files names. */
#define WPE_AI_READ_FILES_MAX 16

/* A request for lines: from..to, both 1-based and inclusive. */
typedef struct {
  int  given;   /* the model wrote a range                    */
  long from;    /* first line wanted (1 when none was given)  */
  long to;      /* last line wanted (0: as many as the default) */
} WpeToolRange;

/**
 * wpe_toolread_split - Split "path" or "path:from-to" into the path and the range.
 * @arg: the model's argument; @path/@sz: receive the path; @r: receives the range.
 *
 * Only a suffix that is exactly ":digits-digits" (or ":digits") is a range, so
 * a file whose name has a colon in it is still read by its name.  A range with
 * to below from is not a range: the whole text is the path, and the read then
 * says there is no such file.
 * Return: 0, or -1 when the path does not fit in @sz.
 */
int wpe_toolread_split(const char *arg, char *path, size_t sz, WpeToolRange *r);

/**
 * wpe_toolread_lines_in - How many lines a text has.
 * @text/@len: the bytes.
 * Return: the newlines, plus one when the last line has none; 0 for no bytes.
 */
long wpe_toolread_lines_in(const char *text, size_t len);

/**
 * wpe_toolread_format - Cut a text into the numbered lines the model asked for.
 * @text/@len: the bytes (they may be only the start of a longer file);
 * @complete: 1 when @text is all there is, 0 when more follows it;
 * @r: the range; @line_cap: the most lines to give; @byte_cap: the most bytes;
 * @more: the words that ask for more, as the model would type them ("read_file a.c"):
 * the note appends ":<next>-<last>" to it.
 *
 * What the user gets: a window of the text with the line numbers the editor
 * and the compiler use, and a closing note "(file has M lines; <more>:201-400
 * for more)" when the window did not reach the end, so the model neither takes
 * the start for the whole nor guesses a position.  A line longer than a row
 * can carry is shown as several rows, each but the last ending in
 * "...(line cut)", so a file that is one long line is read to its last byte.
 * Return: the malloc'd result, NULL when memory ran out.
 */
char *wpe_toolread_format(const char *text, size_t len, int complete, const WpeToolRange *r,
                          long line_cap, size_t byte_cap, const char *more);

/**
 * wpe_toolread_word - Take the first blank-separated word of an argument.
 * @arg: the argument; @word/@sz: receive the word; @rest: receives where the
 * text after the blanks that follow the word begins (inside @arg).
 * Return: 0 with a word, -1 when there is none or it does not fit in @sz.
 */
int wpe_toolread_word(const char *arg, char *word, size_t sz, const char **rest);

#endif
