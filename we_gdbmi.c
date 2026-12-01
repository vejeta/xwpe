/* The reader of gdb's machine interface: a line of output into a record, and
 * the bytes of a read into lines.  See we_gdbmi.h.
 *
 * A record grows its nodes and its text as the line needs, up to a bound
 * tied to the line's own length (the text never passes it, the values never
 * pass half of it), so a record of any size gdb writes below
 * E_GDBMI_RECORD_MAX is read whole and a line past the bound is refused
 * with an error code before anything is allocated.  Every read of the line
 * is checked against its end: the parser never looks at a byte past it.
 */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "we_fmt.h"
#include "we_gdbmi.h"

/* The result class gdb refuses a command with. */
#define E_GDBMI_CLASS_ERROR "error"
/* The sentences of e_gdbmi_read_words, the one writer of them. */
#define E_GDBMI_WORDS_NO_COMMAND "the command"
#define E_GDBMI_WORDS_TOO_LONG \
 "gdb's answer to `%s` is %lu bytes, more than the %d the editor reads"
#define E_GDBMI_WORDS_TOO_DEEP \
 "gdb's answer to `%s` nests deeper than the %d levels the editor reads"
#define E_GDBMI_WORDS_NO_MEMORY \
 "no memory was left to read gdb's answer to `%s`"
/* The short forms, for the row of a watch: the size comes first. */
#define E_GDBMI_VALUE_TOO_LONG \
 "value of %lu bytes, more than the editor reads"
#define E_GDBMI_VALUE_TOO_DEEP "value nested deeper than the editor reads"
#define E_GDBMI_VALUE_NO_MEMORY "value the editor had no memory to read"
#define E_GDBMI_WORDS_NOT_MI \
 "gdb's answer to `%s` holds no record the editor can read"

/* gdb's prompt line, with or without its trailing space. */
#define E_GDBMI_PROMPT      "(gdb)"
#define E_GDBMI_PROMPT_LEN  5
/* What opens a record, after its token. */
#define E_GDBMI_C_RESULT    '^'
#define E_GDBMI_C_EXEC      '*'
#define E_GDBMI_C_STATUS    '+'
#define E_GDBMI_C_NOTIFY    '='
#define E_GDBMI_C_CONSOLE   '~'
#define E_GDBMI_C_TARGET    '@'
#define E_GDBMI_C_LOG       '&'
/* The punctuation of values. */
#define E_GDBMI_C_QUOTE     '"'
#define E_GDBMI_C_ESCAPE    '\\'
#define E_GDBMI_C_SEP       ','
#define E_GDBMI_C_EQUALS    '='
#define E_GDBMI_C_TUPLE_OPEN  '{'
#define E_GDBMI_C_TUPLE_CLOSE '}'
#define E_GDBMI_C_LIST_OPEN   '['
#define E_GDBMI_C_LIST_CLOSE  ']'
#define E_GDBMI_C_PATH_SEP  '.'
/* The octal escape: up to three digits, a byte. */
#define E_GDBMI_OCTAL_DIGITS 3
#define E_GDBMI_OCTAL_BASE   8
#define E_GDBMI_DECIMAL_BASE 10
#define E_GDBMI_BYTE_MASK    0xff

/* Where the parser is in one line. */
typedef struct
{
 const char *p;             /* the next byte to read */
 const char *end;           /* the line's end: never read at or past it */
 E_GDBMI_RECORD *r;
 int text_cap;              /* the most text the line can decode to */
 int nodes_cap;             /* the most values a line of this length holds */
} E_GDBMI_PARSE;

/* Every value takes two bytes of the line at the least ("" [] {}), so a
   line holds at most half its bytes of values, and the record's root. */
#define E_GDBMI_NODES_PER_BYTES 2
#define E_GDBMI_NODES_EXTRA     2
/* Decoding only shortens a string, and every string and name gives up a
   byte of the line for its terminator's place: the text never passes the
   line, with a byte for the last terminator. */
#define E_GDBMI_TEXT_EXTRA      2

/* ---- the record ---- */

void e_gdbmi_record_init(E_GDBMI_RECORD *r)
{
 memset(r, 0, sizeof *r);
}

void e_gdbmi_record_free(E_GDBMI_RECORD *r)
{
 free(r->nodes);
 free(r->text);
 e_gdbmi_record_init(r);
}

/**
 * e_gdbmi_clear - Leave @r holding no record.  The room it grew to stays.
 */
static void e_gdbmi_clear(E_GDBMI_RECORD *r)
{
 r->kind = E_GDBMI_K_NONE;
 r->token = E_GDBMI_NONE;
 r->klass[0] = '\0';
 r->root = E_GDBMI_NONE;
 r->stream = E_GDBMI_NONE;
 r->nnodes = 0;
 r->ntext = 0;
 if (r->text)
  r->text[0] = '\0';
}

/**
 * e_gdbmi_room_next - The room an array of @room items grows to when @need
 * are wanted: it doubles from @first, never past @cap (and never short of
 * @need, which the caller keeps within @cap).
 */
static int e_gdbmi_room_next(int room, int need, int first, int cap)
{
 long next = room > 0 ? room : first;

 while (next < need)
  next *= 2;
 if (next > cap)
  next = cap;
 return((int)next);
}

/**
 * e_gdbmi_text_room - Make room in the record's text for @need bytes.
 * Return: E_GDBMI_OK, E_GDBMI_ERR_SYNTAX when the line would decode to
 * more than a line can hold, or E_GDBMI_ERR_NO_MEMORY.
 */
static int e_gdbmi_text_room(E_GDBMI_PARSE *ps, int need)
{
 E_GDBMI_RECORD *r = ps->r;
 int room;
 char *grown;

 if (need <= r->text_room)
  return(E_GDBMI_OK);
 if (need > ps->text_cap)
  return(E_GDBMI_ERR_SYNTAX);
 room = e_gdbmi_room_next(r->text_room, need, E_GDBMI_GROW_MIN, ps->text_cap);
 grown = realloc(r->text, (size_t)room);
 if (!grown)
  return(E_GDBMI_ERR_NO_MEMORY);
 r->text = grown;
 r->text_room = room;
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_text_put - Add one byte to the record's text.
 * Return: E_GDBMI_OK, or why there is no room.  One byte is always kept
 * for the terminator of the string being written.
 */
static int e_gdbmi_text_put(E_GDBMI_PARSE *ps, char c)
{
 E_GDBMI_RECORD *r = ps->r;
 int rc = e_gdbmi_text_room(ps, r->ntext + 2);

 if (rc != E_GDBMI_OK)
  return(rc);
 r->text[r->ntext++] = c;
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_text_end - Close the string being written with its terminator.
 * Return: E_GDBMI_OK, or why there is no room.
 */
static int e_gdbmi_text_end(E_GDBMI_PARSE *ps)
{
 E_GDBMI_RECORD *r = ps->r;
 int rc = e_gdbmi_text_room(ps, r->ntext + 1);

 if (rc != E_GDBMI_OK)
  return(rc);
 r->text[r->ntext++] = '\0';
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_node_room - Make room in the record's values for one more.
 * Return: E_GDBMI_OK, E_GDBMI_ERR_SYNTAX when the line holds no more values
 * than it has, or E_GDBMI_ERR_NO_MEMORY.
 */
static int e_gdbmi_node_room(E_GDBMI_PARSE *ps)
{
 E_GDBMI_RECORD *r = ps->r;
 int room;
 E_GDBMI_NODE *grown;

 if (r->nnodes < r->nodes_room)
  return(E_GDBMI_OK);
 if (r->nnodes >= ps->nodes_cap)
  return(E_GDBMI_ERR_SYNTAX);
 room = e_gdbmi_room_next(r->nodes_room, r->nnodes + 1,
                          E_GDBMI_NODES_GROW_MIN, ps->nodes_cap);
 grown = realloc(r->nodes, (size_t)room * sizeof *grown);
 if (!grown)
  return(E_GDBMI_ERR_NO_MEMORY);
 r->nodes = grown;
 r->nodes_room = room;
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_new_node - Take the next node of the record.
 * @kind: E_GDBMI_V_*; @str: the offset of its text, for a string.
 * Return: its index, or why there is no room (negative).
 */
static int e_gdbmi_new_node(E_GDBMI_PARSE *ps, int kind, int str)
{
 E_GDBMI_RECORD *r = ps->r;
 E_GDBMI_NODE *n;
 int rc = e_gdbmi_node_room(ps);

 if (rc != E_GDBMI_OK)
  return(rc);
 n = &r->nodes[r->nnodes];
 n->kind = kind;
 n->name = E_GDBMI_NONE;
 n->str = str;
 n->first = E_GDBMI_NONE;
 n->next = E_GDBMI_NONE;
 return(r->nnodes++);
}

/**
 * e_gdbmi_append - Make node @idx the next item of the tuple or list @parent.
 * @last: the item added before it, updated.
 */
static void e_gdbmi_append(E_GDBMI_RECORD *r, int parent, int *last, int idx)
{
 if (*last == E_GDBMI_NONE)
  r->nodes[parent].first = idx;
 else
  r->nodes[*last].next = idx;
 *last = idx;
}

/* ---- characters ---- */

static int e_gdbmi_is_digit(int c)
{
 return(c >= '0' && c <= '9');
}

static int e_gdbmi_is_octal(int c)
{
 return(c >= '0' && c <= '7');
}

/**
 * e_gdbmi_is_name_char - A character of a class or a field name:
 * "breakpoint-modified", "thread-groups", "original-location".
 */
static int e_gdbmi_is_name_char(int c)
{
 return((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || e_gdbmi_is_digit(c) || c == '-' || c == '_');
}

/**
 * e_gdbmi_simple_escape - The byte a one-letter escape stands for.
 * Return: it; an escape gdb does not write stands for itself.
 */
static char e_gdbmi_simple_escape(char c)
{
 switch (c)
 {
  case 'n': return('\n');
  case 't': return('\t');
  case 'r': return('\r');
  case 'a': return('\a');
  case 'b': return('\b');
  case 'f': return('\f');
  case 'v': return('\v');
  case 'e': return('\033');
  default: return(c);
 }
}

/* ---- the line ---- */

/**
 * e_gdbmi_at_end - Has the parser read the whole line?
 */
static int e_gdbmi_at_end(const E_GDBMI_PARSE *ps)
{
 return(ps->p >= ps->end);
}

/**
 * e_gdbmi_peek - The next byte, or '\0' at the end of the line.
 */
static char e_gdbmi_peek(const E_GDBMI_PARSE *ps)
{
 if (e_gdbmi_at_end(ps))
  return('\0');
 return(*ps->p);
}

/**
 * e_gdbmi_accept - Read @c if it is next.
 * Return: 1 when it was.
 */
static int e_gdbmi_accept(E_GDBMI_PARSE *ps, char c)
{
 if (e_gdbmi_at_end(ps) || *ps->p != c)
  return(0);
 ps->p++;
 return(1);
}

/**
 * e_gdbmi_read_octal - Read the digits of an octal escape (the first is
 * @first) and add the byte they stand for.  A byte of 0 is dropped: a
 * string with a NUL in it would end early for every reader of the text.
 */
static int e_gdbmi_read_octal(E_GDBMI_PARSE *ps, char first)
{
 int value = first - '0', digits = 1;

 while (digits < E_GDBMI_OCTAL_DIGITS && !e_gdbmi_at_end(ps)
        && e_gdbmi_is_octal(*ps->p))
 {
  value = value * E_GDBMI_OCTAL_BASE + (*ps->p - '0');
  ps->p++;
  digits++;
 }
 value &= E_GDBMI_BYTE_MASK;
 if (value == 0)
  return(E_GDBMI_OK);
 return(e_gdbmi_text_put(ps, (char)value));
}

/**
 * e_gdbmi_read_escape - Read the escape after a backslash and add what it
 * stands for.
 */
static int e_gdbmi_read_escape(E_GDBMI_PARSE *ps)
{
 char c;

 if (e_gdbmi_at_end(ps))
  return(E_GDBMI_ERR_SYNTAX);
 c = *ps->p++;
 if (e_gdbmi_is_octal(c))
  return(e_gdbmi_read_octal(ps, c));
 return(e_gdbmi_text_put(ps, e_gdbmi_simple_escape(c)));
}

/**
 * e_gdbmi_read_cstring - Read "..." and keep its decoded text.
 * @off: receives the offset of the text.
 */
static int e_gdbmi_read_cstring(E_GDBMI_PARSE *ps, int *off)
{
 int rc;

 if (!e_gdbmi_accept(ps, E_GDBMI_C_QUOTE))
  return(E_GDBMI_ERR_SYNTAX);
 *off = ps->r->ntext;
 for (;;)
 {
  if (e_gdbmi_at_end(ps))
   return(E_GDBMI_ERR_SYNTAX);
  if (e_gdbmi_accept(ps, E_GDBMI_C_QUOTE))
   break;
  if (e_gdbmi_accept(ps, E_GDBMI_C_ESCAPE))
   rc = e_gdbmi_read_escape(ps);
  else
   rc = e_gdbmi_text_put(ps, *ps->p++);
  if (rc != E_GDBMI_OK)
   return(rc);
 }
 return(e_gdbmi_text_end(ps));
}

/**
 * e_gdbmi_read_name - Read a class or field name and keep it.
 * @off: receives the offset of the text.
 * Return: E_GDBMI_OK, or an error when no name is next.
 */
static int e_gdbmi_read_name(E_GDBMI_PARSE *ps, int *off)
{
 int rc;

 if (!e_gdbmi_is_name_char(e_gdbmi_peek(ps)))
  return(E_GDBMI_ERR_SYNTAX);
 *off = ps->r->ntext;
 while (e_gdbmi_is_name_char(e_gdbmi_peek(ps)))
 {
  rc = e_gdbmi_text_put(ps, *ps->p++);
  if (rc != E_GDBMI_OK)
   return(rc);
 }
 return(e_gdbmi_text_end(ps));
}

static int e_gdbmi_read_value(E_GDBMI_PARSE *ps, int depth, int *node);
static int e_gdbmi_read_tuple(E_GDBMI_PARSE *ps, int depth, int *node);

/**
 * e_gdbmi_read_unnamed_tuple - Read the {...} gdb puts after a result with
 * no name of its own: a breakpoint with several places answers
 * bkpt={...},{number="1.1",...},{number="1.2",...}.  Such an item has no
 * name and is reached by walking the items.
 */
static int e_gdbmi_read_unnamed_tuple(E_GDBMI_PARSE *ps, int depth,
                                      int parent, int *last)
{
 int node, rc;

 rc = e_gdbmi_read_tuple(ps, depth, &node);
 if (rc != E_GDBMI_OK)
  return(rc);
 e_gdbmi_append(ps->r, parent, last, node);
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_pair - Read "name=value" and add it to @parent.
 * @depth: how many tuples and lists @parent is inside of; @last: the item
 * added before this one, E_GDBMI_NONE for the first.
 */
static int e_gdbmi_read_pair(E_GDBMI_PARSE *ps, int depth, int parent,
                             int *last)
{
 int name, node, rc;

 if (*last != E_GDBMI_NONE && e_gdbmi_peek(ps) == E_GDBMI_C_TUPLE_OPEN)
  return(e_gdbmi_read_unnamed_tuple(ps, depth, parent, last));
 rc = e_gdbmi_read_name(ps, &name);
 if (rc != E_GDBMI_OK)
  return(rc);
 if (!e_gdbmi_accept(ps, E_GDBMI_C_EQUALS))
  return(E_GDBMI_ERR_SYNTAX);
 rc = e_gdbmi_read_value(ps, depth, &node);
 if (rc != E_GDBMI_OK)
  return(rc);
 ps->r->nodes[node].name = name;
 e_gdbmi_append(ps->r, parent, last, node);
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_results - Read "name=value,name=value" up to the closing
 * character of the tuple or list @parent.
 */
static int e_gdbmi_read_results(E_GDBMI_PARSE *ps, int depth, int parent)
{
 int last = E_GDBMI_NONE, rc;

 do
 {
  rc = e_gdbmi_read_pair(ps, depth, parent, &last);
  if (rc != E_GDBMI_OK)
   return(rc);
 } while (e_gdbmi_accept(ps, E_GDBMI_C_SEP));
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_values - Read "value,value" up to the closing character of
 * the list @parent.
 */
static int e_gdbmi_read_values(E_GDBMI_PARSE *ps, int depth, int parent)
{
 int last = E_GDBMI_NONE, node, rc;

 do
 {
  rc = e_gdbmi_read_value(ps, depth, &node);
  if (rc != E_GDBMI_OK)
   return(rc);
  e_gdbmi_append(ps->r, parent, &last, node);
 } while (e_gdbmi_accept(ps, E_GDBMI_C_SEP));
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_tuple - Read {name=value,...}.
 * @depth: how many tuples and lists the tuple is inside of.
 */
static int e_gdbmi_read_tuple(E_GDBMI_PARSE *ps, int depth, int *node)
{
 int rc;

 if (depth + 1 > E_GDBMI_DEPTH_MAX)
  return(E_GDBMI_ERR_DEPTH);
 *node = e_gdbmi_new_node(ps, E_GDBMI_V_TUPLE, E_GDBMI_NONE);
 if (*node < 0)
  return(*node);
 if (!e_gdbmi_accept(ps, E_GDBMI_C_TUPLE_OPEN))
  return(E_GDBMI_ERR_SYNTAX);
 if (e_gdbmi_accept(ps, E_GDBMI_C_TUPLE_CLOSE))
  return(E_GDBMI_OK);
 rc = e_gdbmi_read_results(ps, depth + 1, *node);
 if (rc != E_GDBMI_OK)
  return(rc);
 if (!e_gdbmi_accept(ps, E_GDBMI_C_TUPLE_CLOSE))
  return(E_GDBMI_ERR_SYNTAX);
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_list - Read [value,...] or [name=value,...]: gdb writes
 * either, never both in one list.
 */
static int e_gdbmi_read_list(E_GDBMI_PARSE *ps, int depth, int *node)
{
 int rc;

 if (depth + 1 > E_GDBMI_DEPTH_MAX)
  return(E_GDBMI_ERR_DEPTH);
 *node = e_gdbmi_new_node(ps, E_GDBMI_V_LIST, E_GDBMI_NONE);
 if (*node < 0)
  return(*node);
 if (!e_gdbmi_accept(ps, E_GDBMI_C_LIST_OPEN))
  return(E_GDBMI_ERR_SYNTAX);
 if (e_gdbmi_accept(ps, E_GDBMI_C_LIST_CLOSE))
  return(E_GDBMI_OK);
 if (e_gdbmi_is_name_char(e_gdbmi_peek(ps)))
  rc = e_gdbmi_read_results(ps, depth + 1, *node);
 else
  rc = e_gdbmi_read_values(ps, depth + 1, *node);
 if (rc != E_GDBMI_OK)
  return(rc);
 if (!e_gdbmi_accept(ps, E_GDBMI_C_LIST_CLOSE))
  return(E_GDBMI_ERR_SYNTAX);
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_string_value - Read "..." as a value.
 */
static int e_gdbmi_read_string_value(E_GDBMI_PARSE *ps, int *node)
{
 int off, rc;

 rc = e_gdbmi_read_cstring(ps, &off);
 if (rc != E_GDBMI_OK)
  return(rc);
 *node = e_gdbmi_new_node(ps, E_GDBMI_V_STRING, off);
 if (*node < 0)
  return(*node);
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_value - Read a string, a tuple or a list.
 * @depth: how many tuples and lists the value is inside of.
 */
static int e_gdbmi_read_value(E_GDBMI_PARSE *ps, int depth, int *node)
{
 switch (e_gdbmi_peek(ps))
 {
  case E_GDBMI_C_QUOTE:
   return(e_gdbmi_read_string_value(ps, node));
  case E_GDBMI_C_TUPLE_OPEN:
   return(e_gdbmi_read_tuple(ps, depth, node));
  case E_GDBMI_C_LIST_OPEN:
   return(e_gdbmi_read_list(ps, depth, node));
  default:
   return(E_GDBMI_ERR_SYNTAX);
 }
}

/**
 * e_gdbmi_read_token - Read the number a command was given, if the line
 * starts with one.  A number that does not fit an int is not a token.
 */
static int e_gdbmi_read_token(E_GDBMI_PARSE *ps)
{
 int value = 0, digit;
 int any = 0;

 while (e_gdbmi_is_digit(e_gdbmi_peek(ps)))
 {
  digit = *ps->p++ - '0';
  /* Checked before the multiplication, so the sum never overflows: a
     test on a long afterwards is always false where long is as narrow
     as int (i386, armhf). */
  if (value > (INT_MAX - digit) / E_GDBMI_DECIMAL_BASE)
   return(E_GDBMI_ERR_SYNTAX);
  value = value * E_GDBMI_DECIMAL_BASE + digit;
  any = 1;
 }
 if (any)
  ps->r->token = value;
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_class - Read the class after ^ * + or = into the record.
 */
static int e_gdbmi_read_class(E_GDBMI_PARSE *ps)
{
 size_t n = 0;

 while (e_gdbmi_is_name_char(e_gdbmi_peek(ps)))
 {
  if (n >= E_GDBMI_CLASS_MAX - 1)
   return(E_GDBMI_ERR_SYNTAX);
  ps->r->klass[n++] = *ps->p++;
 }
 ps->r->klass[n] = '\0';
 if (n == 0)
  return(E_GDBMI_ERR_SYNTAX);
 return(E_GDBMI_OK);
}

/**
 * e_gdbmi_read_class_and_results - Read what follows ^ * + or =: the class
 * and ",name=value" for each result, kept as a tuple at the root.
 */
static int e_gdbmi_read_class_and_results(E_GDBMI_PARSE *ps)
{
 int rc;

 rc = e_gdbmi_read_class(ps);
 if (rc != E_GDBMI_OK)
  return(rc);
 ps->r->root = e_gdbmi_new_node(ps, E_GDBMI_V_TUPLE, E_GDBMI_NONE);
 if (ps->r->root < 0)
 {
  rc = ps->r->root;
  ps->r->root = E_GDBMI_NONE;
  return(rc);
 }
 if (e_gdbmi_accept(ps, E_GDBMI_C_SEP))
  rc = e_gdbmi_read_results(ps, 0, ps->r->root);
 return(rc);
}

/**
 * e_gdbmi_read_stream - Read the "..." of a ~, @ or & record.
 */
static int e_gdbmi_read_stream(E_GDBMI_PARSE *ps)
{
 return(e_gdbmi_read_cstring(ps, &ps->r->stream));
}

/**
 * e_gdbmi_read_prompt - Is the line gdb's prompt?  The space after it is
 * optional.
 * Return: 1 when the line is nothing but the prompt.
 */
static int e_gdbmi_read_prompt(E_GDBMI_PARSE *ps)
{
 if ((size_t)(ps->end - ps->p) < E_GDBMI_PROMPT_LEN
     || strncmp(ps->p, E_GDBMI_PROMPT, E_GDBMI_PROMPT_LEN) != 0)
  return(0);
 ps->p += E_GDBMI_PROMPT_LEN;
 while (e_gdbmi_peek(ps) == ' ')
  ps->p++;
 return(e_gdbmi_at_end(ps));
}

/**
 * e_gdbmi_record_kind_of - The record kind a line's opening character
 * stands for.
 * Return: E_GDBMI_K_*, E_GDBMI_K_NONE for a character that opens none.
 */
static int e_gdbmi_record_kind_of(char c)
{
 switch (c)
 {
  case E_GDBMI_C_RESULT: return(E_GDBMI_K_RESULT);
  case E_GDBMI_C_EXEC: return(E_GDBMI_K_EXEC);
  case E_GDBMI_C_STATUS: return(E_GDBMI_K_STATUS);
  case E_GDBMI_C_NOTIFY: return(E_GDBMI_K_NOTIFY);
  case E_GDBMI_C_CONSOLE: return(E_GDBMI_K_CONSOLE);
  case E_GDBMI_C_TARGET: return(E_GDBMI_K_TARGET);
  case E_GDBMI_C_LOG: return(E_GDBMI_K_LOG);
  default: return(E_GDBMI_K_NONE);
 }
}

/**
 * e_gdbmi_read_record - Read the record the line holds, after its token.
 */
static int e_gdbmi_read_record(E_GDBMI_PARSE *ps)
{
 int kind = e_gdbmi_record_kind_of(e_gdbmi_peek(ps));

 if (kind == E_GDBMI_K_NONE)
  return(E_GDBMI_ERR_SYNTAX);
 ps->p++;
 ps->r->kind = kind;
 if (kind == E_GDBMI_K_CONSOLE || kind == E_GDBMI_K_TARGET
     || kind == E_GDBMI_K_LOG)
 {
  if (ps->r->token != E_GDBMI_NONE)
   return(E_GDBMI_ERR_SYNTAX);
  return(e_gdbmi_read_stream(ps));
 }
 return(e_gdbmi_read_class_and_results(ps));
}

size_t e_gdbmi_record_max(void)
{
 return(E_GDBMI_RECORD_MAX);
}

int e_gdbmi_parse_line(const char *line, E_GDBMI_RECORD *r)
{
 return(e_gdbmi_parse_span(line, line ? strlen(line) : 0, r));
}

int e_gdbmi_parse_span(const char *line, size_t len, E_GDBMI_RECORD *r)
{
 E_GDBMI_PARSE ps;
 int rc;

 e_gdbmi_clear(r);
 if (!line)
  return(E_GDBMI_ERR_SYNTAX);
 if (len > E_GDBMI_RECORD_MAX)
  return(E_GDBMI_ERR_TOO_LONG);
 ps.p = line;
 ps.end = line + len;
 ps.r = r;
 ps.text_cap = (int)len + E_GDBMI_TEXT_EXTRA;
 ps.nodes_cap = (int)len / E_GDBMI_NODES_PER_BYTES + E_GDBMI_NODES_EXTRA;
 if (e_gdbmi_read_prompt(&ps))
 {
  r->kind = E_GDBMI_K_PROMPT;
  return(E_GDBMI_OK);
 }
 ps.p = line;
 rc = e_gdbmi_read_token(&ps);
 if (rc == E_GDBMI_OK)
  rc = e_gdbmi_read_record(&ps);
 if (rc == E_GDBMI_OK && !e_gdbmi_at_end(&ps))
  rc = E_GDBMI_ERR_SYNTAX;
 if (rc != E_GDBMI_OK)
  e_gdbmi_clear(r);
 return(rc);
}

const char *e_gdbmi_stream_text(const E_GDBMI_RECORD *r)
{
 if (!r->text || r->stream < 0 || r->stream >= r->ntext)
  return(NULL);
 return(r->text + r->stream);
}

/* ---- reading the results ---- */

/**
 * e_gdbmi_is_container - Is @n a tuple or a list?
 */
static int e_gdbmi_is_container(const E_GDBMI_NODE *n)
{
 return(n && (n->kind == E_GDBMI_V_TUPLE || n->kind == E_GDBMI_V_LIST));
}

/**
 * e_gdbmi_child_named - The first item of @n called @name (of @len bytes).
 */
static const E_GDBMI_NODE *e_gdbmi_child_named(const E_GDBMI_RECORD *r,
                                               const E_GDBMI_NODE *n,
                                               const char *name, size_t len)
{
 const E_GDBMI_NODE *c;

 for (c = e_gdbmi_first_item(r, n); c; c = e_gdbmi_next_item(r, c))
 {
  if (c->name == E_GDBMI_NONE)
   continue;
  if (strncmp(r->text + c->name, name, len) == 0
      && r->text[c->name + len] == '\0')
   return(c);
 }
 return(NULL);
}

const E_GDBMI_NODE *e_gdbmi_find_in(const E_GDBMI_RECORD *r,
                                    const E_GDBMI_NODE *n, const char *path)
{
 const char *seg = path;
 const char *dot;
 size_t len;

 if (!n || !path || !path[0])
  return(NULL);
 for (;;)
 {
  dot = strchr(seg, E_GDBMI_C_PATH_SEP);
  len = dot ? (size_t)(dot - seg) : strlen(seg);
  if (len == 0 || len >= E_GDBMI_KEY_MAX)
   return(NULL);
  n = e_gdbmi_child_named(r, n, seg, len);
  if (!n || !dot)
   return(n);
  seg = dot + 1;
 }
}

const E_GDBMI_NODE *e_gdbmi_find(const E_GDBMI_RECORD *r, const char *path)
{
 if (r->root < 0 || r->root >= r->nnodes)
  return(NULL);
 return(e_gdbmi_find_in(r, &r->nodes[r->root], path));
}

const char *e_gdbmi_text_of(const E_GDBMI_RECORD *r, const E_GDBMI_NODE *n)
{
 if (!n || n->kind != E_GDBMI_V_STRING)
  return(NULL);
 return(r->text + n->str);
}

const char *e_gdbmi_get(const E_GDBMI_RECORD *r, const char *path)
{
 return(e_gdbmi_text_of(r, e_gdbmi_find(r, path)));
}

const char *e_gdbmi_get_in(const E_GDBMI_RECORD *r, const E_GDBMI_NODE *n,
                           const char *path)
{
 return(e_gdbmi_text_of(r, e_gdbmi_find_in(r, n, path)));
}

const E_GDBMI_NODE *e_gdbmi_first_item(const E_GDBMI_RECORD *r,
                                       const E_GDBMI_NODE *n)
{
 if (!e_gdbmi_is_container(n) || n->first == E_GDBMI_NONE)
  return(NULL);
 return(&r->nodes[n->first]);
}

const E_GDBMI_NODE *e_gdbmi_next_item(const E_GDBMI_RECORD *r,
                                      const E_GDBMI_NODE *n)
{
 if (!n || n->next == E_GDBMI_NONE)
  return(NULL);
 return(&r->nodes[n->next]);
}

const char *e_gdbmi_item_name(const E_GDBMI_RECORD *r, const E_GDBMI_NODE *n)
{
 if (!n || n->name == E_GDBMI_NONE)
  return("");
 return(r->text + n->name);
}

int e_gdbmi_number(const char *text, int base, int fallback)
{
 char *end;
 long value;

 if (!text || !text[0])
  return(fallback);
 errno = 0;
 value = strtol(text, &end, base);
 if (*end != '\0' || errno == ERANGE || value > INT_MAX || value < INT_MIN)
  return(fallback);
 return((int)value);
}

/* ---- bytes into lines ---- */

void e_gdbmi_split_init(E_GDBMI_SPLIT *sp)
{
 memset(sp, 0, sizeof *sp);
}

void e_gdbmi_split_reset(E_GDBMI_SPLIT *sp)
{
 sp->len = 0;
 sp->dropped = 0;
 sp->dropping = 0;
}

void e_gdbmi_split_free(E_GDBMI_SPLIT *sp)
{
 free(sp->buf);
 e_gdbmi_split_init(sp);
}

/* What a line that has no byte yet is handed out as. */
#define E_GDBMI_EMPTY_LINE ""

/**
 * e_gdbmi_split_finish - The line in the buffer is complete: drop the
 * carriage return gdb may put before the line end, close the string, say
 * how long it is and how much of it was dropped, and start the next line.
 * Return: E_GDBMI_SPLIT_LINE, or E_GDBMI_SPLIT_OVERLONG when its tail was
 * thrown away.
 */
static int e_gdbmi_split_finish(E_GDBMI_SPLIT *sp, const char **line,
                                size_t *len, size_t *dropped)
{
 int rc = sp->dropping ? E_GDBMI_SPLIT_OVERLONG : E_GDBMI_SPLIT_LINE;

 if (!sp->dropping && sp->len > 0 && sp->buf[sp->len - 1] == '\r')
  sp->len--;
 if (sp->buf)
 {
  sp->buf[sp->len] = '\0';
  *line = sp->buf;
 }
 else
  *line = E_GDBMI_EMPTY_LINE;
 *len = sp->len;
 *dropped = sp->dropped;
 e_gdbmi_split_reset(sp);
 return(rc);
}

/**
 * e_gdbmi_split_over - The line has outgrown what the editor holds: keep
 * its first E_GDBMI_HEAD_MAX bytes to say what it was, and count every byte
 * from here to its end, so one huge line costs one notice.
 */
static void e_gdbmi_split_over(E_GDBMI_SPLIT *sp)
{
 size_t keep = sp->len < E_GDBMI_HEAD_MAX ? sp->len : E_GDBMI_HEAD_MAX;

 sp->dropped = sp->len - keep + 1;
 sp->len = keep;
 sp->dropping = 1;
}

/**
 * e_gdbmi_split_room - Make room in the line for one more byte and the
 * terminator.  A line grows by doubling, up to E_GDBMI_RECORD_MAX and a
 * terminator.
 * Return: 1 when there is room, 0 when there is none to be had.
 */
static int e_gdbmi_split_room(E_GDBMI_SPLIT *sp)
{
 size_t room;
 char *grown;

 if (sp->len + 2 <= sp->room)
  return(1);
 room = sp->room ? sp->room * 2 : E_GDBMI_GROW_MIN;
 if (room > E_GDBMI_RECORD_MAX + 1)
  room = E_GDBMI_RECORD_MAX + 1;
 grown = realloc(sp->buf, room);
 if (!grown)
  return(0);
 sp->buf = grown;
 sp->room = room;
 return(1);
}

/**
 * e_gdbmi_split_add - Add one byte of a line, or note that the line has
 * outgrown the bound or the memory: its head stays, the rest is dropped.
 */
static void e_gdbmi_split_add(E_GDBMI_SPLIT *sp, char c)
{
 if (sp->dropping)
 {
  sp->dropped++;
  return;
 }
 if (sp->len >= E_GDBMI_RECORD_MAX || !e_gdbmi_split_room(sp))
 {
  e_gdbmi_split_over(sp);
  return;
 }
 sp->buf[sp->len++] = c;
}

int e_gdbmi_split_next(E_GDBMI_SPLIT *sp, const char *data, size_t n,
                       size_t *used, const char **line, size_t *len,
                       size_t *dropped)
{
 char c;

 while (*used < n)
 {
  c = data[(*used)++];
  if (c != '\n')
  {
   e_gdbmi_split_add(sp, c);
   continue;
  }
  return(e_gdbmi_split_finish(sp, line, len, dropped));
 }
 return(E_GDBMI_SPLIT_NEED_MORE);
}

/* ---- one command's answer ---- */

/* The most digits a token is read with: more could not fit an int. */
#define E_GDBMI_TOKEN_DIGITS_MAX 9
/* The number pair a version banner is read for: "18.1". */
#define E_GDBMI_VERSION_SEP '.'

/**
 * e_gdbmi_line_token - The number a line starts with, and where its record
 * opens.
 * @line, @len: the line; @open: set to the offset of the record's first
 * character after the number.
 * Return: the number, or E_GDBMI_NONE when the line starts with none (or
 * with one too long to be a token).
 */
static int e_gdbmi_line_token(const char *line, size_t len, size_t *open)
{
 size_t i = 0;
 int value = 0;

 while (i < len && e_gdbmi_is_digit((unsigned char)line[i]))
 {
  if (i >= E_GDBMI_TOKEN_DIGITS_MAX)
  {
   *open = 0;
   return(E_GDBMI_NONE);
  }
  value = value * E_GDBMI_DECIMAL_BASE + (line[i] - '0');
  i++;
 }
 *open = i;
 if (i == 0)
  return(E_GDBMI_NONE);
 return(value);
}

/**
 * e_gdbmi_line_is_result_of - Is @line the result record of @token?
 */
static int e_gdbmi_line_is_result_of(const char *line, size_t len, int token)
{
 size_t open;
 int t = e_gdbmi_line_token(line, len, &open);

 return(t != E_GDBMI_NONE && t == token && open < len
        && line[open] == E_GDBMI_C_RESULT);
}

int e_gdbmi_is_prompt(const char *line, size_t len)
{
 size_t i;

 while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
  len--;
 if (len < E_GDBMI_PROMPT_LEN
     || strncmp(line, E_GDBMI_PROMPT, E_GDBMI_PROMPT_LEN) != 0)
  return(0);
 for (i = E_GDBMI_PROMPT_LEN; i < len; i++)
  if (line[i] != ' ')
   return(0);
 return(1);
}

/**
 * e_gdbmi_last_line - Where the last line of @text starts, a line end that
 * closes the text not counted as a line of its own.
 */
static size_t e_gdbmi_last_line(const char *text, size_t len)
{
 size_t end = len;

 if (end > 0 && text[end - 1] == '\n')
  end--;
 while (end > 0 && text[end - 1] != '\n')
  end--;
 return(end);
}

/**
 * e_gdbmi_text_has_result_of - Does a line of @text before @upto hold the
 * result record of @token?
 */
static int e_gdbmi_text_has_result_of(const char *text, size_t upto, int token)
{
 size_t start = 0, end;

 while (start < upto)
 {
  for (end = start; end < upto && text[end] != '\n'; end++)
   ;
  if (e_gdbmi_line_is_result_of(text + start, end - start, token))
   return(1);
  start = end + 1;
 }
 return(0);
}

int e_gdbmi_answer_ended(const char *text, size_t len, int token,
                         size_t *prompt_len)
{
 size_t last;

 if (!text || len == 0)
  return(0);
 last = e_gdbmi_last_line(text, len);
 if (!e_gdbmi_is_prompt(text + last, len - last))
  return(0);
 if (!e_gdbmi_text_has_result_of(text, last, token))
  return(0);
 *prompt_len = len - last;
 return(1);
}

int e_gdbmi_line_is_async(const char *line, int token)
{
 size_t len = strlen(line), open;
 int t = e_gdbmi_line_token(line, len, &open);
 char c;

 if (open >= len)
  return(0);
 c = line[open];
 if (c == E_GDBMI_C_EXEC || c == E_GDBMI_C_NOTIFY || c == E_GDBMI_C_STATUS)
  return(1);
 if (c != E_GDBMI_C_RESULT)
  return(0);
 return(t != token);
}

/**
 * e_gdbmi_read_of - What reading the line @rc of an answer gave.
 * @r: the record the line was read into; @rc: what the parse said; @bytes:
 * the line's bytes.
 */
static E_GDBMI_READ e_gdbmi_read_of(const E_GDBMI_RECORD *r, int rc,
                                    size_t bytes)
{
 E_GDBMI_READ rd;

 rd.why = rc;
 rd.bytes = bytes;
 if (rc != E_GDBMI_OK)
  rd.how = E_GDBMI_READ_UNREADABLE;
 else if (r->kind == E_GDBMI_K_RESULT && !strcmp(r->klass, E_GDBMI_CLASS_ERROR))
  rd.how = E_GDBMI_READ_REFUSED;
 else
  rd.how = E_GDBMI_READ_RECORD;
 return(rd);
}

E_GDBMI_READ e_gdbmi_read_result(const char *text, size_t len, size_t dropped,
                                 int token, E_GDBMI_RECORD *r)
{
 E_GDBMI_READ rd;
 size_t start = 0, end;

 e_gdbmi_clear(r);
 if (dropped > 0)
 {
  rd.how = E_GDBMI_READ_UNREADABLE;
  rd.why = E_GDBMI_ERR_TOO_LONG;
  rd.bytes = len + dropped;
  return(rd);
 }
 while (text && start < len)
 {
  for (end = start; end < len && text[end] != '\n'; end++)
   ;
  if (e_gdbmi_line_is_result_of(text + start, end - start, token))
   return(e_gdbmi_read_of(r, e_gdbmi_parse_span(text + start, end - start, r),
                          end - start));
  start = end + 1;
 }
 return(e_gdbmi_read_of(r, E_GDBMI_ERR_SYNTAX, len));
}

void e_gdbmi_read_value_words(char *out, size_t n, const E_GDBMI_READ *rd)
{
 if (n == 0)
  return;
 out[0] = '\0';
 if (rd->how != E_GDBMI_READ_UNREADABLE)
  return;
 switch (rd->why)
 {
  case E_GDBMI_ERR_TOO_LONG:
   wpe_fmt_shown(out, n, E_GDBMI_VALUE_TOO_LONG, (unsigned long)rd->bytes);
   break;
  case E_GDBMI_ERR_DEPTH:
   wpe_fmt_shown(out, n, E_GDBMI_VALUE_TOO_DEEP);
   break;
  case E_GDBMI_ERR_NO_MEMORY:
   wpe_fmt_shown(out, n, E_GDBMI_VALUE_NO_MEMORY);
   break;
  default:
   break;
 }
}

void e_gdbmi_read_words(char *out, size_t n, const E_GDBMI_READ *rd,
                        const char *what)
{
 if (n == 0)
  return;
 out[0] = '\0';
 if (rd->how != E_GDBMI_READ_UNREADABLE)
  return;
 if (!what)
  what = E_GDBMI_WORDS_NO_COMMAND;
 switch (rd->why)
 {
  case E_GDBMI_ERR_TOO_LONG:
   wpe_fmt_shown(out, n, E_GDBMI_WORDS_TOO_LONG, what,
                 (unsigned long)rd->bytes, E_GDBMI_RECORD_MAX);
   break;
  case E_GDBMI_ERR_DEPTH:
   wpe_fmt_shown(out, n, E_GDBMI_WORDS_TOO_DEEP, what, E_GDBMI_DEPTH_MAX);
   break;
  case E_GDBMI_ERR_NO_MEMORY:
   wpe_fmt_shown(out, n, E_GDBMI_WORDS_NO_MEMORY, what);
   break;
  default:
   wpe_fmt_shown(out, n, E_GDBMI_WORDS_NOT_MI, what);
   break;
 }
}

/**
 * e_gdbmi_join_one - Add the words of one console line to @out.
 * @line, @len: the line; @out, @n: the words so far, cut to fit; @r: room
 * for the record.
 */
static void e_gdbmi_join_one(const char *line, size_t len, char *out,
                             size_t n, E_GDBMI_RECORD *r)
{
 const char *words;
 size_t have = strlen(out);

 if (len == 0 || line[0] != E_GDBMI_C_CONSOLE)
  return;
 if (e_gdbmi_parse_span(line, len, r) != E_GDBMI_OK)
  return;
 words = e_gdbmi_stream_text(r);
 if (words && have + 1 < n)
  strncat(out, words, n - have - 1);
}

void e_gdbmi_console_join(const char *text, char *out, size_t n)
{
 E_GDBMI_RECORD r;
 size_t start = 0, end, len = text ? strlen(text) : 0;

 if (n == 0)
  return;
 out[0] = '\0';
 e_gdbmi_record_init(&r);
 while (start < len)
 {
  for (end = start; end < len && text[end] != '\n'; end++)
   ;
  e_gdbmi_join_one(text + start, end - start, out, n, &r);
  start = end + 1;
 }
 e_gdbmi_record_free(&r);
}

/**
 * e_gdbmi_number_pair - Read "N.M" at @p.
 * Return: 1 with @major and @minor set when @p starts such a pair.
 */
static int e_gdbmi_number_pair(const char *p, const char *end, int *major,
                               int *minor)
{
 const char *q = p;
 int a = 0, b = 0, digits = 0;

 while (q < end && e_gdbmi_is_digit((unsigned char)*q)
        && digits < E_GDBMI_TOKEN_DIGITS_MAX)
 {
  a = a * E_GDBMI_DECIMAL_BASE + (*q++ - '0');
  digits++;
 }
 if (digits == 0 || q >= end || *q != E_GDBMI_VERSION_SEP)
  return(0);
 q++;
 digits = 0;
 while (q < end && e_gdbmi_is_digit((unsigned char)*q)
        && digits < E_GDBMI_TOKEN_DIGITS_MAX)
 {
  b = b * E_GDBMI_DECIMAL_BASE + (*q++ - '0');
  digits++;
 }
 if (digits == 0)
  return(0);
 *major = a;
 *minor = b;
 return(1);
}

int e_gdbmi_version_of(const char *banner, int *major, int *minor)
{
 const char *end, *p;
 int found = 0;

 if (!banner)
  return(0);
 end = strchr(banner, '\n');
 if (!end)
  end = banner + strlen(banner);
 for (p = banner; p < end; p++)
 {
  if (!e_gdbmi_is_digit((unsigned char)*p))
   continue;
  /* Inside a number, or the third part of "7.12.1": not a pair's start. */
  if (p > banner && (e_gdbmi_is_digit((unsigned char)p[-1])
                     || p[-1] == E_GDBMI_VERSION_SEP))
   continue;
  if (e_gdbmi_number_pair(p, end, major, minor))
   found = 1;
 }
 return(found);
}

int e_gdbmi_list_has(const E_GDBMI_RECORD *r, const char *path,
                     const char *word)
{
 const E_GDBMI_NODE *item;
 const char *text;

 for (item = e_gdbmi_first_item(r, e_gdbmi_find(r, path)); item;
      item = e_gdbmi_next_item(r, item))
 {
  text = e_gdbmi_text_of(r, item);
  if (text && !strcmp(text, word))
   return(1);
 }
 return(0);
}
