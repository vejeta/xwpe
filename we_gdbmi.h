#ifndef WPE_GDBMI_H
#define WPE_GDBMI_H

/* gdb's machine interface (MI), the half the editor reads: one line of gdb's
   output made into a record, and the bytes of a read made into lines.

   With MI the editor learns what gdb did from named fields (the file and
   line of a stop, the number of a breakpoint, the exit code) instead of
   from sentences gdb words differently from one version and one language
   to the next.  Nothing here is localised: record kinds, classes, field
   names and "reason" values are fixed by gdb; only msg= and the console
   records carry words, and those are shown, never matched.

   Plain C over strings: no curses, no X11, no Wayland, no editor header, no
   descriptor.  It allocates only through malloc, realloc and free: a record
   and the line a splitter holds grow as the answer needs, up to one bound,
   E_GDBMI_RECORD_MAX, and are freed by their owner.  A line past the bound
   is refused whole and never overflowed.  tests/test_gdbmi.c feeds it what
   the real gdb printed (tests/transcripts/gdb-mi-*.txt). */

#include <stddef.h>

/* Sizes.  The longest real line seen is a stack of 64 frames at a long
   folder, about 50000 bytes; gdb writes what it is asked, so the bound is
   what the editor will hold for one line, not what gdb has written so far. */
#define E_GDBMI_RECORD_MAX  1048576 /* a line past this is refused whole, not read */
#define E_GDBMI_HEAD_MAX    256     /* bytes of a refused line kept to say what it was */
#define E_GDBMI_GROW_MIN    4096    /* first room of a record's text and of a line */
#define E_GDBMI_NODES_GROW_MIN 64   /* first room of a record's values */
#define E_GDBMI_CLASS_MAX   64      /* "stopped", "breakpoint-modified" */
#define E_GDBMI_DEPTH_MAX   32      /* tuples and lists inside each other */
#define E_GDBMI_KEY_MAX     128     /* one key in a lookup path ("frame.fullname") */

/* No token, no node, no text. */
#define E_GDBMI_NONE        (-1)

/* What a line is: the character that opens it, or the prompt. */
#define E_GDBMI_K_NONE      0   /* not a record (a failed parse) */
#define E_GDBMI_K_RESULT    1   /* ^ the answer to a command */
#define E_GDBMI_K_EXEC      2   /* * the program ran or stopped */
#define E_GDBMI_K_STATUS    3   /* + progress of a slow command */
#define E_GDBMI_K_NOTIFY    4   /* = something changed in gdb */
#define E_GDBMI_K_CONSOLE   5   /* ~ gdb's own words, for the user */
#define E_GDBMI_K_TARGET    6   /* @ the program's output, remote targets */
#define E_GDBMI_K_LOG       7   /* & gdb's log, its stderr */
#define E_GDBMI_K_PROMPT    8   /* (gdb) closes every answer */

/* What a value is. */
#define E_GDBMI_V_STRING    1   /* "..." */
#define E_GDBMI_V_TUPLE     2   /* {name=value,...} */
#define E_GDBMI_V_LIST      3   /* [value,...] or [name=value,...] */

/* What a call returns: 0 is good, a negative number says why not. */
#define E_GDBMI_OK          0
#define E_GDBMI_ERR_SYNTAX  (-1)    /* not a line of MI */
#define E_GDBMI_ERR_TOO_LONG (-2)   /* a line past E_GDBMI_RECORD_MAX */
#define E_GDBMI_ERR_DEPTH   (-4)    /* tuples and lists nested past E_GDBMI_DEPTH_MAX */
#define E_GDBMI_ERR_NO_MEMORY (-5)  /* no room could be got for the record */

typedef struct
{
 int kind;      /* E_GDBMI_V_* */
 int name;      /* offset in the record's text, E_GDBMI_NONE for a list's bare value */
 int str;       /* a string: offset of its decoded text */
 int first;     /* a tuple or list: its first value, or E_GDBMI_NONE */
 int next;      /* the next value of the same tuple or list, or E_GDBMI_NONE */
} E_GDBMI_NODE;

/* A record holds its values and its text in arrays the parser grows, so a
   record of any size up to E_GDBMI_RECORD_MAX is read whole and a small one
   takes little.  A zero-filled record (a static one, or e_gdbmi_record_init)
   is a valid empty record: kind E_GDBMI_K_NONE, no values, no text.  Its
   owner frees it with e_gdbmi_record_free. */
typedef struct
{
 int kind;                          /* E_GDBMI_K_* */
 int token;                         /* the number before the line, or E_GDBMI_NONE */
 char klass[E_GDBMI_CLASS_MAX];     /* "done", "error", "stopped", "breakpoint-modified" */
 int root;                          /* node of the results as a tuple, or E_GDBMI_NONE */
 int stream;                        /* ~ @ &: offset of the text, else E_GDBMI_NONE */
 int nnodes;
 int ntext;
 E_GDBMI_NODE *nodes;               /* grown by the parser */
 char *text;                        /* grown by the parser */
 int nodes_room, text_room;
} E_GDBMI_RECORD;

/**
 * e_gdbmi_record_init - Make @r the empty record, holding nothing.
 * @r: memory of no known content; a record that may hold memory is freed
 * first, never initialised again.
 */
void e_gdbmi_record_init(E_GDBMI_RECORD *r);

/**
 * e_gdbmi_record_free - Give back what @r grew to hold.  @r is then the
 * empty record again, so freeing twice is harmless.
 */
void e_gdbmi_record_free(E_GDBMI_RECORD *r);

/* ---- one line ---- */

/**
 * e_gdbmi_parse_span - Read one line of gdb's MI output given by its bytes.
 * @line, @len: the line, without its line end; no terminator is needed and
 * none is read past @len.
 * @r: receives the record; every earlier content is dropped, the room it
 * grew to is kept for the next line.
 *
 * The editor can tell what gdb said (a stop, an answer, a notice, words for
 * the user) and read the places and numbers in it, without ever matching
 * gdb's sentences.  The strings are decoded: \n, \t, \e, \", \\ and the
 * octal \NNN gdb writes for bytes outside ASCII.  A line of up to
 * E_GDBMI_RECORD_MAX bytes is read whole; more values than half its bytes
 * are not MI.
 * Return: E_GDBMI_OK, or why the line is not a record (the record is then
 * of kind E_GDBMI_K_NONE and the caller goes on with the next line).
 */
int e_gdbmi_parse_span(const char *line, size_t len, E_GDBMI_RECORD *r);

/**
 * e_gdbmi_parse_line - e_gdbmi_parse_span of a '\0'-terminated line.
 */
int e_gdbmi_parse_line(const char *line, E_GDBMI_RECORD *r);

/**
 * e_gdbmi_record_max - The longest line the reader takes whole, for the
 * sentence that says what a longer one met.  The owner alone compares with
 * the bound.
 */
size_t e_gdbmi_record_max(void);

/**
 * e_gdbmi_stream_text - The words of a console, target or log record.
 * @r: a record.
 *
 * The user reads these in Messages.
 * Return: the decoded text, or NULL when @r is not a ~, @ or & record.
 */
const char *e_gdbmi_stream_text(const E_GDBMI_RECORD *r);

/* ---- reading the results ---- */

/**
 * e_gdbmi_find - The value a dotted path names in a record's results.
 * @r: a record; @path: "frame.line", "bkpt.number", "msg".
 *
 * Return: the value, or NULL when the record has none by that path.
 */
const E_GDBMI_NODE *e_gdbmi_find(const E_GDBMI_RECORD *r, const char *path);

/**
 * e_gdbmi_find_in - The value a path names inside @n (a tuple, or one item
 * of a list).
 * @n: where to start; NULL gives NULL.
 */
const E_GDBMI_NODE *e_gdbmi_find_in(const E_GDBMI_RECORD *r,
                                    const E_GDBMI_NODE *n, const char *path);

/**
 * e_gdbmi_text_of - The text of a string value.
 * Return: it, or NULL when @n is NULL or is a tuple or a list.
 */
const char *e_gdbmi_text_of(const E_GDBMI_RECORD *r, const E_GDBMI_NODE *n);

/**
 * e_gdbmi_get - The text of the string a path names: "frame.line" gives
 * "7". The line of a stop, the number of a breakpoint, a message.
 * Return: the text, or NULL when absent or not a string.
 */
const char *e_gdbmi_get(const E_GDBMI_RECORD *r, const char *path);

/**
 * e_gdbmi_get_in - e_gdbmi_get from inside @n.
 */
const char *e_gdbmi_get_in(const E_GDBMI_RECORD *r, const E_GDBMI_NODE *n,
                           const char *path);

/**
 * e_gdbmi_first_item - The first value of a list or tuple, so the Stack
 * window can show "stack=[frame={...},frame={...}]" frame by frame.
 * Return: it, or NULL when @n is NULL, a string, or empty.
 */
const E_GDBMI_NODE *e_gdbmi_first_item(const E_GDBMI_RECORD *r,
                                       const E_GDBMI_NODE *n);

/**
 * e_gdbmi_next_item - The value after @n in its list or tuple, or NULL.
 */
const E_GDBMI_NODE *e_gdbmi_next_item(const E_GDBMI_RECORD *r,
                                      const E_GDBMI_NODE *n);

/**
 * e_gdbmi_item_name - The name of a list's item ("frame" in
 * stack=[frame={...}]), or "" when it has none.
 */
const char *e_gdbmi_item_name(const E_GDBMI_RECORD *r, const E_GDBMI_NODE *n);

/**
 * e_gdbmi_number - A number gdb wrote in a string.
 * @text: the string, may be NULL; @base: 10, or 8 for the exit code (gdb
 * writes exit-code="012" for 10); @fallback: given back when @text is not
 * a number.
 */
int e_gdbmi_number(const char *text, int base, int fallback);

/* ---- bytes into lines ---- */

/* What a splitter says after each call. */
#define E_GDBMI_SPLIT_NEED_MORE 0   /* the data is used up, a partial line waits */
#define E_GDBMI_SPLIT_LINE      1   /* a whole line is ready */
#define E_GDBMI_SPLIT_OVERLONG  2   /* a line was past the bound: its head is given, the rest dropped */

/* A zero-filled splitter is a valid one with no partial line.  Its owner
   frees it with e_gdbmi_split_free. */
typedef struct
{
 char *buf;                     /* the line so far, grown up to E_GDBMI_RECORD_MAX */
 size_t len, room;
 size_t dropped;                /* bytes of this line past its head, once it is over-long */
 int dropping;                  /* inside an over-long line, up to its end */
} E_GDBMI_SPLIT;

/**
 * e_gdbmi_split_init - Make @sp the splitter with no partial line.
 * @sp: memory of no known content; one that may hold memory is reset, never
 * initialised again.
 */
void e_gdbmi_split_init(E_GDBMI_SPLIT *sp);

/**
 * e_gdbmi_split_reset - Forget a partial line, keeping the room the line
 * grew to, so the next run's lines start clean and allocate nothing.
 */
void e_gdbmi_split_reset(E_GDBMI_SPLIT *sp);

/**
 * e_gdbmi_split_free - Give back what @sp grew to hold; it is then the
 * empty splitter again.
 */
void e_gdbmi_split_free(E_GDBMI_SPLIT *sp);

/**
 * e_gdbmi_split_next - Hand out the next whole line of what a read brought.
 * @sp: the splitter; @data, @n: the bytes read; @used: how many were taken
 * already (start at 0, pass the same variable until NEED_MORE); @line:
 * receives the line, valid until the next call, without its line end and
 * '\0'-terminated; @len: its bytes; @dropped: the bytes after them that were
 * not kept (0 for a whole line).
 *
 * A read may end in the middle of a line, or in the middle of a character:
 * the partial line stays in @sp and the next read finishes it, so the
 * editor never reacts to half a stop.  A line longer than E_GDBMI_RECORD_MAX
 * is reported once, at its end, with its first E_GDBMI_HEAD_MAX bytes (so
 * the caller knows what kind of record it was) and the number of bytes it
 * dropped, and the line after it is read as a line.  One huge line costs one
 * notice and no more memory than the bound.
 * Return: E_GDBMI_SPLIT_*.
 */
int e_gdbmi_split_next(E_GDBMI_SPLIT *sp, const char *data, size_t n,
                       size_t *used, const char **line, size_t *len,
                       size_t *dropped);

/* ---- one command's answer ----
   The editor numbers each command it sends ("7-stack-list-frames"); gdb
   answers it with the result record that carries the number ("7^done,...")
   and then a (gdb) line.  Everything else gdb writes meanwhile (a stop, a
   notice, the answer to a command given up on) belongs to no request. */

/**
 * e_gdbmi_is_prompt - Is the line gdb's "(gdb)" that closes an answer?
 * @line: the line, without or with its line end; @len: its bytes.
 *
 * Only "(gdb)" and blanks: a console record that holds the same words
 * starts with '~' and never passes, and neither does program output on
 * gdb's own stdout unless it is exactly a prompt line.
 */
int e_gdbmi_is_prompt(const char *line, size_t len);

/**
 * e_gdbmi_answer_ended - Is the text so far the whole answer to command
 * @token: its result record, then a (gdb) line last?
 * @text, @len: the answer so far; @prompt_len: set to the bytes of that
 * last line, which the answer does not keep.
 *
 * A (gdb) line before the result record (an interrupt that met gdb at its
 * prompt is answered with a log record and a (gdb) of its own) never ends
 * the answer, so the user's watch reads its own value.
 * Return: 1 when the answer is whole.
 */
int e_gdbmi_answer_ended(const char *text, size_t len, int token,
                         size_t *prompt_len);

/**
 * e_gdbmi_line_is_async - Does @line belong to no request: a stop, a
 * notice, a progress record, or the result of a command whose number is
 * not @token (one given up on)?
 * @line: one whole line, without its line end; @token: the command in
 * flight.
 */
int e_gdbmi_line_is_async(const char *line, int token);

/* What reading the result of a command gave: a record, gdb's refusal, or no
   record and why.  Nobody can read "unreadable" as "gdb has no such thing". */
typedef enum
{
 E_GDBMI_READ_RECORD,       /* its result record, in @r */
 E_GDBMI_READ_REFUSED,      /* gdb's own error record, in @r */
 E_GDBMI_READ_UNREADABLE    /* no record: @why says why */
} E_GDBMI_READ_HOW;

typedef struct
{
 E_GDBMI_READ_HOW how;
 int why;                   /* E_GDBMI_ERR_* when UNREADABLE */
 size_t bytes;              /* the line's bytes, or the answer's when bytes were dropped */
} E_GDBMI_READ;

/**
 * e_gdbmi_read_result - Read the result record of command @token out of an
 * answer.
 * @text, @len: the answer, its lines joined; @dropped: how many bytes of it
 * the engine did not keep (0 for a whole answer); @token: the command; @r:
 * receives the record.
 *
 * A breakpoint's number, a watch's value, the frames of a stack come from
 * fields of this one record, whatever gdb said around it.  An answer with
 * dropped bytes is unreadable before any parse: what is left of it could
 * hold a record that ends where the cut fell.  An answer with no result
 * record of @token is unreadable too, with E_GDBMI_ERR_SYNTAX.
 * Return: how it went (then @r is of kind E_GDBMI_K_NONE unless a record
 * or a refusal was read).
 */
E_GDBMI_READ e_gdbmi_read_result(const char *text, size_t len, size_t dropped,
                                 int token, E_GDBMI_RECORD *r);

/**
 * e_gdbmi_read_value_words - The short form of the sentence, for the row of
 * a watch: the size first, so a narrow window still shows how long the value
 * was ("value of 2097152 bytes, more than the editor reads").
 * @out, @n: where it goes; @rd: what e_gdbmi_read_result gave.
 * Empty for an answer that was read or holds no record.
 */
void e_gdbmi_read_value_words(char *out, size_t n, const E_GDBMI_READ *rd);

/**
 * e_gdbmi_read_words - The one sentence that says why a result was not read.
 * @out, @n: where it goes; @rd: what e_gdbmi_read_result gave; @what: the
 * command the answer was for, without its number, or NULL.
 *
 * The user reads on the status row how long gdb's answer was and what the
 * editor reads, instead of a wrong sentence about the program.  Empty for
 * an answer that was read.
 */
void e_gdbmi_read_words(char *out, size_t n, const E_GDBMI_READ *rd,
                        const char *what);

/**
 * e_gdbmi_console_join - The words of every console record in an answer,
 * joined in the order they came.
 * @text: the answer; @out, @n: where they go, cut to fit.
 *
 * The version banner -gdb-version answers with comes as console records.
 */
void e_gdbmi_console_join(const char *text, char *out, size_t n);

/**
 * e_gdbmi_version_of - The version a gdb banner names.
 * @banner: "GNU gdb (Debian 18.1-3) 18.1\n...": the last number pair of its
 * first line is gdb's own version, whatever a vendor wrote in parentheses.
 * The banner is gdb's name and number, which gdb does not translate.
 * @major, @minor: receive it.
 * Return: 1 when the first line names one.
 */
int e_gdbmi_version_of(const char *banner, int *major, int *minor);

/**
 * e_gdbmi_list_has - Does the list a path names hold the string @word?
 * @r: a record; @path: "features"; @word: "pending-breakpoints".
 *
 * What -list-features names tells the editor whether this gdb supports
 * what the session relies on.
 */
int e_gdbmi_list_has(const E_GDBMI_RECORD *r, const char *path,
                     const char *word);

#endif /* WPE_GDBMI_H */
