/* test_progrow.c -- unit test for the owner of the program's unfinished line in
 * Messages (we_progrow.c), with the owner of the waiting lines (we_waitline.c)
 * and the buffer's owner (we_buffer.c) under it.  The editor's side is played
 * by the recorders below.  Always runs.
 *
 * What the user would see go wrong if a rule broke: a program's half line cut
 * in two rows by a stop or by another writer's line, the program's next bytes
 * typed onto a row that is not its own, a half line that survives the
 * emptying of Messages, a character cut in half by backspace or by the width
 * of the row, text lost at the width of the window.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <locale.h>
#include <stdarg.h>

#include "../we_buffer.h"
#include "../we_lineend.h"
#include "../we_cancel.h"
#include "../we_waitline.h"
#include "../we_progrow.h"

#define WIDTH 80
#define ROW_LIMIT (WIDTH - 1)

static int fails;

/* ---- the editor's side, as recorders ---- */

BUFFER *e_p_m_buffer;
struct CNT *WpeEditor;

void e_messages_show_tail(ECNT *cn) { (void) cn; }

int e_cancel_rank(const char *what)
{
 if (strcmp(what, "the build") == 0)
  return(0);
 return(WPE_CANCEL_NO_RANK);
}

void wpe_ui_trace(const char *fmt, ...) { (void) fmt; }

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
int wpe_buffer_work_stop(void) { return 0; }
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

static void chk(const char *what, int got, int want)
{
 if (got != want) {
  printf("FAIL: %s: got %d want %d\n", what, got, want);
  fails++;
 }
}

/* Row @y reads exactly @want, @n bytes (a NUL byte may be one of them). */
static void chk_bytes(const char *what, BUFFER *b, int y, const char *want, int n)
{
 if (y < 0 || y >= b->mxlines || b->bf[y].len != n ||
     memcmp(b->bf[y].s, want, (size_t) n) != 0) {
  printf("FAIL: %s: row %d is not the expected %d bytes (rows %d, it holds %d: \"%.20s\")\n",
         what, y, n, b->mxlines,
         (y >= 0 && y < b->mxlines) ? b->bf[y].len : -1,
         (y >= 0 && y < b->mxlines) ? (const char *) b->bf[y].s : "");
  fails++;
 }
}

static void chk_row(const char *what, BUFFER *b, int y, const char *want)
{
 chk_bytes(what, b, y, want, (int) strlen(want));
}

static BUFFER *fresh_messages(void)
{
 BUFFER *b = calloc(1, sizeof(BUFFER));

 e_buffer_init(b, NULL, NULL, WIDTH, E_BUFFER_NO_HISTORY);
 e_buffer_clear(b);
 e_p_m_buffer = b;
 wpe_progrow_cleared();
 return(b);
}

static void free_buffer(BUFFER *b)
{
 e_buffer_lines_free(b->bf, b->mxlines);
 free(b);
 e_p_m_buffer = NULL;
 wpe_progrow_cleared();
}

/* The program printed @s. */
static void prog(BUFFER *b, const char *s)
{
 wpe_progrow_write(b, s, (int) strlen(s));
}

/* Another writer of output, as the output primitives are. */
static void output(BUFFER *b, const char *text)
{
 wpe_wait_lift(b);
 e_eol_append_rows(b, text, E_EOL_NORMALIZE);
 wpe_wait_lay(b);
}

/* ---- the rows ---- */

/* R7: another writer's line lands above the unfinished row, which goes on. */
static void test_another_writers_line_goes_above_the_half_line(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "AAA\nBB");
 output(b, "news");
 prog(b, "B\nCCC\n");
 chk_row("first row", b, 0, "AAA");
 chk_row("the news is above the half line", b, 1, "news");
 chk_row("the half line went on", b, 2, "BBB");
 chk_row("the next line", b, 3, "CCC");
 chk("no row is lost or doubled", b->mxlines, 5);
 free_buffer(b);
}

/* R8: the same with a waiting line laid. */
static void test_a_waiting_line_stays_below_the_half_line(void)
{
 BUFFER *b = fresh_messages();
 WpeWait build = WPE_WAIT("the build");

 wpe_wait_begin(&build);
 wpe_wait_say(&build, "building ... 1s");
 prog(b, "AAA\nBB");
 output(b, "news");
 chk_row("the half line is the last row of output", b, 2, "BB");
 chk_row("the waiting line is below it", b, 3, "building ... 1s");
 prog(b, "B\nCCC\n");
 chk_row("news", b, 1, "news");
 chk_row("the half line went on", b, 2, "BBB");
 chk_row("CCC", b, 3, "CCC");
 chk_row("an empty row for the next line", b, 4, "");
 chk_row("the waiting line is the bottom", b, 5, "building ... 1s");
 wpe_wait_end(&build);
 free_buffer(b);
}

/* R9: a row written around the bracket is never typed onto. */
static void test_a_row_written_around_the_owner_is_not_typed_onto(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "BB");
 e_buffer_insert_blank(b, b->mxlines, E_BUFFER_STEP_NEW);
 e_buffer_set_line(b, b->mxlines - 1, "stranger", 8);
 prog(b, "B\n");
 chk_row("the program's row is as it was", b, 0, "BB");
 chk_row("the stranger's row is untouched", b, 1, "stranger");
 chk_row("the program goes on in a row of its own", b, 2, "B");
 free_buffer(b);
}

/* R10: Messages emptied between two writes; the empty Messages gets B alone. */
static void test_messages_cleared_between_writes_forgets_the_line(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "BB");
 wpe_wait_messages_clear(b);
 prog(b, "B\n");
 chk_row("B alone", b, 0, "B");
 chk("nothing else", b->mxlines, 2);
 free_buffer(b);
}

/* R11: Messages emptied inside another writer's bracket. */
static void test_messages_cleared_inside_a_bracket_loses_the_line(void)
{
 BUFFER *b = fresh_messages();
 int y;

 prog(b, "AAA\nBB");
 wpe_wait_lift(b);
 wpe_wait_messages_clear(b);
 wpe_wait_lay(b);
 for (y = 0; y < b->mxlines; y++)
  chk("no row holds BB", b->bf[y].len == 2 && b->bf[y].s[0] == 'B', 0);
 chk("only the empty row", b->mxlines, 1);
 prog(b, "X\n");
 chk_row("the next bytes start fresh", b, 0, "X");
 free_buffer(b);
}

/* R12: after the end the row is an ordinary row. */
static void test_after_the_end_the_row_is_ordinary(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "BB");
 wpe_progrow_end();
 output(b, "news");
 prog(b, "X\n");
 chk_row("the ended row", b, 0, "BB");
 chk_row("the news below it", b, 1, "news");
 chk_row("the next program's bytes", b, 2, "X");
 free_buffer(b);
}

/* A line the program ended leaves no empty row between it and the next
   writer's line, so the program's last output stays in a small window. */
static void test_the_row_after_the_last_line_end_is_not_a_row_of_output(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "x\n");
 wpe_progrow_end();
 output(b, "Program exited");
 chk_row("the program's line", b, 0, "x");
 chk_row("the exit line right under it", b, 1, "Program exited");
 chk("no empty row between them", b->mxlines, 2);
 free_buffer(b);
}

/* The same while the program goes on: its next line starts after the news. */
static void test_the_program_goes_on_after_news_that_took_its_empty_row(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "x\n");
 output(b, "news");
 prog(b, "y\n");
 chk_row("first line", b, 0, "x");
 chk_row("the news right under it", b, 1, "news");
 chk_row("the program's next line", b, 2, "y");
 free_buffer(b);
}

/* The end inside another writer's bracket lays the row, then forgets it. */
static void test_the_end_inside_a_bracket_lays_the_row_first(void)
{
 BUFFER *b = fresh_messages();
 int row, len;

 prog(b, "BB");
 wpe_wait_lift(b);
 wpe_progrow_end();
 e_eol_append_rows(b, "news", E_EOL_NORMALIZE);
 wpe_wait_lay(b);
 chk_row("the news (above the empty row the buffer keeps)", b, 1, "news");
 chk_row("the row is laid", b, 2, "BB");
 chk("and forgotten", wpe_progrow_cursor(b, &row, &len), 0);
 free_buffer(b);
}

/* A backspace from the program takes the letter it wrote with its accent, as
   the one cell a terminal showed them in. */
static void test_a_backspace_takes_a_letter_with_its_accent(void)
{
 BUFFER *b = fresh_messages();

 setlocale(LC_CTYPE, "C.UTF-8");
 prog(b, "ae\xcc\x81\bx\n");
 chk_row("one cell back over the accented letter", b, 0, "ax");
 free_buffer(b);
}

/* A letter of two cells is erased with two backspaces, as readline writes
   them, and the letter before it stays. */
static void test_two_backspaces_take_a_wide_letter_only(void)
{
 BUFFER *b = fresh_messages();

 setlocale(LC_CTYPE, "C.UTF-8");
 prog(b, "a\xe4\xb8\xad\b\b  \b\bx\n");
 chk_row("two cells back over the wide letter", b, 0, "ax");
 prog(b, "a\xe4\xb8\xad\bx\n");
 chk_row("one cell back leaves the other blank", b, 1, "a x");
 free_buffer(b);
}

/* An accent that comes in a write of its own joins its letter. */
static void test_an_accent_in_a_second_write_joins_its_letter(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "ae");
 prog(b, "\xcc\x81");
 prog(b, "x\n");
 chk_row("the letter, its accent and the next letter", b, 0, "ae\xcc\x81x");
 free_buffer(b);
}

/* A tab goes to the next multiple of eight of the columns shown. */
static void test_a_tab_counts_the_columns_shown(void)
{
 BUFFER *b = fresh_messages();

 setlocale(LC_CTYPE, "C.UTF-8");
 prog(b, "caf\xc3\xa9\tx\ncafe\xcc\x81\tx\n\xe4\xb8\xad\tx\n");
 chk_row("an accented letter", b, 0, "caf\xc3\xa9    x");
 chk_row("a letter and its accent", b, 1, "cafe\xcc\x81    x");
 chk_row("a wide letter", b, 2, "\xe4\xb8\xad      x");
 free_buffer(b);
}

/* A tab is the spaces to the next multiple of eight, so two words it
   separated stay apart and a table's columns line up. */
static void test_a_tab_is_spaces_to_the_next_stop(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "ab\tc\n");
 chk_row("two letters, then spaces to column eight", b, 0, "ab      c");
 prog(b, "\tx\n");
 chk_row("a tab at the start of a row", b, 1, "        x");
 prog(b, "12345678\ty\n");
 chk_row("a tab at a stop goes to the next one", b, 2, "12345678        y");
 free_buffer(b);
}

/* A tab whose spaces would run over the row's edge fills the row and stops:
   the next text starts a row of its own at its first column, as a terminal
   shows it, instead of eight more spaces at the head of that row. */
static void test_a_tab_at_the_row_edge_fills_the_row_and_stops(void)
{
 BUFFER *b = fresh_messages();
 char head[ROW_LIMIT];
 char want[ROW_LIMIT + 1];
 int i;

 for (i = 0; i < ROW_LIMIT - 3; i++)
  head[i] = (char)('a' + i % 26);
 head[ROW_LIMIT - 3] = '\0';
 memcpy(want, head, (size_t)(ROW_LIMIT - 3));
 memset(want + ROW_LIMIT - 3, ' ', 3);
 want[ROW_LIMIT] = '\0';
 prog(b, head);
 prog(b, "\tb\n");
 chk_row("the tab filled the row to its edge", b, 0, want);
 chk_row("the next text starts a row of its own", b, 1, "b");
 chk("no row of the spaces the tab ran over", b->mxlines, 3);
 free_buffer(b);
}

/* A colour escape shows nothing, also when its bytes arrive in two writes. */
static void test_an_escape_sequence_shows_nothing(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "\x1b[31mred\x1b[0m text\n");
 chk_row("the words only", b, 0, "red text");
 prog(b, "a\x1b[3");
 prog(b, "1;1Hb\n");
 chk_row("a sequence cut between writes", b, 1, "ab");
 prog(b, "c\x1b" "=d\n");
 chk_row("a two-byte escape", b, 2, "cd");
 prog(b, "e\x1b[3\nf\n");
 chk_row("a line end ends a sequence and is kept", b, 3, "e");
 chk_row("and the next row is text", b, 4, "f");
 free_buffer(b);
}

/* A lone escape takes no text with it: a line end or a character after it
   stays, so two lines are not glued and no character is cut in half. */
static void test_a_lone_escape_takes_no_text(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "a\x1b\nb\n");
 chk_row("the line end after a lone escape is kept", b, 0, "a");
 chk_row("and the next line is its own row", b, 1, "b");
 prog(b, "\x1b" "\xc3\xa9t\xc3\xa9\n");
 chk_row("a character after a lone escape stays whole", b, 2, "\xc3\xa9t\xc3\xa9");
 prog(b, "x\x1b[1\x1b[0my\n");
 chk_row("an escape inside a sequence starts the next one", b, 3, "xy");
 free_buffer(b);
}

/* A title the program sets and the "ESC ( B" of a colour reset show
   nothing, whatever ends the title. */
static void test_a_title_and_a_charset_switch_show_nothing(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "a\x1b]0;my title\x07z\n");
 chk_row("a title ended by the bell", b, 0, "az");
 prog(b, "a\x1b]2;t\x1b\\z\n");
 chk_row("a title ended by escape backslash", b, 1, "az");
 prog(b, "a\x1b(B\x1b[mz\n");
 chk_row("the terminfo colour reset", b, 2, "az");
 prog(b, "a\x1b]0;never closed\nz\n");
 chk_row("an unclosed title ends at the line end", b, 3, "a");
 chk_row("and the next line is text", b, 4, "z");
 free_buffer(b);
}

/* The other control bytes show nothing and do not break the line. */
static void test_other_control_bytes_show_nothing(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "a\a\x0b\x0c\x01z\n");
 chk_row("the letters only", b, 0, "az");
 free_buffer(b);
}

/* A sequence that was open when the program ended does not eat the next
   program's text. */
static void test_the_end_closes_an_open_escape_sequence(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "a\x1b[3");
 wpe_progrow_end();
 prog(b, "next\n");
 chk_row("the next program's line", b, 1, "next");
 free_buffer(b);
}

/* A blank row another writer adds around the bracket while the owner's empty
   row is kept is that writer's, and stays. */
static void test_a_strangers_blank_row_is_not_taken_back(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "x\n");
 e_buffer_insert_blank(b, b->mxlines, E_BUFFER_STEP_NEW);
 output(b, "news");
 chk_row("the program's line", b, 0, "x");
 chk_row("the owner's empty row", b, 1, "");
 chk_row("the stranger's blank row", b, 2, "");
 chk_row("the news", b, 3, "news");
 free_buffer(b);
}

/* R13: backspace over a two-byte character takes the whole character. */
static void test_backspace_takes_a_whole_character(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "a\xc3\xa9\b");
 chk_row("the character is gone", b, 0, "a");
 prog(b, "\x7f");
 chk_row("DEL too", b, 0, "");
 free_buffer(b);
}

/* A backspace as the first byte erases nothing: no row text exists yet, and
 * the line end must not store a NULL text (undefined under the sanitizer). */
static void test_a_first_backspace_erases_nothing_and_stores_no_null(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "\b\n");
 chk_row("the row stays empty", b, 0, "");
 free_buffer(b);
}

/* R13: a long line is shown whole, in rows of the window's width. */
static void test_a_long_line_wraps_and_loses_nothing(void)
{
 BUFFER *b = fresh_messages();
 char line[301];
 int i, rows = 0, total = 0;

 for (i = 0; i < 300; i++)
  line[i] = (char)('a' + i % 26);
 line[300] = '\0';
 prog(b, line);
 for (i = 0; i < b->mxlines; i++) {
  if (b->bf[i].len > ROW_LIMIT) {
   printf("FAIL: row %d holds %d bytes, the limit is %d\n", i, b->bf[i].len, ROW_LIMIT);
   fails++;
  }
  total += b->bf[i].len;
  rows++;
 }
 chk("all 300 bytes are kept", total, 300);
 chk("in four rows", rows, 4);
 chk_bytes("the first row is the first bytes", b, 0, line, ROW_LIMIT);
 chk_bytes("the second continues it", b, 1, line + ROW_LIMIT, ROW_LIMIT);
 free_buffer(b);
}

/* R13: a character that does not fit whole starts the next row. */
static void test_a_character_is_not_cut_between_rows(void)
{
 BUFFER *b = fresh_messages();
 char line[ROW_LIMIT + 4];

 memset(line, 'x', ROW_LIMIT - 1);
 memcpy(line + ROW_LIMIT - 1, "\xe4\xb8\xadz", 4);
 line[ROW_LIMIT + 3] = '\0';
 prog(b, line);
 chk("the first row stops before the character", b->bf[0].len, ROW_LIMIT - 1);
 chk_bytes("the character starts the next row", b, 1, "\xe4\xb8\xadz", 4);
 free_buffer(b);
}

/* Prints a row full to its last cell that ends in @letter of @cells cells,
   then @marks in the pieces @cut makes of them, then "z"; the marks join the
   letter on its row. */
static void letter_at_the_edge(const char *name, const char *letter, int cells,
                               const char *marks, int cut)
{
 BUFFER *b = fresh_messages();
 char line[ROW_LIMIT + 8], want[ROW_LIMIT + 16];
 int before = ROW_LIMIT - cells;

 setlocale(LC_CTYPE, "C.UTF-8");
 memset(line, 'x', (size_t)before);
 strcpy(line + before, letter);
 prog(b, line);
 chk_row(name, b, 0, line);
 wpe_progrow_write(b, marks, cut);
 prog(b, marks + cut);
 prog(b, "z\n");
 strcpy(want, line);
 strcat(want, marks);
 chk_row(name, b, 0, want);
 chk_row(name, b, 1, "z");
 free_buffer(b);
}

/* An accent takes no cell: it stays with its letter at the edge, and a letter
   past the edge takes its accent with it, however the program cuts its
   writes. */
static void test_an_accent_past_the_width_keeps_its_letter(void)
{
 BUFFER *b = fresh_messages();
 char line[ROW_LIMIT + 8];

 setlocale(LC_CTYPE, "C.UTF-8");
 memset(line, 'x', ROW_LIMIT);
 strcpy(line + ROW_LIMIT, "e");
 prog(b, line);
 prog(b, "\xcc");
 prog(b, "\x81z\n");
 line[ROW_LIMIT] = '\0';
 chk_row("the full row", b, 0, line);
 chk_row("the letter and its accent", b, 1, "e\xcc\x81z");
 free_buffer(b);
 letter_at_the_edge("the accent whole", "e", 1, "\xcc\x81", 0);
 letter_at_the_edge("the accent in two pieces", "e", 1, "\xcc\x81", 1);
 letter_at_the_edge("two accents", "e", 1, "\xcc\x81\xcc\xa3", 2);
 letter_at_the_edge("a wide letter", "\xe4\xb8\xad", 2, "\xcc\x81", 1);
}

/* A letter with more accents than a row holds is cut between two of them,
   and nothing of it is lost. */
static void test_a_letter_longer_than_a_row_is_cut_between_accents(void)
{
 BUFFER *b = fresh_messages();
 int most = e_buffer_row_most(ROW_LIMIT);
 int i, total = 0;

 setlocale(LC_CTYPE, "C.UTF-8");
 prog(b, "e");
 for (i = 0; i < most; i++)
  prog(b, "\xcc\x81");
 prog(b, "\n");
 chk("it took more than one row", b->mxlines > 2, 1);
 for (i = 0; i < b->mxlines; i++)
 {
  total += b->bf[i].len;
  chk("no row passes what a row may hold", b->bf[i].len <= most, 1);
  if (b->bf[i].len > 0)
   chk("a row starts with a whole character",
       (b->bf[i].s[0] & 0xC0) == 0x80, 0);
 }
 chk("every byte is kept", total, 1 + 2 * most);
 free_buffer(b);
}

/* Appends @unit @n times to @line. */
static void repeat(char *line, const char *unit, int n)
{
 while (n-- > 0)
  strcat(line, unit);
}

/* Prints @line whole into one text and byte by byte into another; both must
   hold the same rows. */
static void same_rows_however_printed(const char *line)
{
 BUFFER *whole, *bytes;
 int i, rows, same = 1;
 char *kept[8];
 int len[8];

 whole = fresh_messages();
 prog(whole, line);
 rows = whole->mxlines < 8 ? whole->mxlines : 8;
 for (i = 0; i < rows; i++)
 {
  len[i] = whole->bf[i].len;
  kept[i] = malloc((size_t)len[i] + 1);
  memcpy(kept[i], whole->bf[i].s, (size_t)len[i]);
 }
 free_buffer(whole);
 bytes = fresh_messages();
 for (i = 0; line[i]; i++)
  wpe_progrow_write(bytes, line + i, 1);
 chk("byte by byte: as many rows", bytes->mxlines < 8 ? bytes->mxlines : 8, rows);
 for (i = 0; i < rows && i < bytes->mxlines; i++)
  same &= bytes->bf[i].len == len[i] && !memcmp(bytes->bf[i].s, kept[i], (size_t)len[i]);
 chk("byte by byte: the same rows", same, 1);
 for (i = 0; i < rows; i++)
  free(kept[i]);
 free_buffer(bytes);
}

/* Max. Columns counts cells in the program's output too, and its rows are cut
   where the text of a file is cut: after a blank where there is one. */
static void test_the_output_is_cut_by_cells_and_after_a_blank(void)
{
 BUFFER *b = fresh_messages();
 char line[8 * WIDTH] = "", want[4 * WIDTH] = "";

 setlocale(LC_CTYPE, "C.UTF-8");
 repeat(line, "\xc3\xa9", 2 * ROW_LIMIT);
 strcat(line, "200\n");
 prog(b, line);
 repeat(want, "\xc3\xa9", ROW_LIMIT);
 chk_row("accents: the first row is full in cells", b, 0, want);
 chk_row("accents: and the second", b, 1, want);
 chk_row("accents: the count comes last", b, 2, "200");
 free_buffer(b);
 same_rows_however_printed(line);

 b = fresh_messages();
 line[0] = want[0] = '\0';
 repeat(line, "word ", 15);
 repeat(line, "longer", 2);
 strcat(line, "\n");
 prog(b, line);
 repeat(want, "word ", 15);
 chk_row("a word is not cut in two", b, 0, want);
 chk_row("it starts the next row", b, 1, "longerlonger");
 free_buffer(b);
 same_rows_however_printed(line);

 b = fresh_messages();
 line[0] = want[0] = '\0';
 repeat(line, "\xc3\xa9", ROW_LIMIT - 3);
 strcpy(want, line);
 strcat(want, "   ");
 strcat(line, "\tb\n");
 prog(b, line);
 chk_row("a tab behind accents fills the cells left", b, 0, want);
 chk_row("the text after it starts the next row", b, 1, "b");
 free_buffer(b);

 b = fresh_messages();
 line[0] = want[0] = '\0';
 repeat(line, "x", ROW_LIMIT + 1);
 strcat(line, "\b\b");
 prog(b, line);
 repeat(want, "x", ROW_LIMIT);
 chk_row("backspace in one write: the full row stays", b, 0, want);
 chk_row("backspace in one write: only the next row is taken", b, 1, "");
 free_buffer(b);
}

/* Bytes that are no UTF-8 (a Latin-1 program) are all kept at the width. */
static void test_latin1_bytes_at_the_width_are_kept(void)
{
 BUFFER *b = fresh_messages();
 char line[ROW_LIMIT + 8];

 memset(line, 'x', ROW_LIMIT);
 strcpy(line + ROW_LIMIT, "\xe9t\xe9\n");
 prog(b, line);
 line[ROW_LIMIT] = '\0';
 chk_row("the full row", b, 0, line);
 chk_row("the bytes past it", b, 1, "\xe9t\xe9");
 free_buffer(b);
}

/* R13: a line feed cut from its carriage return between two writes is one
   row; a lone carriage return ends nothing. */
static void test_carriage_return_ends_no_line(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "AAA\r");
 prog(b, "\nBBB");
 chk_row("one row for AAA", b, 0, "AAA");
 chk_row("then BBB", b, 1, "BBB");
 prog(b, "\rX50%\r60%\n");
 chk_row("a lone CR is dropped", b, 1, "BBBX50%60%");
 free_buffer(b);
}

/* The row comes back byte for byte: a character of two bytes and a bracket
   stay; a NUL is dropped, as a row is read as a C string. */
static void test_the_row_comes_back_exactly(void)
{
 BUFFER *b = fresh_messages();
 static const char sent[] = { 'A', (char)0xc3, (char)0xa9, '[', 0, 'Z' };
 static const char odd[] = { 'A', (char)0xc3, (char)0xa9, '[', 'Z' };

 wpe_progrow_write(b, "top\n", 4);
 wpe_progrow_write(b, sent, (int) sizeof sent);
 output(b, "news");
 chk_row("the news", b, 1, "news");
 chk_bytes("the row reads exactly as it did", b, 2, odd, (int) sizeof odd);
 wpe_progrow_write(b, "!\n", 2);
 chk("it was found again, not split", b->mxlines, 4);
 chk("its last byte", b->bf[2].s[sizeof odd], '!');
 free_buffer(b);
}

/* The program writes inside another writer's open bracket: its text is kept,
   the check is not run, and the rows come out in order. */
static void test_a_write_inside_a_bracket_keeps_its_order(void)
{
 BUFFER *b = fresh_messages();

 prog(b, "AAA\nBB");
 wpe_wait_lift(b);
 e_eol_append_rows(b, "news", E_EOL_NORMALIZE);
 prog(b, "B\nCC");
 wpe_wait_lay(b);
 chk_row("AAA", b, 0, "AAA");
 chk_row("news", b, 1, "news");
 chk_row("the finished line", b, 2, "BBB");
 chk_row("the new half line", b, 3, "CC");
 prog(b, "C\n");
 chk_row("it goes on", b, 3, "CCC");
 free_buffer(b);
}

/* Where typed input is echoed: the end of the unfinished row. */
static void test_the_cursor_is_at_the_end_of_the_half_line(void)
{
 BUFFER *b = fresh_messages();
 WpeWait build = WPE_WAIT("the build");
 int row = -1, len = -1;

 chk("no line, no cursor", wpe_progrow_cursor(b, &row, &len), 0);
 wpe_wait_begin(&build);
 wpe_wait_say(&build, "building ... 1s");
 prog(b, "AAA\nBB");
 chk("a half line has one", wpe_progrow_cursor(b, &row, &len), 1);
 chk("its row is above the waiting line", row, 1);
 chk("its length", len, 2);
 prog(b, "\n");
 chk("a finished line has none", wpe_progrow_cursor(b, &row, &len), 0);
 wpe_wait_end(&build);
 free_buffer(b);
}

int main(void)
{
 test_a_first_backspace_erases_nothing_and_stores_no_null();
 test_another_writers_line_goes_above_the_half_line();
 test_a_waiting_line_stays_below_the_half_line();
 test_a_row_written_around_the_owner_is_not_typed_onto();
 test_messages_cleared_between_writes_forgets_the_line();
 test_messages_cleared_inside_a_bracket_loses_the_line();
 test_after_the_end_the_row_is_ordinary();
 test_the_end_inside_a_bracket_lays_the_row_first();
 test_the_row_after_the_last_line_end_is_not_a_row_of_output();
 test_the_program_goes_on_after_news_that_took_its_empty_row();
 test_backspace_takes_a_whole_character();
 test_a_tab_is_spaces_to_the_next_stop();
 test_a_tab_at_the_row_edge_fills_the_row_and_stops();
 test_an_escape_sequence_shows_nothing();
 test_a_backspace_takes_a_letter_with_its_accent();
 test_two_backspaces_take_a_wide_letter_only();
 test_an_accent_in_a_second_write_joins_its_letter();
 test_a_tab_counts_the_columns_shown();
 test_a_lone_escape_takes_no_text();
 test_a_title_and_a_charset_switch_show_nothing();
 test_other_control_bytes_show_nothing();
 test_the_end_closes_an_open_escape_sequence();
 test_a_strangers_blank_row_is_not_taken_back();
 test_a_long_line_wraps_and_loses_nothing();
 test_a_character_is_not_cut_between_rows();
 test_an_accent_past_the_width_keeps_its_letter();
 test_a_letter_longer_than_a_row_is_cut_between_accents();
 test_the_output_is_cut_by_cells_and_after_a_blank();
 test_latin1_bytes_at_the_width_are_kept();
 test_carriage_return_ends_no_line();
 test_the_row_comes_back_exactly();
 test_a_write_inside_a_bracket_keeps_its_order();
 test_the_cursor_is_at_the_end_of_the_half_line();
 if (fails) {
  printf("%d failure(s)\n", fails);
  return(1);
 }
 printf("test_progrow: ok\n");
 return(0);
}
