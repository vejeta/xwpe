/* we_rowfind_dialect.c -- the expression Find is typed in, said in PCRE2's
 * syntax.  Text in, text out: see we_rowfind_dialect.h for the rule.
 *
 * The reader follows the grammar glibc's regcomp reads under REG_EXTENDED
 * (an expression is alternatives of branches, a branch is pieces, a piece
 * is an atom and its repeats), so that what is refused, what is a plain
 * character and which back-references exist are the same questions with the
 * same answers.  Each piece is written for PCRE2 as soon as it is read.
 */
#include <stdio.h>
#include <string.h>

#include "we_rowfind_dialect.h"

#define DIALECT_ASCII_LIMIT 0x80
#define DIALECT_MAX_SCALAR 0x10FFFF
#define DIALECT_SURROGATE_FIRST 0xD800
#define DIALECT_SURROGATE_LAST 0xDFFF
#define DIALECT_HEX_BASE 16
#define DIALECT_GROUPS_NAMED 9
#define DIALECT_REPEAT_MAX 32767
#define DIALECT_NUMBER_SATURATED 32768
#define DIALECT_NUMBER_INVALID (-2)
#define DIALECT_NUMBER_EMPTY (-1)
#define DIALECT_UNBOUNDED (-1)
#define DIALECT_INTERVAL_TEXT 48
#define DIALECT_WORD_EDGE_LENGTH 7
#define DIALECT_CLASS_NAMES 12

/* The characters a word is made of, as Find reads them on every system. */
#define DIALECT_WORD "[[:alnum:]_]"
#define DIALECT_NOT_WORD "[^[:alnum:]_]"
#define DIALECT_CALLOUT "(?C)"

/** The output text and whether it ran out of room. */
typedef struct {
 char *buf;
 size_t cap;
 size_t len;
 int overflow;
} DialectOut;

/** The state of one translation. */
typedef struct {
 const char *p;           /* the cursor in the typed text */
 DialectOut out;
 const char *refusal;     /* the sentence, NULL while all is well */
 unsigned completed;      /* groups 1 to 9 closed and visible, bit n-1 */
 int groups;              /* groups opened so far */
 int callouts;            /* write the callouts of the work budget */
 int constructs;          /* a group or a repeat was written */
} Dialect;

/** The kinds of member of a bracket. */
typedef enum { MEMBER_CHAR, MEMBER_CLASS, MEMBER_EQUIV } MemberKind;

/** One member of a bracket: a character, a class name or an equivalence. */
typedef struct {
 MemberKind kind;
 const char *text;
 int len;
} Member;

static const char *const class_names[DIALECT_CLASS_NAMES] = {
 "alpha", "digit", "alnum", "upper", "lower", "space",
 "blank", "punct", "print", "graph", "cntrl", "xdigit"
};

/* ---- the output buffer ---- */

/** out_start - Make @o write into @buf of @cap bytes, empty. */
static void out_start(DialectOut *o, char *buf, size_t cap)
{
 o->buf = buf;
 o->cap = cap;
 o->len = 0;
 o->overflow = (cap == 0);
 if (cap > 0)
  buf[0] = '\0';
}

/** out_add - Append @n bytes; a text that does not fit sets the overflow. */
static void out_add(DialectOut *o, const char *s, size_t n)
{
 if (o->overflow)
  return;
 if (o->len + n + 1 > o->cap)
 {
  o->overflow = 1;
  return;
 }
 memcpy(o->buf + o->len, s, n);
 o->len += n;
 o->buf[o->len] = '\0';
}

/** out_str - Append a C string. */
static void out_str(DialectOut *o, const char *s)
{
 out_add(o, s, strlen(s));
}

/** out_char - Append one byte. */
static void out_char(DialectOut *o, char c)
{
 out_add(o, &c, 1);
}

/** out_insert - Put the C string @s at offset @at, moving the rest of the text on. */
static void out_insert(DialectOut *o, size_t at, const char *s)
{
 size_t n = strlen(s);

 if (o->overflow)
  return;
 if (o->len + n + 1 > o->cap)
 {
  o->overflow = 1;
  return;
 }
 memmove(o->buf + at + n, o->buf + at, o->len - at + 1);
 memcpy(o->buf + at, s, n);
 o->len += n;
}

/* ---- characters ---- */

/** dialect_is_punct - Is @c an ASCII punctuation character (a backslash before it is always a plain character)? */
static int dialect_is_punct(int c)
{
 return((c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') ||
        (c >= '{' && c <= '~'));
}

/** dialect_is_letter - Is @c an ASCII letter? */
static int dialect_is_letter(int c)
{
 return((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
}

/** dialect_hex_value - The value of a hex digit, or -1. */
static int dialect_hex_value(int c)
{
 if (c >= '0' && c <= '9')
  return(c - '0');
 if (c >= 'a' && c <= 'f')
  return(c - 'a' + 10);
 if (c >= 'A' && c <= 'F')
  return(c - 'A' + 10);
 return(-1);
}

/**
 * dialect_glyph_bytes - The bytes of the character at @p (one for a byte that
 * is no well formed sequence, which is then copied as it is).
 */
static int dialect_glyph_bytes(const char *p)
{
 const unsigned char *u = (const unsigned char *)p;
 int n, k;

 if (u[0] < DIALECT_ASCII_LIMIT)
  return(1);
 if (u[0] >= 0xC2 && u[0] <= 0xDF)
  n = 2;
 else if (u[0] >= 0xE0 && u[0] <= 0xEF)
  n = 3;
 else if (u[0] >= 0xF0 && u[0] <= 0xF4)
  n = 4;
 else
  return(1);
 for (k = 1; k < n; k++)
 {
  if ((u[k] & 0xC0) != 0x80)
   return(1);
 }
 return(n);
}

/** dialect_encode - Write scalar @v as UTF-8 into @out (4 bytes at most); returns the length. */
static int dialect_encode(unsigned long v, char *out)
{
 if (v < 0x80)
 {
  out[0] = (char)v;
  return(1);
 }
 if (v < 0x800)
 {
  out[0] = (char)(0xC0 | (v >> 6));
  out[1] = (char)(0x80 | (v & 0x3F));
  return(2);
 }
 if (v < 0x10000)
 {
  out[0] = (char)(0xE0 | (v >> 12));
  out[1] = (char)(0x80 | ((v >> 6) & 0x3F));
  out[2] = (char)(0x80 | (v & 0x3F));
  return(3);
 }
 out[0] = (char)(0xF0 | (v >> 18));
 out[1] = (char)(0x80 | ((v >> 12) & 0x3F));
 out[2] = (char)(0x80 | ((v >> 6) & 0x3F));
 out[3] = (char)(0x80 | (v & 0x3F));
 return(4);
}

/** dialect_end_of_special - After the `[:name:]`, `[=x=]` or `[.x.]` that starts at @q, or NULL when it never ends. */
static const char *dialect_end_of_special(const char *q)
{
 const char *r = q + 2;

 while (*r != '\0' && !(*r == q[1] && r[1] == ']'))
  r++;
 return(*r == '\0' ? NULL : r + 2);
}

/** dialect_starts_special - Does a `[:`, `[=` or `[.` start at @q? */
static int dialect_starts_special(const char *q)
{
 return(q[0] == '[' && (q[1] == ':' || q[1] == '=' || q[1] == '.'));
}

/* ---- step 1: the characters an escape names ---- */

/**
 * dialect_write_scalar - Write the character @v as a text that means that
 * character: ASCII punctuation behind a backslash, except the four that mean
 * something only behind one (`<`, `>`, a quote, a back quote).
 */
static void dialect_write_scalar(DialectOut *o, unsigned long v)
{
 char bytes[4];
 int n;

 if (v < DIALECT_ASCII_LIMIT && dialect_is_punct((int)v) && v != '<' && v != '>' &&
     v != '\'' && v != '`')
  out_char(o, '\\');
 n = dialect_encode(v, bytes);
 out_add(o, bytes, (size_t)n);
}

/**
 * dialect_named_character - Read `\x{hex}` at @pp and write the character.
 * @pp: at the backslash; moved past the escape when it is read.
 *
 * `\x{0}` is kept as typed (a C string cannot hold the character); step 2
 * passes it on.
 * Return: NULL, or the sentence.
 */
static const char *dialect_named_character(const char **pp, DialectOut *o)
{
 const char *q = *pp + 2;
 unsigned long v = 0;
 int digits = 0, h;

 if (*q != '{')
  return(WPE_DIALECT_S8);
 q++;
 while ((h = dialect_hex_value((unsigned char)*q)) >= 0)
 {
  if (v <= DIALECT_MAX_SCALAR)
   v = v * DIALECT_HEX_BASE + (unsigned long)h;
  digits++;
  q++;
 }
 if (digits == 0 || *q != '}')
  return(WPE_DIALECT_S8);
 if (v > DIALECT_MAX_SCALAR || (v >= DIALECT_SURROGATE_FIRST && v <= DIALECT_SURROGATE_LAST))
  return(WPE_DIALECT_S9);
 *pp = q + 1;
 if (v == 0)
  out_str(o, "\\x{0}");
 else
  dialect_write_scalar(o, v);
 return(NULL);
}

/** dialect_copy_bracket - Copy the bracket expression at @pp as typed: a backslash in it is a plain character. */
static void dialect_copy_bracket(const char **pp, DialectOut *o)
{
 const char *q = *pp + 1, *end;

 out_char(o, '[');
 if (*q == '^')
 {
  out_char(o, '^');
  q++;
 }
 if (*q == ']')
 {
  out_char(o, ']');
  q++;
 }
 while (*q != '\0' && *q != ']')
 {
  end = dialect_starts_special(q) ? dialect_end_of_special(q) : q + 1;
  if (end == NULL)
   end = q + strlen(q);
  out_add(o, q, (size_t)(end - q));
  q = end;
 }
 if (*q == ']')
 {
  out_char(o, ']');
  q++;
 }
 *pp = q;
}

/** dialect_letter_means - Does a backslash before the ASCII letter @c mean something to Find? */
static int dialect_letter_means(int c)
{
 return(strchr("wWsSbBdDt", c) != NULL);
}

/**
 * dialect_name_escape - Step 1 of one backslash outside a bracket.
 * @pp: at the backslash; moved past what is read.
 * Return: NULL, or the sentence.
 */
static const char *dialect_name_escape(const char **pp, DialectOut *o)
{
 const char *p = *pp;
 int c = (unsigned char)p[1];

 if (c == '\0')
 {
  out_char(o, '\\');
  *pp = p + 1;
  return(NULL);
 }
 if (c == 'x')
  return(dialect_named_character(pp, o));
 if ((dialect_is_letter(c) && !dialect_letter_means(c)) || c == '0')
 {
  out_char(o, (char)c);
  *pp = p + 2;
  return(NULL);
 }
 out_add(o, p, 2);
 *pp = p + 2;
 return(NULL);
}

const char *wpe_rowfind_name_characters(const char *ere, char *out, size_t cap)
{
 DialectOut o;
 const char *p = ere, *sentence;

 out_start(&o, out, cap);
 while (*p != '\0')
 {
  if (*p == '[')
   dialect_copy_bracket(&p, &o);
  else if (*p == '\\')
  {
   sentence = dialect_name_escape(&p, &o);
   if (sentence != NULL)
    return(sentence);
  }
  else
  {
   out_char(&o, *p);
   p++;
  }
 }
 return(o.overflow ? WPE_DIALECT_S12 : NULL);
}

/* ---- step 2 ---- */

static void dialect_alternation(Dialect *d, int nest);

/** dialect_callout - Write the callout the work budget counts at, where the text repeats or groups. */
static void dialect_callout(Dialect *d)
{
 if (d->callouts)
  out_str(&d->out, DIALECT_CALLOUT);
}

/** dialect_callouts_around - Put a callout before the piece that starts at @mark and one after it. */
static void dialect_callouts_around(Dialect *d, size_t mark)
{
 if (!d->callouts)
  return;
 out_insert(&d->out, mark, DIALECT_CALLOUT);
 out_str(&d->out, DIALECT_CALLOUT);
}

/** dialect_refuse - Remember the first sentence; the translation ends at the next check. */
static void dialect_refuse(Dialect *d, const char *sentence)
{
 if (d->refusal == NULL)
  d->refusal = sentence;
}

/**
 * dialect_word_edge - Write `\<`, `\>`, `\b` or `\B` (@kind is the letter, or
 * `<` or `>`) as look-behind and look-ahead over one meaning of "word".
 */
static void dialect_word_edge(Dialect *d, int kind)
{
 DialectOut *o = &d->out;

 if (kind == '<')
  out_str(o, "(?<!" DIALECT_WORD ")(?=" DIALECT_WORD ")");
 else if (kind == '>')
  out_str(o, "(?<=" DIALECT_WORD ")(?!" DIALECT_WORD ")");
 else if (kind == 'b')
  out_str(o, "(?:(?<=" DIALECT_WORD ")(?!" DIALECT_WORD ")|(?<!" DIALECT_WORD ")(?=" DIALECT_WORD "))");
 else
  out_str(o, "(?:(?<=" DIALECT_WORD ")(?=" DIALECT_WORD ")|(?<!" DIALECT_WORD ")(?!" DIALECT_WORD "))");
}

/**
 * dialect_backref_allowed - May `\@n` stand here?
 *
 * glibc's rule: a group counts when it closed before the group that holds
 * this branch opened, or earlier in this branch; a branch beside it does not
 * count.  A reference to any other group is refused, so the user is told and
 * does not get silence from an engine that would compile it.
 */
static int dialect_backref_allowed(const Dialect *d, int n)
{
 return((d->completed & (1u << (n - 1))) != 0);
}

/**
 * dialect_backref - Write `\1` to `\9`.
 * Return: 1, a back-reference may be repeated.
 */
static int dialect_backref(Dialect *d)
{
 int n = d->p[1] - '0';
 char text[8];

 if (!dialect_backref_allowed(d, n))
 {
  dialect_refuse(d, WPE_DIALECT_S6);
  return(0);
 }
 snprintf(text, sizeof text, "\\g{%d}", n);
 out_str(&d->out, text);
 d->p += 2;
 return(1);
}

/**
 * dialect_escape - Write the backslash at the cursor.
 * Return: 1 when a repeat may follow it, 0 for a word edge or a refusal.
 */
static int dialect_escape(Dialect *d)
{
 int c = (unsigned char)d->p[1];

 if (c == '\0')
 {
  out_char(&d->out, '\\');
  d->p++;
  return(0);
 }
 if (c >= '1' && c <= '9')
  return(dialect_backref(d));
 d->p += 2;
 if (c == '<' || c == '>' || c == 'b' || c == 'B')
 {
  dialect_word_edge(d, c);
  return(0);
 }
 if (c == '`' || c == '\'')
 {
  out_str(&d->out, c == '`' ? "\\A" : "\\z");
  return(0);
 }
 if (c == 'w')
  out_str(&d->out, DIALECT_WORD);
 else if (c == 'W')
  out_str(&d->out, DIALECT_NOT_WORD);
 else if (c == 's' || c == 'S' || c == 't')
 {
  out_char(&d->out, '\\');
  out_char(&d->out, (char)c);
 }
 else if (c == 'd')
  out_str(&d->out, "[0-9]");
 else if (c == 'D')
  out_str(&d->out, "[^0-9]");
 else if (c == 'x' && strncmp(d->p, "{0}", 3) == 0)
 {
  out_str(&d->out, "\\x{0}");
  d->p += 3;
 }
 else if (c == 'x')
  dialect_refuse(d, WPE_DIALECT_S8);
 else if (c == '0' || dialect_is_letter(c))
  out_char(&d->out, (char)c);
 else
 {
  out_char(&d->out, '\\');
  out_add(&d->out, d->p - 1, (size_t)dialect_glyph_bytes(d->p - 1));
  d->p += dialect_glyph_bytes(d->p - 1) - 1;
 }
 return(1);
}

/* ---- brackets ---- */

/** dialect_class_known - Is the name one of the twelve classes POSIX defines? */
static int dialect_class_known(const char *name, int len)
{
 int k;

 for (k = 0; k < DIALECT_CLASS_NAMES; k++)
 {
  if ((int)strlen(class_names[k]) == len && strncmp(class_names[k], name, (size_t)len) == 0)
   return(1);
 }
 return(0);
}

/**
 * dialect_read_member - Read the member of a bracket at @pp.
 * @pp: moved past the member; at the end of the text when a `[:`, `[=` or
 * `[.` never ends.
 * Return: 1 read (or refused: look at d->refusal), 0 the bracket never ends.
 */
static int dialect_read_member(Dialect *d, const char **pp, Member *m)
{
 const char *q = *pp, *end;
 int inner;

 if (!dialect_starts_special(q))
 {
  m->kind = MEMBER_CHAR;
  m->text = q;
  m->len = dialect_glyph_bytes(q);
  *pp = q + m->len;
  return(1);
 }
 end = dialect_end_of_special(q);
 if (end == NULL)
 {
  *pp = q + strlen(q);
  return(0);
 }
 m->text = q + 2;
 inner = (int)(end - 2 - m->text);
 m->len = inner;
 *pp = end;
 if (q[1] == ':')
 {
  m->kind = MEMBER_CLASS;
  if (!dialect_class_known(m->text, inner))
   dialect_refuse(d, WPE_DIALECT_S7);
  return(1);
 }
 m->kind = (q[1] == '=') ? MEMBER_EQUIV : MEMBER_CHAR;
 if (inner == 0 || dialect_glyph_bytes(m->text) != inner)
  dialect_refuse(d, WPE_DIALECT_S2);
 return(1);
}

/** dialect_write_class_char - Write a character as a member: ASCII punctuation behind a backslash. */
static void dialect_write_class_char(Dialect *d, const Member *m)
{
 if (m->len == 1 && dialect_is_punct((unsigned char)m->text[0]))
  out_char(&d->out, '\\');
 out_add(&d->out, m->text, (size_t)m->len);
}

/** dialect_write_class - Write one of the twelve classes; the two that hold more than ASCII digits in some PCRE2 are spelled out. */
static void dialect_write_class(Dialect *d, const Member *m)
{
 if (m->len == 5 && strncmp(m->text, "digit", 5) == 0)
  out_str(&d->out, "0-9");
 else if (m->len == 6 && strncmp(m->text, "xdigit", 6) == 0)
  out_str(&d->out, "0-9A-Fa-f");
 else
 {
  out_str(&d->out, "[:");
  out_add(&d->out, m->text, (size_t)m->len);
  out_str(&d->out, ":]");
 }
}

/** dialect_write_member - Write a member that is no end of a range. */
static void dialect_write_member(Dialect *d, const Member *m)
{
 if (m->kind == MEMBER_CLASS)
  dialect_write_class(d, m);
 else
  dialect_write_class_char(d, m);
}

/** dialect_range_follows - Does a range's hyphen stand at @q, with something after it to end the range? */
static int dialect_range_follows(const char *q)
{
 return(q[0] == '-' && q[1] != ']' && q[1] != '\0');
}

/**
 * dialect_bracket_member - Read and write one member or one range.
 * @pp: moved past it.
 *
 * A hyphen that is first, last or after a range is a hyphen.  A class or
 * `[=x=]` cannot start or end a range; `[.x.]` can.
 * Return: 0 when the bracket never ends, else 1.
 */
static int dialect_bracket_member(Dialect *d, const char **pp)
{
 Member first, last;

 if (!dialect_read_member(d, pp, &first))
  return(0);
 if (d->refusal != NULL)
  return(1);
 if (!dialect_range_follows(*pp))
 {
  dialect_write_member(d, &first);
  return(1);
 }
 (*pp)++;
 if (!dialect_read_member(d, pp, &last))
  return(0);
 if (d->refusal != NULL)
  return(1);
 if (first.kind != MEMBER_CHAR || last.kind != MEMBER_CHAR)
 {
  dialect_refuse(d, WPE_DIALECT_S2B);
  return(1);
 }
 dialect_write_class_char(d, &first);
 out_char(&d->out, '-');
 dialect_write_class_char(d, &last);
 return(1);
}

/**
 * dialect_bracket - Write the bracket expression at the cursor, or the word
 * edge `[[:<:]]` and `[[:>:]]` that the editor reads on every system.
 * Return: 1 when a repeat may follow, 0 for a word edge.
 */
static int dialect_bracket(Dialect *d)
{
 const char *q = d->p;
 int first = 1;

 if (strncmp(q, "[[:<:]]", DIALECT_WORD_EDGE_LENGTH) == 0 ||
     strncmp(q, "[[:>:]]", DIALECT_WORD_EDGE_LENGTH) == 0)
 {
  dialect_word_edge(d, q[3]);
  d->p += DIALECT_WORD_EDGE_LENGTH;
  return(0);
 }
 out_char(&d->out, '[');
 q++;
 if (*q == '^')
 {
  out_char(&d->out, '^');
  q++;
 }
 while (d->refusal == NULL && *q != '\0')
 {
  if (*q == ']' && !first)
  {
   out_char(&d->out, ']');
   q++;
   break;
  }
  first = 0;
  if (!dialect_bracket_member(d, &q))
   break;
 }
 d->p = q;
 return(1);
}

/* ---- repeats ---- */

/**
 * dialect_interval_number - Read the digits up to a `,` or a `}` the way
 * glibc's regcomp does.
 * @pp: moved past the stop.
 * @stop: the stop, or 0 at the end of the text.
 * Return: the number (saturated above 32767), -1 for no digits, -2 for
 * something that is no number.
 */
static long dialect_interval_number(const char **pp, int *stop)
{
 const char *q = *pp;
 long num = DIALECT_NUMBER_EMPTY;
 int c;

 for (;;)
 {
  if (*q == '\0')
  {
   *stop = 0;
   *pp = q;
   return(DIALECT_NUMBER_INVALID);
  }
  c = (unsigned char)*q++;
  if (c == '}' || c == ',')
  {
   *stop = c;
   *pp = q;
   return(num);
  }
  if (c == '\\' && *q != '\0')
   q++;
  if (c >= '0' && c <= '9' && num != DIALECT_NUMBER_INVALID)
  {
   num = (num == DIALECT_NUMBER_EMPTY) ? c - '0' : num * 10 + (c - '0');
   if (num > DIALECT_NUMBER_SATURATED)
    num = DIALECT_NUMBER_SATURATED;
  }
  else
   num = DIALECT_NUMBER_INVALID;
 }
}

/** dialect_interval_error - The sentence for an interval that is not valid: no `}` at all, or a body that is no interval. */
static const char *dialect_interval_error(int stop)
{
 return(stop == 0 ? WPE_DIALECT_S4 : WPE_DIALECT_S5);
}

/**
 * dialect_interval_read - Read `{m}`, `{m,}`, `{,n}`, `{m,n}` or `{,}` at @pp.
 * @pp: at the brace; moved past the closing one.
 * @lo: receives the lower bound.
 * @hi: receives the upper bound, DIALECT_UNBOUNDED for none.
 * Return: NULL, or the sentence.
 */
static const char *dialect_interval_read(const char **pp, long *lo, long *hi)
{
 const char *q = *pp + 1;
 int stop1 = 0, stop2 = 0, last;
 long start, end = 0;

 start = dialect_interval_number(&q, &stop1);
 if (start == DIALECT_NUMBER_EMPTY)
 {
  if (stop1 != ',')
   return(WPE_DIALECT_S5);
  start = 0;
 }
 if (start != DIALECT_NUMBER_INVALID)
 {
  if (stop1 == '}')
   end = start;
  else if (stop1 == ',')
   end = dialect_interval_number(&q, &stop2);
  else
   end = DIALECT_NUMBER_INVALID;
 }
 if (start == DIALECT_NUMBER_INVALID)
  return(dialect_interval_error(stop1));
 if (end == DIALECT_NUMBER_INVALID)
  return(dialect_interval_error(stop2));
 last = (stop1 == '}') ? stop1 : stop2;
 if ((end != DIALECT_UNBOUNDED && start > end) || last != '}')
  return(WPE_DIALECT_S5);
 if ((end == DIALECT_UNBOUNDED ? start : end) > DIALECT_REPEAT_MAX)
  return(WPE_DIALECT_S5);
 *lo = start;
 *hi = end;
 *pp = q;
 return(NULL);
}

/** dialect_interval - Write the interval at the cursor in PCRE2's spelling: `{,n}` as `{0,n}`, `{,}` as `{0,}`. */
static void dialect_interval(Dialect *d)
{
 char text[DIALECT_INTERVAL_TEXT];
 const char *sentence;
 long lo = 0, hi = 0;

 sentence = dialect_interval_read(&d->p, &lo, &hi);
 if (sentence != NULL)
 {
  dialect_refuse(d, sentence);
  return;
 }
 if (hi == DIALECT_UNBOUNDED)
  snprintf(text, sizeof text, "{%ld,}", lo);
 else if (lo == hi)
  snprintf(text, sizeof text, "{%ld}", lo);
 else
  snprintf(text, sizeof text, "{%ld,%ld}", lo, hi);
 out_str(&d->out, text);
}

/** dialect_is_repeat - Does a repeat operator start at @c? */
static int dialect_is_repeat(int c)
{
 return(c == '*' || c == '+' || c == '?' || c == '{');
}

/**
 * dialect_repeat - Write one repeat on the piece that starts at @mark.
 * @repeated: the piece already has a repeat.
 *
 * glibc repeats a repeat (`a+?` is `(a+)?`) where PCRE2 reads lazy and
 * possessive, so the piece is wrapped first.
 */
static void dialect_repeat(Dialect *d, size_t mark, int repeated)
{
 if (repeated)
 {
  out_insert(&d->out, mark, "(?:");
  out_char(&d->out, ')');
 }
 if (*d->p == '{')
  dialect_interval(d);
 else
 {
  out_char(&d->out, *d->p);
  d->p++;
 }
 d->constructs = 1;
 dialect_callouts_around(d, mark);
}

/** dialect_repeats - Write every repeat that follows the atom that starts at @mark. */
static void dialect_repeats(Dialect *d, size_t mark)
{
 int repeated = 0;

 while (d->refusal == NULL && dialect_is_repeat((unsigned char)*d->p))
 {
  dialect_repeat(d, mark, repeated);
  repeated = 1;
 }
}

/* ---- groups, pieces, alternatives ---- */

/**
 * dialect_question - The sentence for `(?`: `(?i)` and its kin name the Case
 * sensitive option, any other form says a group is plain parentheses.
 */
static const char *dialect_question(const char *p)
{
 const char *q = p + 2;
 int has_i = 0;

 while (dialect_is_letter((unsigned char)*q) || *q == '-')
 {
  if (*q == 'i')
   has_i = 1;
  q++;
 }
 if (has_i && (*q == ')' || *q == ':'))
  return(WPE_DIALECT_S10);
 return(WPE_DIALECT_S11);
}

/** dialect_group - Write the group at the cursor, and make its number visible to `\1` to `\9` once it is closed. */
static void dialect_group(Dialect *d, int nest)
{
 int n;

 if (d->p[1] == '?')
 {
  dialect_refuse(d, dialect_question(d->p));
  return;
 }
 if (nest >= WPE_DIALECT_NEST_MAX)
 {
  dialect_refuse(d, WPE_DIALECT_S13);
  return;
 }
 n = ++d->groups;
 d->p++;
 d->constructs = 1;
 out_char(&d->out, '(');
 dialect_callout(d);
 dialect_alternation(d, nest + 1);
 if (d->refusal != NULL)
  return;
 if (*d->p == ')')
 {
  out_char(&d->out, ')');
  d->p++;
 }
 if (n <= DIALECT_GROUPS_NAMED)
  d->completed |= 1u << (n - 1);
}

/** dialect_literal - Write the character at the cursor as itself; `}` and `]` outside a bracket are plain and written with a backslash. */
static void dialect_literal(Dialect *d)
{
 int n = dialect_glyph_bytes(d->p);

 if (*d->p == '}' || *d->p == ']' || *d->p == ')')
  out_char(&d->out, '\\');
 out_add(&d->out, d->p, (size_t)n);
 d->p += n;
}

/**
 * dialect_atom - Write the atom at the cursor.
 * Return: 1 when repeats may follow, 0 for an anchor or a refusal.
 */
static int dialect_atom(Dialect *d, int nest)
{
 int c = (unsigned char)*d->p;

 if (c == '\\')
  return(dialect_escape(d));
 if (c == '(')
 {
  dialect_group(d, nest);
  return(d->refusal == NULL);
 }
 if (c == '[')
  return(dialect_bracket(d));
 if (c == '^' || c == '$')
 {
  out_char(&d->out, (char)c);
  d->p++;
  return(0);
 }
 if (dialect_is_repeat(c))
 {
  dialect_refuse(d, WPE_DIALECT_S3);
  return(0);
 }
 dialect_literal(d);
 return(1);
}

/** dialect_piece - Write one atom and the repeats after it. */
static void dialect_piece(Dialect *d, int nest)
{
 size_t mark = d->out.len;

 if (dialect_atom(d, nest))
  dialect_repeats(d, mark);
}

/** dialect_branch - Write pieces up to a bar, the end of the text or the `)` that closes the group. */
static void dialect_branch(Dialect *d, int nest)
{
 while (d->refusal == NULL && *d->p != '\0' && *d->p != '|' && !(nest > 0 && *d->p == ')'))
  dialect_piece(d, nest);
}

/**
 * dialect_alternation - Write the alternatives of one group.
 *
 * Each alternative begins with the groups that were closed before the group
 * opened: a back-reference cannot reach into a branch beside its own.  At the
 * end the group's own branches are all visible.
 */
static void dialect_alternation(Dialect *d, int nest)
{
 unsigned initial = d->completed, accumulated;

 dialect_branch(d, nest);
 while (d->refusal == NULL && *d->p == '|')
 {
  d->p++;
  out_char(&d->out, '|');
  dialect_callout(d);
  if (*d->p == '|' || *d->p == '\0' || (nest > 0 && *d->p == ')'))
   continue;
  accumulated = d->completed;
  d->completed = initial;
  dialect_branch(d, nest);
  d->completed |= accumulated;
 }
}

/** dialect_run - One translation of @ere; @constructs says whether a group or a repeat was written. */
static const char *dialect_run(const char *ere, char *out, size_t cap, int callouts, int *constructs)
{
 Dialect d;

 memset(&d, 0, sizeof d);
 d.p = ere;
 d.callouts = callouts;
 out_start(&d.out, out, cap);
 dialect_alternation(&d, 0);
 *constructs = d.constructs;
 if (d.refusal != NULL)
  return(d.refusal);
 return(d.out.overflow ? WPE_DIALECT_S12 : NULL);
}

const char *wpe_rowfind_say_pcre2_flags(const char *ere, char *out, size_t cap, unsigned flags)
{
 int constructs = 0, callouts = !(flags & WPE_DIALECT_NO_CALLOUTS);
 const char *sentence = dialect_run(ere, out, cap, callouts, &constructs);

 if (sentence == NULL && callouts && !constructs)
  sentence = dialect_run(ere, out, cap, 0, &constructs);
 return(sentence);
}

const char *wpe_rowfind_say_pcre2(const char *ere, char *out, size_t cap)
{
 return(wpe_rowfind_say_pcre2_flags(ere, out, cap, 0));
}
