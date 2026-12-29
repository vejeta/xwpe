/* test_asktext.c -- unit test for the places of a question's answers in a text (we_asktext.c).
 *
 * Links we_asktext.c and we_askkey.c; the screen, the windows and their texts are records here.  What the user
 * would see go wrong if it broke: a click on something that only looks like an answer, or that stands where one
 * was, says yes for him.
 */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>

#include "../config.h"
#include "../keys.h"
#include "../messages.h"
#include "../model.h"
#include "../edit.h"
#include "../we_buffer.h"
#include "../we_grid.h"
#include "../we_askkey.h"
#include "../we_asktext.h"

#define COLS 60
#define ROWS 12
#define TEXT_ROWS 4
#define ROW_BYTES 64
#define QUESTION_ROW 2
#define ANSWERS "y = enable  n = not now"
#define ANSWERS_AT 3                       /* the question's row begins with ">> " */
#define NO_AT (ANSWERS_AT + 12)
#define PANE_LEFT 4
#define PANE_TOP 3
#define ANSWER_Y (PANE_TOP + 1 + QUESTION_ROW)
#define YES_X (PANE_LEFT + 1 + ANSWERS_AT)
#define NO_X (PANE_LEFT + 1 + NO_AT)

static SCREENCELL s_screen[COLS * ROWS];
static WpeGrid s_grid = { COLS, ROWS, s_screen, s_screen, NULL, NULL };
const WpeGrid *const wpe_grid_now = &s_grid;

static ECNT s_editor;
ECNT *WpeEditor = &s_editor;

static unsigned char s_bytes[TEXT_ROWS][ROW_BYTES];
static STRING s_rows[TEXT_ROWS];
static BUFFER s_pane_text, s_file_text;
static FENSTER s_pane, s_file;
static const WpeNetWord s_words[] = { { NULL, 0, 0 } };
static int s_fails, s_checks;

#define YES 'y'
#define NO  'n'

/* ---- what we_asktext.c asks of the editor ---- */

BUFFER *e_window_text(const FENSTER *f)
{
 return f == &s_pane ? &s_pane_text : &s_file_text;
}

void e_buffer_rows_moved_tell(WpeRowsMoved told)
{
 (void)told;
}

void wpe_box_shown_window(WpeBoxShown *out, int left, int top, int right, int bottom, int front, unsigned long number)
{
 (void)out; (void)left; (void)top; (void)right; (void)bottom; (void)front; (void)number;
}

/* ---- the desk ---- */

static void check(const char *what, int ok)
{
 s_checks++;
 if (ok)
  return;
 s_fails++;
 fprintf(stderr, "FAIL: %s\n", what);
}

static void window_at(FENSTER *f, int left, int top, int right, int bottom)
{
 f->a.x = left;
 f->a.y = top;
 f->e.x = right;
 f->e.y = bottom;
}

static void row_says(int y, const char *words)
{
 int len = (int)strlen(words);

 memcpy(s_bytes[y], words, (size_t)len);
 s_bytes[y][len] = WPE_WR;
 s_bytes[y][len + 1] = '\0';
 s_rows[y].s = s_bytes[y];
 s_rows[y].len = len;
 s_rows[y].nrc = len + 1;
}

/** paint - The pane's rows on the screen, as the painter of the rows draws them. */
static void paint(void)
{
 int y, k;

 wpe_asktext_paint_begins(&s_pane);
 for (y = 0; y < TEXT_ROWS; y++)
 {
  int sy = PANE_TOP + 1 + y, wanted = wpe_asktext_row_begins(&s_pane, y, sy);

  for (k = 0; k < s_rows[y].len; k++)
  {
   s_screen[sy * COLS + PANE_LEFT + 1 + k].ch = s_bytes[y][k];
   if (wanted)
    wpe_asktext_cell(k, PANE_LEFT + 1 + k, sy);
  }
 }
}

/** asked - A question whose row is written, painted and open, in the only window. */
static void asked(void)
{
 int i;

 for (i = 0; i < COLS * ROWS; i++)
  s_screen[i].ch = ' ';
 row_says(0, "his words");
 row_says(1, ">> " ANSWERS);               /* the same words, of nobody's question */
 row_says(QUESTION_ROW, ">> " ANSWERS);
 row_says(3, "");
 s_pane_text.bf = s_rows;
 s_pane_text.mxlines = TEXT_ROWS;
 window_at(&s_pane, PANE_LEFT, PANE_TOP, COLS - 2, ROWS - 1);
 s_editor.f[1] = &s_pane;
 s_editor.mxedt = 1;
 wpe_asktext_begin();
 wpe_asktext_line(&s_pane, QUESTION_ROW, ANSWERS, "YN", s_words);
 wpe_asktext_open();
 paint();
}

static int answers_known(void)
{
 int n = 0, key, x, y, w;

 while (wpe_asktext_nth(n, &key, &x, &y, &w))
  n++;
 return n;
}

/* ---- the checks ---- */

static void the_words_are_the_answers(void)
{
 asked();
 check("the y is the yes", wpe_asktext_key_at(YES_X, ANSWER_Y) == YES);
 check("the n is the no", wpe_asktext_key_at(NO_X, ANSWER_Y) == NO);
 check("the cell before them is nothing", wpe_asktext_key_at(YES_X - 1, ANSWER_Y) == 0);
 check("the same words in the row above are nothing", wpe_asktext_key_at(YES_X, ANSWER_Y - 1) == 0);
}

static void a_cell_that_shows_something_else_is_no_answer(void)
{
 asked();
 s_screen[ANSWER_Y * COLS + YES_X + 2].ch = '#';
 check("a letter of the yes is drawn over", wpe_asktext_key_at(YES_X, ANSWER_Y) == 0);
 check("the no is whole", wpe_asktext_key_at(NO_X, ANSWER_Y) == NO);
}

static void an_answer_under_another_window_is_none(void)
{
 asked();
 window_at(&s_file, 0, 0, COLS - 1, ROWS - 1);
 s_editor.f[2] = &s_file;
 s_editor.mxedt = 2;
 check("another window shows the same words there", wpe_asktext_key_at(YES_X, ANSWER_Y) == 0);
 s_editor.f[1] = &s_file;
 s_editor.f[2] = &s_pane;
 check("the pane in front of it answers", wpe_asktext_key_at(YES_X, ANSWER_Y) == YES);
}

static void a_row_with_other_words_has_no_answers(void)
{
 asked();
 row_says(QUESTION_ROW, ">> y = enable  n = not yet");
 paint();
 check("a row that ends in other words has no places", answers_known() == 0);
}

static void a_question_that_is_over_has_no_answers(void)
{
 asked();
 check("two answers are known", answers_known() == 2);
 wpe_asktext_end();
 check("none when it is over", answers_known() == 0);
 paint();
 check("nor at the next paint", answers_known() == 0 && wpe_asktext_key_at(YES_X, ANSWER_Y) == 0);
}

static void the_rows_of_the_next_question_outlive_the_end_of_the_one_before(void)
{
 asked();
 wpe_asktext_begin();
 wpe_asktext_line(&s_pane, QUESTION_ROW, ANSWERS, "YN", s_words);
 wpe_asktext_end();
 wpe_asktext_open();
 paint();
 check("its yes", wpe_asktext_key_at(YES_X, ANSWER_Y) == YES);
}

int main(void)
{
 the_words_are_the_answers();
 a_cell_that_shows_something_else_is_no_answer();
 an_answer_under_another_window_is_none();
 a_row_with_other_words_has_no_answers();
 a_question_that_is_over_has_no_answers();
 the_rows_of_the_next_question_outlive_the_end_of_the_one_before();
 if (s_fails) { fprintf(stderr, "test_asktext: %d of %d failed\n", s_fails, s_checks); return 1; }
 printf("test_asktext: %d checks\n", s_checks);
 return 0;
}
