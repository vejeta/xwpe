/* test_lineend.c -- unit test for the owner of a file's line endings
 * (we_lineend.c) on the buffer's owner (we_buffer.c).  The editor's side of
 * the buffer's seam is played by the recorders below.  Always runs.
 *
 * What the user would see go wrong if a rule broke: a CRLF file saved with
 * LF or an LF file saved with CRLF, a line the user never touched rewritten
 * because another line of the file had a carriage return, a stray carriage
 * return deleted from the text, a file that gains or loses its last line
 * break unasked, two lines merged by a NUL byte, a long line cut where its
 * carriage return was, text the buffer made coming back changed from a
 * whole-text replace.
 */
/* @scenario SC-line-endings-17 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "../we_buffer.h"
#include "../we_lineend.h"
#include "../we_rowread.h"
#include <locale.h>

#define WIDTH   80
/* A row @n cells wide with tab stops eight apart. */
#define COLS(n) ((WpeRowWidth){.cols = (n), .tabn = 8})

/* The wrap rule counts the cells a row is drawn in, not its bytes. */
static int cells_cut(const char *text, int cols)
{
 return(e_buffer_wrap_cut((const unsigned char *) text, (int) strlen(text), COLS(cols)));
}
#define ROWS_MAX 16

static int fails;

static void chk(const char *what, int got, int want)
{
 if (got != want) {
  printf("FAIL: %s: got %d want %d\n", what, got, want);
  fails++;
 }
}

/* ---- the editor's side of the buffer's seam, as no-ops ---- */

void wpe_buffer_syntax_changed(BUFFER *b, int y) { (void) b; (void) y; }

void wpe_buffer_lines_moved(BUFFER *b, int y, int n_del, int n_ins,
                            int line_delta, const int *rows_removed, int n_removed,
                            const int *rows_added, int n_added)
{
 (void) b; (void) y; (void) n_del; (void) n_ins; (void) rows_removed;
 (void) n_removed; (void) rows_added; (void) n_added;
}

void wpe_buffer_say_nomem(BUFFER *b, const char *what)
{
 (void) b;
 printf("FAIL: refused for memory: %s\n", what);
 fails++;
}

void wpe_buffer_say_shape(BUFFER *b, const char *what) { (void) b; (void) what; }
void wpe_buffer_say_undo(BUFFER *b, int why) { (void) b; (void) why; }
/* The asks of a long work, counted; the user stops it at the ask numbered stop_at. */
static int work_asks, work_stop_at;
int wpe_buffer_work_stop(void)
{
 work_asks++;
 return(work_stop_at > 0 && work_asks >= work_stop_at);
}
int wpe_buffer_work_finish(void) { return 0; }
void wpe_buffer_say_partial(BUFFER *b) { (void) b; }
void wpe_buffer_say_read_only(BUFFER *b) { (void) b; }
int wpe_buffer_replay_kind(BUFFER *b, SCHIRM *s, Undo *rec)
{
 (void) b; (void) s; (void) rec;
 return(E_BUFFER_OK);
}
void wpe_buffer_replay_on_shell(BUFFER *shell, SCHIRM *s, const Undo *rec, int y0)
{
 (void) shell; (void) s; (void) rec; (void) y0;
}
void wpe_buffer_trace(const char *fmt, ...) { (void) fmt; }

/* ---- helpers ---- */

/* An editor whose options file set nothing: new files are LF. */
static ECNT no_options;

/* A buffer holding the lines of @bytes as a file read into a fresh window,
   with what the reader found in @info. */
static BUFFER *read_bytes(const char *bytes, size_t n, int mx_x, WpeEolInfo *info)
{
 BUFFER *b = calloc(1, sizeof(BUFFER));
 FILE *fp = tmpfile();
 POINT end;

 e_buffer_init(b, NULL, NULL, mx_x, E_BUFFER_NO_HISTORY);
 if (n > 0)
  fwrite(bytes, 1, n, fp);
 rewind(fp);
 chk("the file is read", e_eol_read_file_into(fp, b, 0, 0, 0, info, &end), E_BUFFER_OK);
 fclose(fp);
 /* as a window does: the fresh empty line the reader pushed to the end goes */
 if (b->mxlines > 1 && b->bf[b->mxlines - 1].s[0] == '\0')
  e_buffer_delete_lines(b, b->mxlines - 1, 1, E_BUFFER_STEP_COVERED);
 e_eol_buffer_adopt(b, &no_options, info);
 return(b);
}

/* What Save's file writer puts into a file for a range of the buffer. */
static char *write_range(BUFFER *b, int ya, int xa, int ye, int xe, int keep_final, size_t *n)
{
 FILE *fp = tmpfile();
 long len;
 char *out;

 chk("the range is written", e_eol_write(fp, b, ya, xa, ye, xe, keep_final), 0);
 len = ftell(fp);
 rewind(fp);
 out = malloc((size_t) len + 1);
 *n = fread(out, 1, (size_t) len, fp);
 out[*n] = '\0';
 fclose(fp);
 return(out);
}

/* What a save of the whole buffer writes. */
static char *written(BUFFER *b, int keep_final, size_t *n)
{
 return(write_range(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), keep_final, n));
}

static void chk_bytes(const char *what, const char *got, size_t gn, const char *want, size_t wn)
{
 if (gn != wn || memcmp(got, want, wn) != 0) {
  size_t i;

  printf("FAIL: %s: got %zu bytes \"", what, gn);
  for (i = 0; i < gn; i++)
   printf(got[i] >= 32 && got[i] < 127 ? "%c" : "\\x%02x", (unsigned char) got[i]);
  printf("\" want \"");
  for (i = 0; i < wn; i++)
   printf(want[i] >= 32 && want[i] < 127 ? "%c" : "\\x%02x", (unsigned char) want[i]);
  printf("\"\n");
  fails++;
 }
}

static void free_buffer(BUFFER *b)
{
 e_buffer_lines_free(b->bf, b->mxlines);
 free(b);
}

#define LIT(s)  (s), (sizeof(s) - 1)

/* A file read and written back with the final break as it was: the bytes
   are the bytes, the style and the final break are what the file said. */
static void round_trip(const char *what, const char *bytes, size_t n, int eol, int final_break,
                       int breaks)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(bytes, n, WIDTH, &info);
 size_t wn;
 char *out = written(b, 1, &wn);

 chk(what, b->eol, eol);
 chk(what, b->final_break, final_break);
 chk(what, info.breaks, breaks);
 chk_bytes(what, out, wn, bytes, n);
 free(out);
 free_buffer(b);
}

/* A row may be longer than the width the buffer has now, as a compiler's
   line in Messages is: the file gets all of it and the break behind it. */
static void a_row_longer_than_the_width_is_written_whole(void)
{
 char want[300 + sizeof "\nnext\n"];
 WpeEolInfo info;
 BUFFER *b;
 size_t wn, tn;
 char *out, *text = NULL;

 memset(want, 'x', 300);
 memcpy(want + 300, "\nnext\n", sizeof "\nnext\n");
 b = read_bytes(want, strlen(want), 400, &info);
 b->mx.x = 40;
 out = written(b, 1, &wn);
 chk_bytes("a long row, saved", out, wn, want, strlen(want));
 tn = e_eol_text(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), E_EOL_LF, 1, &text);
 chk_bytes("a long row, as text", text, tn, want, strlen(want));
 free(text);
 free(out);
 free_buffer(b);
}

/* ---- cases ---- */

static void test_styles_and_round_trips(void)
{
 round_trip("crlf file", LIT("a\r\nb\r\n"), E_EOL_CRLF, E_FINAL_BREAK_HAD, 2);
 round_trip("lf file", LIT("a\nb\n"), E_EOL_LF, E_FINAL_BREAK_HAD, 2);
 round_trip("mixed file", LIT("a\r\nb\nc\r\n"), E_EOL_LF, E_FINAL_BREAK_HAD, 3);
 round_trip("lone cr", LIT("a\rb\n"), E_EOL_LF, E_FINAL_BREAK_HAD, 1);
 round_trip("crlf without a final break", LIT("a\r\nb"), E_EOL_CRLF, E_FINAL_BREAK_NONE, 1);
 round_trip("lf without a final break", LIT("a\nb"), E_EOL_LF, E_FINAL_BREAK_NONE, 1);
 round_trip("empty file", "", 0, E_EOL_LF, E_FINAL_BREAK_NONE, 0);
 round_trip("one line, no break", LIT("abc"), E_EOL_LF, E_FINAL_BREAK_NONE, 0);
 round_trip("cr cr lf", LIT("a\r\r\nb\r\n"), E_EOL_CRLF, E_FINAL_BREAK_HAD, 2);
 round_trip("cr at the end of an lf file", LIT("a\nb\r"), E_EOL_LF, E_FINAL_BREAK_NONE, 1);
 round_trip("a byte order mark stays", LIT("\xef\xbb\xbf" "a\r\nb\r\n"), E_EOL_CRLF,
            E_FINAL_BREAK_HAD, 2);
 round_trip("blank lines", LIT("\r\n\r\na\r\n"), E_EOL_CRLF, E_FINAL_BREAK_HAD, 3);
}

static void test_the_carriage_return_is_text_in_an_lf_file(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("a\r\nb\nc\r\n"), WIDTH, &info);

 chk("a mixed file is LF", info.eol, E_EOL_LF);
 chk("a mixed file says so", info.mixed, 1);
 chk("row 0 keeps its carriage return", b->bf[0].len, 2);
 chk("row 0 byte", b->bf[0].s[1], '\r');
 chk("row 1 has none", b->bf[1].len, 1);
 free_buffer(b);

 b = read_bytes(LIT("a\rb\n"), WIDTH, &info);
 chk("a lone carriage return is counted", info.lone_cr, 1);
 chk("one row", b->mxlines, 1);
 chk("the row is a^Mb", b->bf[0].len, 3);
 free_buffer(b);
}

static void test_the_final_break_is_kept_or_added(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("a\r\nb"), WIDTH, &info);
 size_t n;
 char *out;

 out = written(b, 0, &n);
 chk_bytes("a save adds the final break", out, n, LIT("a\r\nb\r\n"));
 free(out);
 out = written(b, 1, &n);
 chk_bytes("a save that keeps the file's ending", out, n, LIT("a\r\nb"));
 free(out);
 free_buffer(b);

 b = read_bytes("", 0, WIDTH, &info);
 out = written(b, 0, &n);
 chk_bytes("an empty file saved the old way is one line", out, n, LIT("\n"));
 free(out);
 out = written(b, 1, &n);
 chk_bytes("an empty file stays empty when the ending is kept", out, n, "", 0);
 free(out);
 free_buffer(b);
}

static void test_an_empty_or_unbroken_file_takes_the_default(void)
{
 ECNT cn;
 WpeEolInfo info;
 BUFFER *b;

 memset(&cn, 0, sizeof(cn));
 e_eol_set_default(&cn, 109);
 chk("Data 109 is CRLF", e_eol_default(&cn), E_EOL_CRLF);
 chk("Data 109 is written back as 109", e_eol_data_key(&cn), 109);

 b = read_bytes("", 0, WIDTH, &info);
 e_eol_buffer_adopt(b, &cn, &info);
 chk("an empty file takes the default", b->eol, E_EOL_CRLF);
 free_buffer(b);

 b = read_bytes(LIT("one line"), WIDTH, &info);
 e_eol_buffer_adopt(b, &cn, &info);
 chk("a file with no break takes the default", b->eol, E_EOL_CRLF);
 free_buffer(b);

 b = read_bytes(LIT("a\nb\n"), WIDTH, &info);
 e_eol_buffer_adopt(b, &cn, &info);
 chk("a file with breaks keeps its own", b->eol, E_EOL_LF);
 free_buffer(b);

 b = read_bytes(LIT("a\r\n"), WIDTH, &info);
 e_eol_set_default(&cn, 110);
 e_eol_buffer_adopt(b, &cn, &info);
 chk("a CRLF file keeps its own against an LF default", b->eol, E_EOL_CRLF);
 free_buffer(b);

 /* the key is a style, never a window kind: nothing but 109 is CRLF */
 e_eol_set_default(&cn, 70);
 chk("Data 70 is LF", e_eol_default(&cn), E_EOL_LF);
 chk("Data 70 is written back as 110", e_eol_data_key(&cn), 110);
 e_eol_set_default(&cn, 0);
 chk("Data 0 is LF", e_eol_default(&cn), E_EOL_LF);
 e_eol_set_default(&cn, 68);
 chk("Data 68 is LF", e_eol_default(&cn), E_EOL_LF);
 memset(&cn, 0, sizeof(cn));
 chk("a zeroed editor is LF", e_eol_default(&cn), E_EOL_LF);
}

static void test_zero_values_are_lf_with_no_break(void)
{
 BUFFER b;

 memset(&b, 0, sizeof(b));
 chk("a buffer nobody set is LF", b.eol, E_EOL_LF);
 chk("a buffer nobody set has recorded no break", b.final_break, E_FINAL_BREAK_NONE);
 chk("LF is zero", E_EOL_LF, 0);
 chk("no final break is zero", E_FINAL_BREAK_NONE, 0);
}

static void test_a_nul_byte_loses_nothing_but_itself(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("a\0b\nc\n"), WIDTH, &info);
 size_t n;
 char *out = written(b, 1, &n);

 chk("the NUL is counted", info.nul, 1);
 chk("two lines, none merged", b->mxlines, 2);
 chk_bytes("the rest of the row and its break survive", out, n, LIT("ab\nc\n"));
 free(out);
 free_buffer(b);

 b = read_bytes(LIT("a\0b\r\nc\r\n"), WIDTH, &info);
 out = written(b, 1, &n);
 chk_bytes("the same in a CRLF file", out, n, LIT("ab\r\nc\r\n"));
 free(out);
 free_buffer(b);
}

static void test_a_long_line_is_cut_before_its_break(void)
{
 char bytes[256];
 WpeEolInfo info;
 BUFFER *b;
 size_t n, i;
 char *out;

 for (i = 0; i < 200; i++)
  bytes[i] = 'a';
 memcpy(bytes + 200, "\r\nb\r\n", 5);
 n = 205;
 b = read_bytes(bytes, n, WIDTH, &info);
 chk("a CRLF line is the same however long", info.eol, E_EOL_CRLF);
 chk("it is wrapped into rows", b->mxlines > 2, 1);
 chk("no row holds a carriage return", b->bf[0].s[b->bf[0].len - 1], 'a');
 out = written(b, 1, &i);
 chk_bytes("and written back as one line", out, i, bytes, n);
 free(out);
 free_buffer(b);

 memcpy(bytes + 200, "\r\nb\n", 4);
 n = 204;
 b = read_bytes(bytes, n, WIDTH, &info);
 chk("an LF file is LF", info.eol, E_EOL_LF);
 out = written(b, 1, &i);
 chk_bytes("a carriage return at a wrap stays text", out, i, bytes, n);
 free(out);
 free_buffer(b);
}

/* One line of several blocks and no line break is asked about between its
   blocks, and a stop there leaves the buffer as it was. */
#define LONG_LINE_BYTES (5 * 65536)
static void test_one_very_long_line_can_be_stopped(void)
{
 unsigned char *bytes = malloc(LONG_LINE_BYTES);
 WpeEolInfo info;
 POINT end;
 BUFFER *b = calloc(1, sizeof(BUFFER));

 memset(bytes, 'a', LONG_LINE_BYTES);
 e_buffer_init(b, NULL, NULL, WIDTH, E_BUFFER_NO_HISTORY);
 work_asks = 0;
 work_stop_at = 0;
 chk("the line is read", e_eol_read_bytes_into(bytes, LONG_LINE_BYTES, b, 0, 0, 0, &info, &end),
     E_BUFFER_OK);
 chk("it was asked about between its blocks, once for the last look too", work_asks >= 5, 1);
 free_buffer(b);

 b = calloc(1, sizeof(BUFFER));
 e_buffer_init(b, NULL, NULL, WIDTH, E_BUFFER_NO_HISTORY);
 work_asks = 0;
 work_stop_at = 2;
 chk("a stop inside the line", e_eol_read_bytes_into(bytes, LONG_LINE_BYTES, b, 0, 0, 0, &info, &end),
     E_BUFFER_STOPPED);
 chk("leaves the buffer as it was", b->mxlines, 1);
 chk("and no text", b->bf[0].len, 0);
 work_stop_at = 0;
 free_buffer(b);
 free(bytes);
}

/* Rows the buffer made, as text, read back by E_EOL_ROWS: the same rows. */
static void rows_round_trip(const char *what, const char *bytes, size_t n, int width)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(bytes, n, width, &info);
 char *text;
 size_t tn;
 STRING *rows;
 int count, y;

 tn = e_eol_text(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), E_EOL_LF, 0, &text);
 rows = e_eol_lines((const unsigned char *) text, tn, COLS(width), E_EOL_ROWS, NULL, &count);
 chk(what, count, b->mxlines);
 for (y = 0; y < count && y < b->mxlines; y++) {
  if (rows[y].len != b->bf[y].len ||
      memcmp(rows[y].s, b->bf[y].s, (size_t) b->bf[y].len) != 0 ||
      rows[y].s[rows[y].len] != b->bf[y].s[b->bf[y].len]) {
   printf("FAIL: %s: row %d differs\n", what, y);
   fails++;
  }
 }
 e_buffer_lines_free(rows, count);
 free(text);
 free_buffer(b);
}

static void test_text_the_buffer_made_goes_back_as_it_was(void)
{
 char wide[300];
 size_t i;

 rows_round_trip("a file", LIT("a\nb\n"), WIDTH);
 rows_round_trip("a carriage return at a row's end", LIT("a\r\nb\nc\r\n"), WIDTH);
 rows_round_trip("a lone carriage return", LIT("a\rb\n"), WIDTH);
 rows_round_trip("a carriage return at the buffer's end", LIT("a\nb\r"), WIDTH);
 rows_round_trip("a CRLF file, whose rows hold no carriage return", LIT("a\r\nb\r\n"), WIDTH);
 rows_round_trip("a blank line", LIT("a\n\nb\n"), WIDTH);
 for (i = 0; i < 200; i++)
  wide[i] = (i % 7 == 6) ? ' ' : 'x';
 memcpy(wide + 200, "\nend\n", 5);
 rows_round_trip("a wrapped line", wide, 205, 40);
}

static void test_the_rows_policy_splits_on_lf_only(void)
{
 int count;
 STRING *rows = e_eol_lines((const unsigned char *) "a\r\nb\rc", 6, COLS(WIDTH), E_EOL_ROWS, NULL,
                            &count);

 chk("two rows", count, 2);
 chk("row 0 keeps its CR", rows[0].len, 2);
 chk("row 1 keeps its lone CR", rows[1].len, 3);
 e_buffer_lines_free(rows, count);
 rows = e_eol_lines((const unsigned char *) "", 0, COLS(WIDTH), E_EOL_ROWS, NULL, &count);
 chk("empty text has no row", count, 0);
}

static void test_the_buffer_remembers_the_nul_bytes_the_reader_left_out(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("a\0b\0c\nd\n"), WIDTH, &info);
 char line[E_NUL_SAY_MAX];

 chk("the reader counts them", info.nul, 2);
 chk("the buffer keeps the count for the first Save", b->nul_dropped, 2);
 e_eol_nul_sentence(b->nul_dropped, line, sizeof line);
 chk("the sentence says how many", strcmp(line, "2 NUL bytes of the file were left out "
                                                 "when they were read"), 0);
 e_eol_nul_sentence(1, line, sizeof line);
 chk("and the singular", strcmp(line, "1 NUL byte of the file was left out when it was read"), 0);
 free_buffer(b);
 b = read_bytes(LIT("a\nb\n"), WIDTH, &info);
 chk("a file without any records none", b->nul_dropped, 0);
 free_buffer(b);
}

static void test_the_normalize_policy_reads_a_cr_lf_as_one_break(void)
{
 int count;
 STRING *rows = e_eol_lines((const unsigned char *) "a\r\nb\rc\r\n", 8, COLS(WIDTH), E_EOL_NORMALIZE,
                            NULL, &count);
 char buf[16];
 size_t n;

 chk("two rows", count, 2);
 chk("row 0 has no carriage return", rows[0].len, 1);
 chk("row 1 keeps its lone carriage return", rows[1].len, 3);
 chk("row 1 is b CR c", memcmp(rows[1].s, "b\rc", 3), 0);
 e_buffer_lines_free(rows, count);

 n = e_eol_normalize(buf, "x\r\ny\rz\r", 7);
 chk_bytes("a CR before an LF goes, the others stay", buf, n, LIT("x\ny\rz\r"));
 memcpy(buf, "x\r\r\ny\r\n", 8);
 n = e_eol_normalize(buf, buf, 7);
 chk_bytes("in place, and only the CR next to the LF goes", buf, n, LIT("x\r\ny\n"));
 n = e_eol_normalize(buf, "", 0);
 chk("empty text", (int) n, 0);
}

static void test_the_clipboard_policy_keeps_the_last_break_as_an_empty_row(void)
{
 static const struct { const char *text; int rows; } cases[] = {
  { "a\nb\n", 3 }, { "a\nb", 2 }, { "a\r\nb\r\n", 3 }, { "\n", 2 }, { "a\n\n", 3 }, { "", 0 }
 };
 size_t i;

 for (i = 0; i < sizeof cases / sizeof cases[0]; i++)
 {
  int count;
  STRING *rows = e_eol_lines((const unsigned char *) cases[i].text, strlen(cases[i].text), COLS(WIDTH),
                             E_EOL_CLIPBOARD, NULL, &count);

  chk(cases[i].text, count, cases[i].rows);
  if (count > 0)
   chk("the last row of a text with a final break is empty",
       rows[count - 1].len == 0, cases[i].text[strlen(cases[i].text) - 1] == '\n');
  e_buffer_lines_free(rows, count);
 }
}

static void test_appended_program_output_has_no_carriage_returns(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("first\n"), WIDTH, &info);
 int before = b->mxlines;

 chk("the text is appended",
     e_eol_append_text(b, "one\r\n\r\ntwo\r\n", 1, E_EOL_MAX_COLUMNS, E_EOL_NORMALIZE), E_BUFFER_OK);
 chk("two rows were added, the blank one left out", b->mxlines, before + 2);
 chk("the first has no carriage return", b->bf[before].len, 3);
 chk("nor the second", b->bf[before + 1].len, 3);
 free_buffer(b);
}

static void test_appended_text_wraps_where_the_window_ends(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("first\n"), WIDTH, &info);
 int before = b->mxlines;

 chk("the text is appended",
     e_eol_append_text(b, "one two three\n", 1, 8, E_EOL_NORMALIZE), E_BUFFER_OK);
 chk("it takes two rows of a window of 8 cells", b->mxlines, before + 2);
 chk("both are one line", wpe_line_last_row(b, before), before + 1);
 chk("a window wider than Max. Columns",
     e_eol_append_text(b, "one two three\n", 1, WIDTH + 1, E_EOL_NORMALIZE), E_BUFFER_OK);
 chk("has one row", b->mxlines, before + 3);
 free_buffer(b);
}

/* A compiler's row, two lines of the editor's own and a row of a program, in
   a window that gets narrow and wide again. */
static void test_the_editors_lines_wrap_again_at_another_width(void)
{
 WpeEolInfo info;
 WpeRowMap map;
 BUFFER *b = read_bytes(LIT("f.c:1: wide error\n"), WIDTH, &info);
 int said = b->mxlines, program;

 e_eol_append_text(b, "one two three\nfour five six\n", 1, E_EOL_MAX_COLUMNS, E_EOL_NORMALIZE);
 e_buffer_view_reflows(b, said);
 program = b->mxlines;
 e_eol_append_rows(b, "nine ten eleven\n", E_EOL_NORMALIZE);
 b->b.y = said + 1;
 b->b.x = 10;                                       /* on the s of six */
 chk("rows change in a window of 8 cells", e_buffer_view_rewrap(b, 8, &map), 1);
 chk("the two lines take two rows each", b->mxlines, program + 3);
 chk("the compiler's row is as it was", b->bf[0].len, 17);
 chk("the program's too", b->bf[program + 2].len, 15);
 chk("the second line begins two rows down", e_buffer_row_followed(&map, said + 1), said + 2);
 chk("the program's row is followed", e_buffer_row_followed(&map, program), program + 2);
 chk("a number that names no row stays", e_buffer_row_followed(&map, -1), -1);
 chk("the cursor is on its letter", wpe_row_byte(b, b->b.y, b->b.x), 's');
 chk("on the row that holds it now", b->b.y, said + 3);
 free(map.to);
 chk("the same width changes nothing", e_buffer_view_rewrap(b, 8, &map), 0);
 chk("a wide window joins them again", e_buffer_view_rewrap(b, WIDTH, &map), 1);
 chk("in the rows they had", b->mxlines, program + 1);
 chk("the second row of a line goes to its first", e_buffer_row_followed(&map, said + 3), said + 1);
 chk("the cursor is where it was", b->b.x, 10);
 free(map.to);
 free_buffer(b);
}

#define SAID_TIMES 12                 /* rows enough that every array of a wrap has to grow */
#define REFUSALS_MOST 2000

/* Messages after a build that said much: rows of a program stand between the
   editor's lines, above them and under them. */
static BUFFER *view_with_rows_of_both(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("f.c:1: wide error\n"), WIDTH, &info);
 int i, said;

 for (i = 0; i < SAID_TIMES; i++)
 {
  said = b->mxlines;
  e_eol_append_text(b, "one two three\n\nfour five six\n", i % 2, E_EOL_MAX_COLUMNS, E_EOL_NORMALIZE);
  e_buffer_view_reflows(b, said);
  e_eol_append_rows(b, "nine ten eleven\n", E_EOL_NORMALIZE);
 }
 b->b.y = b->mxlines / 2;
 b->b.x = 1;
 return(b);
}

/* The bytes, line breaks and marks of every row of @b and the cursor, as one number. */
static unsigned view_sum(const BUFFER *b)
{
 unsigned sum = (unsigned)(b->b.y * 31 + b->b.x);
 int y, x;

 for (y = 0; y < b->mxlines; y++)
 {
  for (x = 0; x <= b->bf[y].len; x++)
   sum = sum * 16777619u ^ b->bf[y].s[x];
  sum = sum * 16777619u ^ (unsigned)b->bf[y].reflows ^ 0x100u;
 }
 return(sum);
}

/* How many marks of @b are neither 0 nor 1. */
static int marks_that_are_none(const BUFFER *b)
{
 int y, n = 0;

 for (y = 0; y < b->mxlines; y++)
  n += b->bf[y].reflows != 0 && b->bf[y].reflows != 1;
 return(n);
}

/* Memory is refused from the nth allocation of a wrap on, for every n: the
   view is as it was each time, and with memory it wraps. */
static void test_a_wrap_refused_at_any_allocation_leaves_the_view(void)
{
 WpeRowMap map;
 BUFFER *b = view_with_rows_of_both();
 unsigned before = view_sum(b);
 int n, r = E_BUFFER_NOMEM, rows = b->mxlines, kept_as_it_was = 1, maps_empty = 1;

 for (n = 1; n < REFUSALS_MOST && r == E_BUFFER_NOMEM; n++)
 {
  e_buffer_test_fail_allocs(n);
  r = e_buffer_view_rewrap(b, 8, &map);
  e_buffer_test_fail_allocs(0);
  if (r != E_BUFFER_NOMEM)
   break;
  kept_as_it_was = kept_as_it_was && view_sum(b) == before && b->mxlines == rows;
  maps_empty = maps_empty && map.to == NULL;
 }
 chk("many allocations were refused", n > SAID_TIMES, 1);
 chk("the view is as it was after each", kept_as_it_was, 1);
 chk("and no map is left to free", maps_empty, 1);
 chk("with memory the lines wrap", r, 1);
 free(map.to);
 chk("the rows that stand are let go", e_buffer_view_rewrap(b, 8, &map), 0);
 chk("wide again", e_buffer_view_rewrap(b, WIDTH, &map), 1);
 free(map.to);
 chk("the rows are there", b->mxlines, rows);
 chk("every mark is one", marks_that_are_none(b), 0);
 free_buffer(b);
}

/* A said line that is split, joined, copied, written anew or taken out has
   rows with a mark that is set, and the next wrap frees each row once. */
static void test_lines_changed_after_they_were_said_wrap_again(void)
{
 WpeRowMap map;
 BUFFER *b = view_with_rows_of_both();

 chk("narrow", e_buffer_view_rewrap(b, 8, &map), 1);
 free(map.to);
 chk("a line is split", e_buffer_split_line(b, 2, 3, E_BUFFER_STEP_NEW, E_BUFFER_HEAD_WR), E_BUFFER_OK);
 chk("a row is written anew", e_buffer_set_line(b, 6, "new", 3), E_BUFFER_OK);
 chk("a row gets a sign in front", e_buffer_row_prepend(b, 9, "! ", 2), E_BUFFER_OK);
 chk("rows are taken out", e_buffer_delete_lines(b, 11, 2, E_BUFFER_STEP_NEW), E_BUFFER_OK);
 chk("an empty row comes", e_buffer_insert_blank(b, 4, E_BUFFER_STEP_NEW), E_BUFFER_OK);
 chk("every mark is one", marks_that_are_none(b), 0);
 chk("wide", e_buffer_view_rewrap(b, WIDTH, &map), 1);
 free(map.to);
 chk("narrow again", e_buffer_view_rewrap(b, 8, &map), 1);
 free(map.to);
 free_buffer(b);
}

static void test_a_text_the_buffer_made_is_not_normalized(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("a\r\nb\nc\r\n"), WIDTH, &info);
 char *text;
 size_t tn;
 STRING *rows;
 int count;

 tn = e_eol_text(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), E_EOL_LF, 0, &text);
 chk_bytes("an LF file with carriage returns in two rows", text, tn, LIT("a\r\nb\nc\r\n"));
 rows = e_eol_lines((const unsigned char *) text, tn, COLS(WIDTH), E_EOL_NORMALIZE, NULL, &count);
 chk("normalizing it loses the carriage return of row 0", rows[0].len, 1);
 e_buffer_lines_free(rows, count);
 rows = e_eol_lines((const unsigned char *) text, tn, COLS(WIDTH), E_EOL_ROWS, NULL, &count);
 chk("reading it as the buffer's rows keeps it", rows[0].len, 2);
 e_buffer_lines_free(rows, count);
 free(text);
 free_buffer(b);
}

/* A file read as a manual page: its backspace sequences make bold runs and
   every carriage return is dropped, in a CRLF file and in an LF one. */
static BUFFER *read_manpage(const char *bytes, size_t n, WpeEolInfo *info)
{
 BUFFER *b = calloc(1, sizeof(BUFFER));
 FILE *fp = tmpfile();
 POINT end;

 e_buffer_init(b, NULL, NULL, WIDTH, E_BUFFER_NO_HISTORY);
 fwrite(bytes, 1, n, fp);
 rewind(fp);
 chk("the manual page is read", e_eol_read_file_into(fp, b, 0, 0, 1, info, &end), E_BUFFER_OK);
 fclose(fp);
 return(b);
}

static void test_the_manual_page_filter_is_the_readers_own(void)
{
 WpeEolInfo info;
 BUFFER *b = read_manpage(LIT("abc\r\ndef\rg\n"), &info);

 chk("two rows and the fresh line", b->mxlines, 3);
 chk("row 0 has no carriage return", b->bf[0].len, 3);
 chk("row 1 has none either, lone or not", b->bf[1].len, 4);
 chk("row 1 is d e f g", memcmp(b->bf[1].s, "defg", 4), 0);
 free_buffer(b);

 b = read_manpage(LIT("N\bNAME\nplain\n"), &info);
 chk_bytes("the bold run is marked", b->bf[0].s, (size_t) b->bf[0].len, LIT("\x0f" "N\x05" "AME"));
 chk("the plain line follows", memcmp(b->bf[1].s, "plain", 5), 0);
 free_buffer(b);
}

static void test_a_range_is_written_as_e_write_took_it(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("one\r\ntwo\r\nthree\r\n"), WIDTH, &info);
 size_t n;
 char *out;

 n = e_eol_text(b, 0, 0, 1, E_BUFFER_ROW_END(b), b->eol, 0, &out);
 chk_bytes("rows 0 and 1", out, n, LIT("one\r\ntwo\r\n"));
 free(out);
 n = e_eol_text(b, 1, 1, 2, 2, b->eol, 0, &out);
 chk_bytes("from a column to a column", out, n, LIT("wo\r\nth"));
 free(out);
 n = e_eol_text(b, 1, 1, 1, 3, b->eol, 0, &out);
 chk_bytes("inside one row", out, n, LIT("wo"));
 free(out);
 free_buffer(b);
}

/* The bytes a pipe delivered, handed to the line-end owner without a stream:
   a buffer made from them as a file read at the first line. */
static BUFFER *read_held_bytes(const char *bytes, size_t n, int manpage, WpeEolInfo *info)
{
 BUFFER *b = calloc(1, sizeof(BUFFER));
 POINT end;

 e_buffer_init(b, NULL, NULL, WIDTH, E_BUFFER_NO_HISTORY);
 chk("the held bytes are read",
     e_eol_read_bytes_into((const unsigned char *) bytes, n, b, 0, 0, manpage, info, &end),
     E_BUFFER_OK);
 return(b);
}

/* One input read by both faces: the same rows, the same style, the same
   counts of what the bytes said of themselves. */
static void same_by_both_faces(const char *what, const char *bytes, size_t n, int manpage)
{
 WpeEolInfo by_file, by_bytes;
 BUFFER *a, *b;
 FILE *fp = tmpfile();
 POINT end;
 int i;

 a = calloc(1, sizeof(BUFFER));
 e_buffer_init(a, NULL, NULL, WIDTH, E_BUFFER_NO_HISTORY);
 fwrite(bytes, 1, n, fp);
 rewind(fp);
 chk(what, e_eol_read_file_into(fp, a, 0, 0, manpage, &by_file, &end), E_BUFFER_OK);
 fclose(fp);
 b = read_held_bytes(bytes, n, manpage, &by_bytes);
 chk("the same number of rows", b->mxlines, a->mxlines);
 for (i = 0; i < a->mxlines && i < b->mxlines; i++)
  chk_bytes("each row the same", b->bf[i].s, (size_t) b->bf[i].len, a->bf[i].s,
            (size_t) a->bf[i].len);
 chk("the same style", by_bytes.eol, by_file.eol);
 chk("the same count of breaks", by_bytes.breaks, by_file.breaks);
 chk("the same mixed flag", by_bytes.mixed, by_file.mixed);
 chk("the same count of lone carriage returns", by_bytes.lone_cr, by_file.lone_cr);
 chk("the same count of NUL bytes", by_bytes.nul, by_file.nul);
 free_buffer(a);
 free_buffer(b);
}

/* What the user sees: text that comes in through a pipe gets the same line
   breaks, carriage returns and dropped NUL bytes as a file of the same bytes
   read from disk, because both end in one function. */
static void test_the_bytes_face_gives_what_the_file_face_gives(void)
{
 WpeEolInfo info;
 BUFFER *b;

 same_by_both_faces("an LF file", LIT("one\ntwo\nthree\n"), 0);
 same_by_both_faces("a CRLF file", LIT("one\r\ntwo\r\nthree\r\n"), 0);
 same_by_both_faces("a mixed file", LIT("one\r\ntwo\nthree\r\n"), 0);
 same_by_both_faces("a file with no final break", LIT("one\ntwo"), 0);
 same_by_both_faces("a lone carriage return", LIT("a\rb\nc\n"), 0);
 same_by_both_faces("a NUL byte", LIT("a\0c\nd\n"), 0);
 same_by_both_faces("empty", "", 0, 0);
 same_by_both_faces("a manual page", LIT("N\bNAME\nplain\r\n"), 1);
 b = read_held_bytes(LIT("a\r\nb\r\n"), 0, &info);
 chk("the CRLF style is found in held bytes", info.eol, E_EOL_CRLF);
 free_buffer(b);
 b = read_held_bytes(LIT("a\0c\n"), 0, &info);
 chk("a NUL byte in held bytes is counted", info.nul, 1);
 free_buffer(b);
}

/* The letter of the frame follows the style: A for LF (and for a buffer
   nobody set), D for CR LF; the other style is the one a click switches to,
   and a window counts as modified once the style changed. */
static void test_the_frame_letter_and_the_style_change(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("a\r\nb\r\n"), WIDTH, &info);
 FENSTER win;

 memset(&win, 0, sizeof(win));
 b->f = &win;
 chk("a CRLF file shows D", e_eol_frame_letter(b), E_EOL_LETTER_CRLF);
 chk("the other style is LF", e_eol_other(b), E_EOL_LF);
 chk("the style changes", e_eol_change(b, E_EOL_LF), 1);
 chk("and shows A", e_eol_frame_letter(b), E_EOL_LETTER_LF);
 chk("the window is modified", win.save, E_BUFFER_SAVE_PER_LINE);
 chk("the other style is CRLF", e_eol_other(b), E_EOL_CRLF);
 chk("the same style changes nothing", e_eol_change(b, E_EOL_LF), 0);
 chk("and does not count again", win.save, E_BUFFER_SAVE_PER_LINE);
 free_buffer(b);
 b = read_bytes(LIT("a\nb\n"), WIDTH, &info);
 chk("an LF file shows A", e_eol_frame_letter(b), E_EOL_LETTER_LF);
 chk("a buffer with no window changes too", e_eol_change(b, E_EOL_CRLF), 1);
 free_buffer(b);
 b = calloc(1, sizeof(BUFFER));
 chk("a buffer nobody set shows A", e_eol_frame_letter(b), E_EOL_LETTER_LF);
 free(b);
}

/* The whole buffer as text is the rows a Save writes, in LF: a line the
   editor folded over several rows is one line, and an empty buffer is "". */
static void test_the_whole_buffer_as_text_joins_a_folded_line(void)
{
 char bytes[256];
 WpeEolInfo info;
 BUFFER *b;
 char *out;
 size_t i;

 for (i = 0; i < 200; i++)
  bytes[i] = 'a';
 memcpy(bytes + 200, "\r\nb\r\n", 5);
 b = read_bytes(bytes, 205, WIDTH, &info);
 chk("the line is folded over rows", b->mxlines > 2, 1);
 out = e_eol_buffer_text(b);
 memcpy(bytes + 200, "\nb\n", 3);
 chk_bytes("the text has it whole, with LF breaks", out, strlen(out), bytes, 203);
 free(out);
 free_buffer(b);
}

/* A marked block as the OS clipboard gets it: LF breaks, and the first row
   from the block's column also when the block ends on that row. */
static void test_a_block_as_clipboard_text_starts_at_its_column(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("hello world\r\nsecond\r\nthird\r\n"), WIDTH, &info);
 char *out;
 size_t n;

 n = e_eol_block_text(b, 0, 6, 0, 11, &out);
 chk_bytes("inside one row", out, n, LIT("world"));
 free(out);
 n = e_eol_block_text(b, 0, 6, 1, 3, &out);
 chk_bytes("across two rows", out, n, LIT("world\nsec"));
 free(out);
 n = e_eol_block_text(b, 1, 0, 2, 5, &out);
 chk_bytes("whole rows, no break after the last", out, n, LIT("second\nthird"));
 free(out);
 n = e_eol_block_text(b, 0, 2, 0, 4, &out);
 chk_bytes("a few letters", out, n, LIT("ll"));
 free(out);
 free_buffer(b);
}

/* The UTF-8 byte order mark, the signature a file may start with. */
#define BOM "\xef\xbb\xbf"

/* What Save writes for the range, keeping the file's own ending. */
static char *saved(BUFFER *b, int ya, int xa, int ye, int xe, size_t *n)
{
 return(write_range(b, ya, xa, ye, xe, 1, n));
}

/* A file that starts with the mark: the first row starts after it, a save
   of the whole text writes it back first, and the text the rest of the
   editor reads (the assistant, the clipboard) does not hold it. */
static void test_a_leading_byte_order_mark_is_not_text_and_is_saved_back(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT(BOM "ab\r\ncd\r\n"), WIDTH, &info);
 char *out;
 size_t n;

 chk_bytes("the first row", (const char *) b->bf[0].s, (size_t) b->bf[0].len, LIT("ab"));
 out = saved(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), &n);
 chk_bytes("a save writes the mark back", out, n, LIT(BOM "ab\r\ncd\r\n"));
 free(out);
 out = e_eol_buffer_text(b);
 chk_bytes("the whole text as the editor reads it", out, strlen(out), LIT("ab\ncd\n"));
 free(out);
 out = saved(b, 1, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), &n);
 chk_bytes("a part below the first line has no mark", out, n, LIT("cd\r\n"));
 free(out);
 free_buffer(b);
}

/* The mark anywhere but at the file's first byte is a character of the
   text, kept where it is; a file without the mark is saved without one. */
static void test_a_byte_order_mark_inside_the_text_is_text(void)
{
 static const char *files[] = { "a" BOM "b\n", "\n" BOM "x\n", "plain\n" };
 size_t i;

 for (i = 0; i < sizeof files / sizeof files[0]; i++) {
  WpeEolInfo info;
  BUFFER *b = read_bytes(files[i], strlen(files[i]), WIDTH, &info);
  char *out;
  size_t n;

  out = saved(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), &n);
  chk_bytes("written back as it was", out, n, files[i], strlen(files[i]));
  free(out);
  free_buffer(b);
 }
}

/* A window reloaded from its file's bytes (a revert puts the file back, the
   window takes the disk's text whole): the mark at the start of that text is
   the signature again, not a character of the first line, so the next save
   writes one mark, not two. */
static void test_a_whole_text_with_the_mark_is_saved_with_one(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT(BOM "ab\ncd\n"), WIDTH, &info);
 char *out;
 size_t n;

 chk("the text is taken",
     e_eol_replace_with_file(b, BOM "ab\ncd\nef\n", E_BUFFER_STEP_NEW, E_EOL_ROWS,
                             E_EOL_FILE_SAVED), E_BUFFER_OK);
 chk_bytes("the first row", (const char *) b->bf[0].s, (size_t) b->bf[0].len, LIT("ab"));
 out = written(b, 1, &n);
 chk_bytes("one mark", out, n, LIT(BOM "ab\ncd\nef\n"));
 free(out);
 free_buffer(b);
}

/* A window shown its file's bytes as saved (a revert to a copy without the
   mark) writes them back as the disk has them, no mark added; bytes taken
   as the window's own change (a tool's write the user has not saved) keep
   the signature the file was read with. */
static void test_a_saved_window_follows_its_files_mark(void)
{
 WpeEolInfo info;
 BUFFER *saved_b = read_bytes(LIT(BOM "ab\n"), WIDTH, &info);
 BUFFER *taken_b = read_bytes(LIT(BOM "ab\n"), WIDTH, &info);
 char *out;
 size_t n;

 chk("the saved bytes are taken",
     e_eol_replace_with_file(saved_b, "cd\n", E_BUFFER_STEP_NEW, E_EOL_ROWS, E_EOL_FILE_SAVED),
     E_BUFFER_OK);
 out = written(saved_b, 1, &n);
 chk_bytes("a window that is its file", out, n, LIT("cd\n"));
 free(out);
 chk("the changed bytes are taken",
     e_eol_replace_with_file(taken_b, "cd\n", E_BUFFER_STEP_NEW, E_EOL_ROWS, E_EOL_FILE_TAKEN),
     E_BUFFER_OK);
 out = written(taken_b, 1, &n);
 chk_bytes("a change keeps the file's mark", out, n, LIT(BOM "cd\n"));
 free(out);
 free_buffer(saved_b);
 free_buffer(taken_b);
}

/* A window takes its file's bytes whole and is then saved: each line ends as the file's lines do, with one CR
   or none.  A window that is its file follows the file's line ends; a change taken into a window of a CR LF file
   is saved with CR LF, also where the tool wrote some lines without. */
static void test_a_file_taken_whole_is_saved_with_its_line_ends(void)
{
 static const struct { const char *was, *bytes; WpeEolFileBytes kind; const char *saved; } rows[] = {
  { "ab\r\ncd\r\n", "AB\r\ncd\r\n", E_EOL_FILE_SAVED, "AB\r\ncd\r\n" },
  { "ab\r\ncd\r\n", "AB\r\ncd\r\n", E_EOL_FILE_TAKEN, "AB\r\ncd\r\n" },
  { "ab\r\ncd\r\n", "AB\ncd\n", E_EOL_FILE_SAVED, "AB\ncd\n" },
  { "ab\r\ncd\r\n", "AB\ncd\n", E_EOL_FILE_TAKEN, "AB\r\ncd\r\n" },
  { "ab\r\ncd\r\n", "AB\ncd\r\n", E_EOL_FILE_SAVED, "AB\ncd\r\n" },
  { "ab\r\ncd\r\n", "AB\ncd\r\n", E_EOL_FILE_TAKEN, "AB\r\ncd\r\n" },
  { "ab\ncd\n", "ab\r\ncd\r\n", E_EOL_FILE_SAVED, "ab\r\ncd\r\n" },
  { "ab\ncd\n", "AB\ncd\r\n", E_EOL_FILE_TAKEN, "AB\ncd\r\n" },
  { "ab\ncd\n", "ab\ncd", E_EOL_FILE_SAVED, "ab\ncd" },
  { "ab\r\ncd\r\n", BOM "AB\r\n", E_EOL_FILE_SAVED, BOM "AB\r\n" },
 };
 WpeEolInfo info;
 char *out;
 size_t i, n;

 for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
  BUFFER *b = read_bytes(rows[i].was, strlen(rows[i].was), WIDTH, &info);

  b->eol = info.eol;
  chk("the bytes are taken",
      e_eol_replace_with_file(b, rows[i].bytes, E_BUFFER_STEP_NEW, E_EOL_ROWS, rows[i].kind) != E_BUFFER_NOMEM, 1);
  out = written(b, 1, &n);
  chk_bytes("saved with the file's line ends", out, n, rows[i].saved, strlen(rows[i].saved));
  free(out);
  free_buffer(b);
 }
}

/* The mark belongs to the file read: a buffer made fresh for a new file has
   none, and a file read without one is saved without one. */
static void test_the_mark_follows_the_file_read(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT(BOM "old\n"), WIDTH, &info);
 BUFFER *fresh = read_bytes(LIT("new\n"), WIDTH, &info);
 char *out;
 size_t n;

 e_eol_buffer_fresh(b, &no_options);
 out = saved(b, 0, 0, b->mxlines - 1, E_BUFFER_ROW_END(b), &n);
 /* fresh also records no final break, so none is written */
 chk_bytes("a fresh buffer has no mark", out, n, LIT("old"));
 free(out);
 out = saved(fresh, 0, 0, fresh->mxlines - 1, E_BUFFER_ROW_END(fresh), &n);
 chk_bytes("a file without the mark", out, n, LIT("new\n"));
 free(out);
 free_buffer(b);
 free_buffer(fresh);
}

/* Text that is not a file (what another program copied, a server's or the
   assistant's edit) is text all through: a mark at its start is a character
   the user pastes, and the window's file keeps the signature it was read
   with. */
static void test_a_pasted_text_keeps_its_leading_mark(void)
{
 WpeEolInfo info;
 BUFFER *b = read_bytes(LIT("x\n"), WIDTH, &info);
 char *out;
 size_t n;

 chk("the text is taken",
     e_eol_replace_all(b, BOM "p\n", E_BUFFER_STEP_NEW, E_EOL_NORMALIZE), E_BUFFER_OK);
 chk_bytes("the first row holds the mark", (const char *) b->bf[0].s, (size_t) b->bf[0].len,
           LIT(BOM "p"));
 out = written(b, 1, &n);
 chk_bytes("written once, as a character", out, n, LIT(BOM "p\n"));
 free(out);
 free_buffer(b);
}

/* A tool's whole new text for an open file: the file read with the mark is
   written with it, once; a file read without it gets none. */
static void test_a_tools_text_for_a_file_with_the_mark_is_signed(void)
{
 WpeEolInfo info;
 BUFFER *had = read_bytes(LIT(BOM "a\n"), WIDTH, &info);
 BUFFER *none = read_bytes(LIT("a\n"), WIDTH, &info);
 char *made;

 chk("signed", e_eol_signed_text(had->bom, "b\n", &made), 0);
 chk_bytes("the mark goes first", made ? made : "", made ? strlen(made) : 0, LIT(BOM "b\n"));
 free(made);
 chk("already signed", e_eol_signed_text(had->bom, BOM "b\n", &made), 0);
 chk("no second mark", made == NULL, 1);
 chk("no mark read", e_eol_signed_text(none->bom, "b\n", &made), 0);
 chk("none added", made == NULL, 1);
 free_buffer(had);
 free_buffer(none);
}

static void test_a_row_is_cut_at_its_cells(void)
{
 /* e acute, a CJK ideograph, a face: 2, 3 and 4 bytes; 1, 2 and 2 cells */
 setlocale(LC_CTYPE, "C.UTF-8");
 chk("accents fill the row", cells_cut("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", 4), 8);
 chk("an accented row that fits", cells_cut("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", 4), 8);
 chk("wide letters count two", cells_cut("\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad", 5), 6);
 chk("a letter keeps its mark", cells_cut("abce\xcc\x81x", 4), 6);
 chk("a wider letter stays whole", cells_cut("\xf0\x9f\x98\x80x", 1), 4);
 chk("a tab counts as drawn", cells_cut("\tabc", 10), 3);
 chk("after the last blank", cells_cut("\xc3\xa9 \xc3\xa9\xc3\xa9\xc3\xa9", 4), 3);
}

int main(void)
{
 test_a_row_is_cut_at_its_cells();
 test_a_tools_text_for_a_file_with_the_mark_is_signed();
 test_a_pasted_text_keeps_its_leading_mark();
 test_a_saved_window_follows_its_files_mark();
 test_a_file_taken_whole_is_saved_with_its_line_ends();
 test_a_leading_byte_order_mark_is_not_text_and_is_saved_back();
 test_a_byte_order_mark_inside_the_text_is_text();
 test_the_mark_follows_the_file_read();
 test_a_whole_text_with_the_mark_is_saved_with_one();
 test_a_block_as_clipboard_text_starts_at_its_column();
 test_the_frame_letter_and_the_style_change();
 test_the_whole_buffer_as_text_joins_a_folded_line();
 test_the_bytes_face_gives_what_the_file_face_gives();
 test_styles_and_round_trips();
 test_the_carriage_return_is_text_in_an_lf_file();
 test_the_final_break_is_kept_or_added();
 test_an_empty_or_unbroken_file_takes_the_default();
 test_zero_values_are_lf_with_no_break();
 test_a_nul_byte_loses_nothing_but_itself();
 test_a_long_line_is_cut_before_its_break();
 test_one_very_long_line_can_be_stopped();
 test_text_the_buffer_made_goes_back_as_it_was();
 test_the_rows_policy_splits_on_lf_only();
 test_the_buffer_remembers_the_nul_bytes_the_reader_left_out();
 test_the_normalize_policy_reads_a_cr_lf_as_one_break();
 test_the_clipboard_policy_keeps_the_last_break_as_an_empty_row();
 test_appended_program_output_has_no_carriage_returns();
 test_appended_text_wraps_where_the_window_ends();
 test_the_editors_lines_wrap_again_at_another_width();
 test_a_wrap_refused_at_any_allocation_leaves_the_view();
 test_lines_changed_after_they_were_said_wrap_again();
 test_a_text_the_buffer_made_is_not_normalized();
 test_the_manual_page_filter_is_the_readers_own();
 test_a_range_is_written_as_e_write_took_it();
 a_row_longer_than_the_width_is_written_whole();
 if (fails) {
  printf("%d failure(s)\n", fails);
  return(1);
 }
 printf("test_lineend: ok\n");
 return(0);
}
