/* we_synrow.c -- the one owner of "what is a row of source text inside of".
   See we_synrow.h.

   The rules of the walk are the painter's rules as they were before this
   owner existed, byte for byte, with one change: every read is kept inside
   the row and inside the rule's strings (see syn_byte and syn_delimiter_at).

   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#include <ctype.h>
#include <string.h>
#include "we_synrow.h"

/* What the walk is inside of at the byte it is about to step over.  Number,
   word and line comment are states of the walk only: they are never handed on
   to the next row.  The four that can be handed on keep the values the
   windows have always stored (0, 1, 2, 4, 5). */
enum {
 SYN_CODE = WPE_SYN_START,
 SYN_STRING = 1,
 SYN_CHAR = 2,
 SYN_NUMBER = 3,
 SYN_BLOCK = 4,
 SYN_DIRECTIVE = 5,
 SYN_WORD = 6,
 SYN_LINE = 7
};

/** A state that is handed on is one of these kinds, plus the bit below. */
#define SYN_KIND_MASK 0x0f

/** Set on a state whose block comment, string or character constant sits
 *  inside a preprocessor directive: when it closes the row is a directive
 *  again.  The walk's end sets it (syn_open_state) and a walk's start
 *  honours it, so a comment or string opened in a directive hands the
 *  directive on with it. */
#define SYN_IN_DIRECTIVE_BIT 0x100

/** Set on a block-comment state whose comment opened after text on its row
 *  (`int c0; slash-star open`).  The compiler reads a # after the comment as
 *  a directive only when no token came before it on the row the comment
 *  opened on, so a row that closes such a comment starts no directive.  The
 *  bit rides across every row of the comment. */
#define SYN_AFTER_TEXT_BIT 0x200

static int syn_opens_string(const WpeSynWalk *w, int at);
static int syn_opens_char(const WpeSynWalk *w, int at);

/** The character that is no character: what a read past the row answers. */
#define SYN_NO_BYTE 0

/** No comment is open: the delimiter that opened it ends before the row. */
#define SYN_NO_COMMENT (-1)

/** The end-comment index that says the language has no end delimiter. */
#define SYN_NO_END (-1)

/**
 * syn_text - A rule's string, "" when the rule has none.
 * @s: the string a rule field holds.
 *
 * A rule written by hand (a test, a built-in) may leave a delimiter NULL; the
 * walk then sees a language without that delimiter.
 */
static const unsigned char *syn_text(const unsigned char *s)
{
 static const unsigned char empty[] = "";

 return s ? s : empty;
}

/**
 * syn_byte - The byte at @i of the row, SYN_NO_BYTE outside it.
 * @w: the walk; @i: an index.
 *
 * The one way the walk looks at the row, so a delimiter longer than what is
 * left of the row, or a word at the row's end, can never make it read past
 * the text.
 */
static int syn_byte(const WpeSynWalk *w, int i)
{
 if (i < 0 || i >= w->len)
  return SYN_NO_BYTE;
 return w->bytes[i];
}

/**
 * syn_word_char - Whether @c belongs to a name.
 * @c: a byte.
 */
static int syn_word_char(int c)
{
 return isalnum(c) || c == '_';
}

/**
 * syn_word_start - Whether a name could start at byte @at.
 * @w: the walk; @at: an index.
 */
static int syn_word_start(const WpeSynWalk *w, int at)
{
 return at == 0 || !syn_word_char(syn_byte(w, at - 1));
}

/**
 * syn_delimiter_at - Whether the delimiter @delim stands at byte @at.
 * @w: the walk; @delim: a rule's delimiter; @at: an index.
 *
 * An empty delimiter stands nowhere, and one that would run past the end of
 * the row is not there.  (A NUL in the text used to match the terminator of
 * an empty delimiter and read what lies after it.)
 */
static int syn_delimiter_at(const WpeSynWalk *w, const unsigned char *delim,
                            int at)
{
 int i;

 if (delim[0] == '\0')
  return 0;
 for (i = 0; delim[i]; i++)
  if (at + i >= w->len || w->bytes[at + i] != delim[i])
   return 0;
 return 1;
}

/**
 * syn_delimiter_end - The index of the last byte of the delimiter at @at.
 * @delim: a delimiter syn_delimiter_at found.
 */
static int syn_delimiter_end(const unsigned char *delim, int at)
{
 return at + (int)strlen((const char *)delim) - 1;
}

/**
 * syn_start_mode - What a state handed on by the row above means for the walk.
 * @start: a state; @directive_row: receives whether a directive surrounds it.
 *
 * Return: the mode the walk starts in; WPE_SYN_START for a value this owner
 * never handed out.  A line comment is handed on only for a language whose
 * rule splices lines, so for any other rule that state reads as code.
 */
static int syn_start_mode(const WpeSyntaxRule *rule, WpeSynState start,
                          int *directive_row)
{
 int kind = start & SYN_KIND_MASK;
 int bit = (start & SYN_IN_DIRECTIVE_BIT) != 0;

 *directive_row = 0;
 if (start & ~(SYN_KIND_MASK | SYN_IN_DIRECTIVE_BIT | SYN_AFTER_TEXT_BIT))
  return SYN_CODE;
 if ((start & SYN_AFTER_TEXT_BIT) && (kind != SYN_BLOCK || bit))
  return SYN_CODE;
 if (kind == SYN_LINE) {
  if (!rule->line_splice || (start & ~SYN_KIND_MASK))
   return SYN_CODE;
  return SYN_LINE;
 }
 if (kind == SYN_DIRECTIVE) {
  *directive_row = 1;
  return SYN_DIRECTIVE;
 }
 if (kind == SYN_STRING || kind == SYN_CHAR || kind == SYN_BLOCK) {
  *directive_row = bit;
  return kind;
 }
 return SYN_CODE;
}

/**
 * syn_row_starts_in_code - Whether a directive could still start on this row.
 * @w: the walk, with its mode and directive flag set from the start state;
 * @start: that state.
 *
 * A row that begins in code does, and so does one that begins inside a block
 * comment outside a directive: the compiler drops the comment before it looks
 * for a directive, so `   b *-slash #define Y 7` defines Y.  That holds only
 * when the comment opened with nothing before it on its row (@start has no
 * SYN_AFTER_TEXT_BIT): after `int c0; slash-star open` a # is plain code.
 */
static int syn_row_starts_in_code(const WpeSynWalk *w, WpeSynState start)
{
 if (w->mode == SYN_CODE)
  return 1;
 return w->mode == SYN_BLOCK && !w->directive_row &&
        !(start & SYN_AFTER_TEXT_BIT);
}

void wpe_syn_walk_begin(WpeSynWalk *w, const WpeSyntaxRule *rule,
                        const unsigned char *bytes, int len,
                        WpeSynState start)
{
 w->rule = rule;
 w->bytes = bytes;
 w->len = len < 0 ? 0 : len;
 w->at = 0;
 w->mode = syn_start_mode(rule, start, &w->directive_row);
 w->row_starts_in_code = syn_row_starts_in_code(w, start);
 w->text_seen = 0;
 w->escaped = 0;
 w->comment_start_end = SYN_NO_COMMENT;
}

/**
 * syn_constant_class - The class of a string or character constant: a
 * constant in code, part of the directive inside one.
 * @w: the walk.
 *
 * A directive keeps its own colour all along, so a string in a #define does
 * not look like a string of the program.
 */
static WpeSynClass syn_constant_class(const WpeSynWalk *w)
{
 return w->directive_row ? WPE_SYN_DIRECTIVE : WPE_SYN_CONSTANT;
}

/**
 * syn_class_of_mode - The class of the cells that are in the walk's mode
 * with no byte of their own.
 * @w: the walk.
 */
static WpeSynClass syn_class_of_mode(const WpeSynWalk *w)
{
 int mode = w->mode;

 if (mode == SYN_LINE || mode == SYN_BLOCK)
  return WPE_SYN_COMMENT;
 if (mode == SYN_STRING || mode == SYN_CHAR)
  return syn_constant_class(w);
 if (mode == SYN_DIRECTIVE)
  return WPE_SYN_DIRECTIVE;
 return WPE_SYN_TEXT;
}

WpeSynClass wpe_syn_walk_rest(const WpeSynWalk *w)
{
 return syn_class_of_mode(w);
}

/**
 * syn_special_column_hit - Whether the byte at @at, in the language's special
 * column, is one of the characters that make the row a comment (Fortran's C
 * and * in column 1).
 * @w: the walk; @at: the index of the byte being stepped.
 */
static int syn_special_column_hit(const WpeSynWalk *w, int at)
{
 const unsigned char *special = syn_text(w->rule->special_comment);
 int upper;
 int i;

 if (at != w->rule->special_column)
  return 0;
 upper = toupper(syn_byte(w, at));
 for (i = 0; special[i] && special[i] != upper; i++)
  ;
 return special[i] != '\0';
}

/**
 * syn_open_block_comment - Enter a block comment that starts at @at.
 * @w: the walk; @at: the index of its first byte.
 */
static void syn_open_block_comment(WpeSynWalk *w, int at)
{
 w->mode = SYN_BLOCK;
 w->comment_start_end = syn_delimiter_end(syn_text(w->rule->begin_comment), at);
}

/**
 * syn_closes_block_comment - Whether the byte at @at ends the open block
 * comment.
 * @w: the walk; @at: the index of the byte.
 *
 * The end delimiter must start after the one that opened the comment, so
 * the slash of a slash-star does not close the star-slash it begins.  A
 * language with no end delimiter never closes the comment (it used to read
 * the byte before the empty string).
 */
static int syn_closes_block_comment(const WpeSynWalk *w, int at)
{
 const unsigned char *end = syn_text(w->rule->end_comment);
 int last = (int)strlen((const char *)end) - 1;
 int j;

 if (last == SYN_NO_END)
  return 0;
 if (!(last < at - w->comment_start_end && w->bytes[at] == end[last]))
  return 0;
 for (j = 1; j <= last && at - j >= 0 && w->bytes[at - j] == end[last - j]; j++)
  ;
 return j > last;
}

/**
 * syn_opens_char_in_directive - Whether the byte at @at starts a character
 * constant inside a directive.
 * @w: the walk; @at: the index of the byte.
 *
 * Only a language that bounds its constants reads them in a directive: a
 * stray apostrophe in `#error don't` is then plain text.  With no span
 * (char-span=0) the directive is read as the original did, so an apostrophe
 * there swallows nothing and a comment after it still opens.
 */
static int syn_opens_char_in_directive(const WpeSynWalk *w, int at)
{
 return w->rule->char_constant_span > 0 && w->bytes[at] != 0 &&
        syn_opens_char(w, at);
}

/**
 * syn_in_directive - Step a byte of a preprocessor directive.
 * @w: the walk; @at: the index of the byte.
 *
 * A directive knows comments, strings and character constants, as the
 * compiler reads them: a comment marker inside a string of a #define opens
 * no comment.  The string and the constant keep the directive's colour.
 */
static WpeSynClass syn_in_directive(WpeSynWalk *w, int at)
{
 if (w->bytes[at] != 0 && syn_opens_string(w, at))
  w->mode = SYN_STRING;
 else if (syn_opens_char_in_directive(w, at))
  w->mode = SYN_CHAR;
 else if (syn_delimiter_at(w, syn_text(w->rule->begin_comment), at))
  syn_open_block_comment(w, at);
 else if (syn_delimiter_at(w, syn_text(w->rule->line_comment), at))
  w->mode = SYN_LINE;
 return syn_class_of_mode(w);
}

/**
 * syn_close_on - Leave a string or character constant when @at is its
 * unescaped closing delimiter.
 * @w: the walk; @at: the index of the byte; @closer: the delimiter byte.
 */
static void syn_close_on(WpeSynWalk *w, int at, int closer)
{
 if (w->bytes[at] == closer && !w->escaped)
  w->mode = w->directive_row ? SYN_DIRECTIVE : SYN_CODE;
}

/**
 * syn_word_matches - Whether the word @word stands at @at, with the case
 * rule of the language and a word boundary after it.
 * @w: the walk; @word: a reserved word or a line-comment word; @at: the index.
 * @insensitive: the language ignores case.
 */
static int syn_word_matches(const WpeSynWalk *w, const unsigned char *word,
                            int at, int insensitive)
{
 int i;
 int c;

 for (i = 0; word[i]; i++) {
  c = syn_byte(w, at + i);
  if (insensitive)
   c = toupper(c);
  if (word[i] != c)
   return 0;
 }
 return !isalnum(syn_byte(w, at + i)) && syn_byte(w, at + i) != '_';
}

/**
 * syn_is_line_comment_word - Whether the language's word for a comment (REM)
 * stands at @at.
 * @w: the walk; @at: the index of its first letter.
 *
 * A language with no such word has an empty line-comment string, which
 * stands nowhere.
 */
static int syn_is_line_comment_word(const WpeSynWalk *w, int at)
{
 const unsigned char *word = syn_text(w->rule->line_comment);
 int i;
 int c;

 if (word[0] == '\0')
  return 0;
 for (i = 0; word[i]; i++) {
  c = syn_byte(w, at + i);
  if (w->rule->insensitive ? toupper(word[i]) != toupper(c) : word[i] != c)
   return 0;
 }
 return !isalnum(syn_byte(w, at + i)) && syn_byte(w, at + i) != '_';
}

/**
 * syn_is_reserved_word - Whether a reserved word of the language stands at
 * @at.
 * @w: the walk; @at: the index of the first letter.
 *
 * The word list is sorted, so the search stops once the first letters pass.
 */
static int syn_is_reserved_word(const WpeSynWalk *w, int at)
{
 unsigned char **list = w->rule->reserved_word;
 int insensitive = w->rule->insensitive != 0;
 int first = syn_byte(w, at);
 int i;

 if (insensitive)
  first = toupper(first);
 if (!list)
  return 0;
 for (i = 0; list[i] && list[i][0] < first; i++)
  ;
 for (; list[i] && list[i][0] == first; i++)
  if (syn_word_matches(w, list[i], at, insensitive))
   return 1;
 return 0;
}

/**
 * syn_word_class - Step a letter in code: a word that starts here is a
 * comment word or a reserved word, anything else is text.
 * @w: the walk; @at: the index of the letter.
 */
static WpeSynClass syn_word_class(WpeSynWalk *w, int at)
{
 if (syn_word_start(w, at)) {
  if (syn_is_line_comment_word(w, at))
   w->mode = SYN_LINE;
  else if (syn_is_reserved_word(w, at))
   w->mode = SYN_WORD;
 }
 if (w->mode == SYN_WORD)
  return WPE_SYN_KEYWORD;
 return syn_class_of_mode(w);
}

/**
 * syn_is_long_operator - Whether an operator of more than one character
 * stands at @at.
 * @w: the walk; @at: the index.
 */
static int syn_is_long_operator(const WpeSynWalk *w, int at)
{
 unsigned char **list = w->rule->long_operator;
 int first = syn_byte(w, at);
 int i;
 int j;

 if (!list)
  return 0;
 for (i = 0; list[i] && list[i][0] < first; i++)
  ;
 for (; list[i] && list[i][0] == first; i++) {
  for (j = 0; list[i][j] &&
       list[i][j] == (w->rule->insensitive ? toupper(syn_byte(w, at + j))
                                           : syn_byte(w, at + j)); j++)
   ;
  if (!list[i][j])
   return 1;
 }
 return 0;
}

/**
 * syn_is_single_operator - Whether byte @c is one of the language's
 * one-character operators.
 * @w: the walk; @c: a byte.
 */
static int syn_is_single_operator(const WpeSynWalk *w, int c)
{
 const unsigned char *ops = syn_text(w->rule->single_operator);
 int i;

 for (i = 0; ops[i] && c != ops[i]; i++)
  ;
 return ops[i] != '\0';
}

/**
 * syn_utf8_length - How many bytes the character at @at takes.
 * @w: the walk; @at: the index of its first byte.
 *
 * A lead byte and the continuation bytes (10xxxxxx) after it that lie inside
 * the row; a stray continuation byte is a character of its own.
 */
static int syn_utf8_length(const WpeSynWalk *w, int at)
{
 int n = 1;

 if (syn_byte(w, at) < 0xc0)
  return 1;
 while (at + n < w->len && (w->bytes[at + n] & 0xc0) == 0x80)
  n++;
 return n;
}

/**
 * syn_escaped_constant_closes - Whether an escape follows the apostrophe at
 * @at and an unescaped closing apostrophe comes soon after it.
 * @w: the walk; @at: the index of the opening apostrophe.
 *
 * What makes '\'', '\\', '\x41' and '\u{10FFFF}' constants: the close is
 * looked for inside WPE_SYN_ESCAPE_SPAN bytes, and a quoting character takes
 * the byte after it with it.
 */
static int syn_escaped_constant_closes(const WpeSynWalk *w, int at)
{
 int quote = w->rule->quoting_char;
 int j = at + 1;

 if (quote == 0 || syn_byte(w, j) != quote)
  return 0;
 while (j - at <= WPE_SYN_ESCAPE_SPAN && j < w->len) {
  if (w->bytes[j] == quote)
   j += 2;
  else if (w->bytes[j] == w->rule->char_constant)
   return 1;
  else
   j++;
 }
 return 0;
}

/**
 * syn_short_constant_closes - Whether 1 to the language's span of characters,
 * none of them the delimiter or a quoting character, lie between the
 * apostrophe at @at and a closing apostrophe.
 * @w: the walk; @at: the index of the opening apostrophe.
 *
 * What makes 'a', 'e-acute' and 'RIFF' constants and keeps a Rust lifetime
 * ('a in &'a str, 'a, 'b in a generic list) and a Scala symbol plain text.
 */
static int syn_short_constant_closes(const WpeSynWalk *w, int at)
{
 int j = at + 1;
 int count = 0;
 int c;

 while (count < w->rule->char_constant_span) {
  c = syn_byte(w, j);
  if (j >= w->len || c == w->rule->char_constant ||
      (w->rule->quoting_char && c == w->rule->quoting_char))
   break;
  j += syn_utf8_length(w, j);
  count++;
 }
 return count >= 1 && j < w->len && w->bytes[j] == w->rule->char_constant;
}

/**
 * syn_opens_char_constant - Whether the apostrophe at @at starts a character
 * constant.
 * @w: the walk; @at: the index of the apostrophe, in code.
 *
 * A language that gives no span (0) keeps the old reading: it always does.
 * Otherwise the constant must close in sight, so a lifetime, a symbol or a
 * stray apostrophe is plain text and cannot swallow the rest of the row or
 * the comment that follows it.
 */
static int syn_opens_char_constant(const WpeSynWalk *w, int at)
{
 if (w->rule->char_constant_span <= 0)
  return 1;
 return syn_escaped_constant_closes(w, at) ||
        syn_short_constant_closes(w, at);
}

/**
 * syn_opens_string - Whether the byte at @at starts a string.
 * @w: the walk; @at: the index of the byte.
 *
 * The language's string character opens one unless the byte before is a
 * quoting character that takes it (a shell's backslash-quote is a quote
 * mark, not the start of a string).
 */
static int syn_opens_string(const WpeSynWalk *w, int at)
{
 return w->bytes[at] == w->rule->string_constant && !w->escaped;
}

/**
 * syn_opens_char - Whether the byte at @at starts a character constant.
 * @w: the walk; @at: the index of the byte.
 *
 * The language's character-constant character, not taken by a quoting
 * character before it, with its close in sight when the language bounds
 * its constants.
 */
static int syn_opens_char(const WpeSynWalk *w, int at)
{
 return w->bytes[at] == w->rule->char_constant && !w->escaped &&
        syn_opens_char_constant(w, at);
}

/**
 * syn_opens_directive - Whether a preprocessor character here starts a
 * directive.
 * @w: the walk.
 *
 * Only the first thing on a row that began in code does: a # in the middle
 * of a row is the language's own (Scala's A#B, Rust's r#"x"#), and a row that
 * began inside a comment or string is not a place a directive can start.
 */
static int syn_opens_directive(const WpeSynWalk *w)
{
 return w->row_starts_in_code && !w->text_seen;
}

/**
 * syn_symbol_class - Step a byte of code that is no letter, digit or blank:
 * an opener, an operator or a plain symbol.
 * @w: the walk; @at: the index of the byte.
 */
static WpeSynClass syn_symbol_class(WpeSynWalk *w, int at)
{
 int c = w->bytes[at];

 if (syn_opens_string(w, at)) {
  w->mode = SYN_STRING;
  return syn_constant_class(w);
 }
 if (syn_opens_char(w, at)) {
  w->mode = SYN_CHAR;
  return syn_constant_class(w);
 }
 if (c == w->rule->preproc_cmd && syn_opens_directive(w)) {
  w->mode = SYN_DIRECTIVE;
  w->directive_row = 1;
  return WPE_SYN_DIRECTIVE;
 }
 w->mode = SYN_CODE;
 if (syn_delimiter_at(w, syn_text(w->rule->begin_comment), at))
  syn_open_block_comment(w, at);
 else if (syn_delimiter_at(w, syn_text(w->rule->line_comment), at))
  w->mode = SYN_LINE;
 else if (syn_is_long_operator(w, at))
  w->mode = SYN_WORD;
 if (w->mode != SYN_CODE)
  return w->mode == SYN_WORD ? WPE_SYN_KEYWORD : WPE_SYN_COMMENT;
 return syn_is_single_operator(w, c) ? WPE_SYN_KEYWORD : WPE_SYN_TEXT;
}

/**
 * syn_digit_class - Step a digit in code: it starts a number unless it ends a
 * name (x1).
 * @w: the walk; @at: the index of the digit.
 */
static WpeSynClass syn_digit_class(WpeSynWalk *w, int at)
{
 if (syn_word_start(w, at)) {
  w->mode = SYN_NUMBER;
  return WPE_SYN_CONSTANT;
 }
 return WPE_SYN_TEXT;
}

/**
 * syn_code_class - Step a byte while the walk is in code, a number or a word.
 * @w: the walk; @at: the index of the byte.
 */
static WpeSynClass syn_code_class(WpeSynWalk *w, int at)
{
 int c = w->bytes[at];

 if (at >= w->rule->comment_column) {
  w->mode = SYN_LINE;
  return WPE_SYN_COMMENT;
 }
 if (isdigit(c))
  return syn_digit_class(w, at);
 if (isalpha(c))
  return syn_word_class(w, at);
 if (isspace(c)) {
  w->mode = SYN_CODE;
  return WPE_SYN_TEXT;
 }
 return syn_symbol_class(w, at);
}

/**
 * syn_is_number_separator - Whether the byte at @at, inside a number, is the
 * language's digit separator (C++14 writes 1'000'000).
 * @w: the walk; @at: the index of the byte.
 *
 * It belongs to the number only when a letter or digit follows, so a
 * closing apostrophe after a number is not swallowed.
 */
static int syn_is_number_separator(const WpeSynWalk *w, int at)
{
 return w->rule->number_separator != 0 &&
        w->bytes[at] == w->rule->number_separator &&
        isalnum(syn_byte(w, at + 1));
}

/**
 * syn_class_and_move - Decide the class of the byte at @at and move the walk's
 * mode on.
 * @w: the walk; @at: the index of the byte.
 */
static WpeSynClass syn_class_and_move(WpeSynWalk *w, int at)
{
 int c = w->bytes[at];

 if (syn_special_column_hit(w, at))
  w->mode = SYN_LINE;
 if (w->mode == SYN_WORD && syn_word_char(c))
  return WPE_SYN_KEYWORD;
 if (w->mode == SYN_LINE)
  return WPE_SYN_COMMENT;
 if (w->mode == SYN_NUMBER && (isalnum(c) || c == '.' ||
                               syn_is_number_separator(w, at)))
  return WPE_SYN_CONSTANT;
 if (w->mode == SYN_DIRECTIVE)
  return syn_in_directive(w, at);
 if (w->mode == SYN_STRING) {
  syn_close_on(w, at, w->rule->string_constant);
  return syn_constant_class(w);
 }
 if (w->mode == SYN_CHAR) {
  syn_close_on(w, at, w->rule->char_constant);
  return syn_constant_class(w);
 }
 if (w->mode == SYN_BLOCK) {
  if (syn_closes_block_comment(w, at))
   w->mode = w->directive_row ? SYN_DIRECTIVE : SYN_CODE;
  return WPE_SYN_COMMENT;
 }
 return syn_code_class(w, at);
}

WpeSynClass wpe_syn_walk_step(WpeSynWalk *w)
{
 WpeSynClass class;
 int c;

 if (w->at >= w->len)
  return wpe_syn_walk_rest(w);
 c = w->bytes[w->at];
 class = syn_class_and_move(w, w->at);
 if (!w->text_seen && !isspace(c) && class != WPE_SYN_COMMENT)
  w->text_seen = 1;
 w->escaped = (c == w->rule->quoting_char) ? !w->escaped : 0;
 w->at++;
 return class;
}

/**
 * syn_ends_in_escaped_continue - Whether the row ends in the language's
 * continue character acting as an escape (a backslash before the row break).
 * @w: the walk, stepped over the whole row.
 *
 * Only a continue character that is also the language's quoting character
 * carries a string or a directive to the next row; BASIC's underscore and a
 * lone colon do not.
 */
static int syn_ends_in_escaped_continue(const WpeSynWalk *w)
{
 return w->escaped && w->len > 0 &&
        w->bytes[w->len - 1] == w->rule->continue_char;
}

/**
 * syn_carries_open_state - Whether a string, character constant or directive
 * left open at the row's end runs into the next row.
 * @w: the walk, stepped over the whole row.
 */
static int syn_carries_open_state(const WpeSynWalk *w)
{
 return w->rule->continue_column >= 0 || syn_ends_in_escaped_continue(w);
}

/**
 * syn_line_comment_continues - Whether a comment to the end of the row runs
 * into the next row.
 * @w: the walk, stepped over the whole row, in a line comment.
 *
 * In C and C++ a backslash at the end of a `//` comment splices the next row
 * onto it (the compiler removes the backslash and the row break before it
 * reads comments), so `// c \` followed by `#define G 1` defines nothing.
 * Only a language whose rule says so (line_splice) reads it that way.
 */
static int syn_line_comment_continues(const WpeSynWalk *w)
{
 return w->rule->line_splice && syn_ends_in_escaped_continue(w);
}

/**
 * syn_block_opened_after_text - Whether the block comment the row leaves open
 * opened after a token on its row.
 * @w: the walk, stepped over the whole row, in a block comment.
 *
 * A comment that opened with nothing before it on its row (no token seen and
 * the row itself began in code) lets the row that closes it start a
 * directive; any other does not, and its state says so (SYN_AFTER_TEXT_BIT).
 */
static int syn_block_opened_after_text(const WpeSynWalk *w)
{
 if (w->mode != SYN_BLOCK || w->directive_row)
  return 0;
 return !(w->row_starts_in_code && !w->text_seen);
}

/**
 * syn_open_state - The state that hands the walk's open comment, string,
 * constant or directive to the next row.
 * @w: the walk, stepped over the whole row.
 *
 * A string or comment that sits inside a directive carries the directive
 * with it, so when it closes on the next row the row is still the
 * directive's and its colour does not fall back to code.
 */
static WpeSynState syn_open_state(const WpeSynWalk *w)
{
 if (w->mode != SYN_DIRECTIVE && w->directive_row)
  return w->mode | SYN_IN_DIRECTIVE_BIT;
 if (syn_block_opened_after_text(w))
  return w->mode | SYN_AFTER_TEXT_BIT;
 return w->mode;
}

WpeSynState wpe_syn_walk_end(WpeSynWalk *w)
{
 while (w->at < w->len)
  wpe_syn_walk_step(w);
 if (w->mode == SYN_BLOCK)
  return syn_open_state(w);
 if ((w->mode == SYN_STRING || w->mode == SYN_CHAR ||
      w->mode == SYN_DIRECTIVE) && syn_carries_open_state(w))
  return syn_open_state(w);
 if (w->mode == SYN_LINE && syn_line_comment_continues(w))
  return SYN_LINE;
 return WPE_SYN_START;
}

/**
 * syn_row_has_opener - Whether a byte of the row could begin a string, a
 * character constant, a block comment or a directive.
 * @rule: the language; @bytes/@len: the row.
 *
 * Only those four can leave a state to the next row.  The first byte of the
 * language's block-comment opener stands for the whole opener: a row that
 * has none of the four bytes has no such opener, whatever the rest of the
 * rule says.  A language with no string or constant character names NUL, so
 * a NUL in the text counts as an opener there, as it does in the walk.
 */
static int syn_row_has_opener(const WpeSyntaxRule *rule,
                              const unsigned char *bytes, int len)
{
 const unsigned char *begin = syn_text(rule->begin_comment);
 int i;

 for (i = 0; i < len; i++)
  if (bytes[i] == rule->string_constant ||
      bytes[i] == rule->char_constant ||
      bytes[i] == rule->preproc_cmd ||
      (begin[0] != '\0' && bytes[i] == begin[0]))
   return 1;
 return 0;
}

/**
 * syn_ends_without_state - Whether a row that starts in @start hands nothing
 * on, so the next row starts afresh, without a step over its bytes.
 * @rule/@bytes/@len/@start: the row, as wpe_syn_row_end takes them.
 *
 * Opening a big file or pasting a block asks for the state of every row and
 * wants no colour.  A row that starts in code and holds no opener byte cannot
 * end inside a string, a constant, a block comment or a directive, so it ends
 * in WPE_SYN_START, which the walk would also have said (the fuzz of
 * tests/test_synrow.c steps every byte of every row to prove it).
 */
static int syn_ends_without_state(const WpeSyntaxRule *rule,
                                  const unsigned char *bytes, int len,
                                  WpeSynState start)
{
 int directive_row;

 if (syn_start_mode(rule, start, &directive_row) != SYN_CODE)
  return 0;
 return !syn_row_has_opener(rule, bytes, len);
}

WpeSynState wpe_syn_row_end(const WpeSyntaxRule *rule,
                            const unsigned char *bytes, int len,
                            WpeSynState start)
{
 WpeSynWalk w;

 if (syn_ends_without_state(rule, bytes, len, start))
  return WPE_SYN_START;
 wpe_syn_walk_begin(&w, rule, bytes, len, start);
 return wpe_syn_walk_end(&w);
}

int wpe_syn_row_continues(const WpeSyntaxRule *rule, const unsigned char *bytes,
                          int len, int ends_line)
{
 int column = rule->continue_column;

 if (column < 0)
  return 1;
 if (column < len)
  return !isspace(bytes[column]);
 if (column == len && ends_line)
  return 0;
 return 1;
}

int wpe_syn_rule_marks_continued_rows(const WpeSyntaxRule *rule)
{
 return rule->continue_column >= 0;
}

int wpe_syn_state_is_directive(WpeSynState state)
{
 return (state & SYN_KIND_MASK) == SYN_DIRECTIVE ||
        (state & SYN_IN_DIRECTIVE_BIT) != 0;
}
