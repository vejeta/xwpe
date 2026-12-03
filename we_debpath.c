/* The file names a debugger is started on, and the terminal it runs in:
 * copied or read whole, or refused, never cut.  A debugger started on a
 * shortened name fails at once, and the user would see the debugger end with
 * no reason given; refusing lets the editor say the name is too long instead.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "we_debpath.h"
#include "we_fmt.h"

int e_d_copy_arg(char *out, size_t n, const char *src)
{
	size_t len = strlen(src);

	if (len >= n) {
		out[0] = '\0';
		return (-1);
	}
	memcpy(out, src, len + 1);
	return (0);
}

int e_d_debuggee_path(char *out, size_t n, const char *dir, const char *name)
{
	if (wpe_fmt_whole(out, n, "%s/%s", dir, name) != WPE_FMT_OK) {
		out[0] = '\0';
		return (-1);
	}
	return (0);
}

/**
 * tty_name_ends - Whether a byte the script sent ends the terminal's name.
 * @byte: the byte just read off the pipe.
 *
 * The script writes the name with `tty` or `echo`, so a line break ends it; a
 * NUL ends it too, as it ends every other name the editor holds.
 */
static int tty_name_ends(char byte)
{
	return (byte == '\n' || byte == '\0');
}

int e_d_read_tty_name(int fd, char *out, size_t n)
{
	char byte;
	size_t i;

	/* One byte a read, and only while room is left for the terminator: the
	   debugger's own output follows the name on the same pipe, so a read that
	   took more than the name would swallow its first bytes. */
	for (i = 0; i + 1 < n; i++) {
		if (read(fd, &byte, 1) != 1 || tty_name_ends(byte))
			break;           /* the script sent no more, or the name ends here */
		out[i] = byte;
	}
	/* Every byte but the last one holds a name byte, so one more byte says
	   whether the name ends there or goes on.  A name that goes on is refused
	   whole: cut short it would be the name of some other file. */
	if (i + 1 == n && read(fd, &byte, 1) == 1 && !tty_name_ends(byte)) {
		out[0] = '\0';
		return (-1);
	}
	out[i] = '\0';
	return (0);
}

/* ---- a place in a command to a debugger ---- */

#define PLACE_LINE_SEP   ':'
#define PLACE_QUOTE      '"'
#define PLACE_APOSTROPHE '\''
#define PLACE_BACKSLASH  '\\'
#define PLACE_COMMA      ','
#define PLACE_SEMICOLON  ';'
#define PLACE_HIGH_BYTE  0x80         /* a byte of a multi-byte character */
#define PLACE_NUMBER_MAX 24           /* the digits of a line number */
#define PLACE_SENTENCE_FMT "%s cannot be told a file name with %s: %s"

#define WHAT_COMMA       "a comma"
#define WHAT_QUOTE       "a quote"
#define WHAT_SEMICOLON   "a semicolon"
#define WHAT_DOUBLE_SEMI "two semicolons in a row"
#define WHAT_BLANK_END   "a blank at its end"
#define WHAT_BLANK_EDGE  "a blank at its start or end"
#define WHAT_BREAK       "a line break"
#define WHAT_EMPTY       "no characters"
#define WHAT_SPLIT       "a blank or other character that ends a name"
#define WHAT_QUOTE_MIX   "a quote and a blank, colon or comma"
#define WHAT_ROOM        "more bytes than a command holds"
#define WHAT_NOT_CLASS   "a character a class name never holds"

/**
 * place_name_of - The debugger's name as the sentence says it.
 * @syntax: the debugger.
 */
static const char *place_name_of(E_D_SYNTAX syntax)
{
	switch (syntax) {
	case E_D_SYNTAX_GDB:
	case E_D_SYNTAX_GDB_MI:
		return ("gdb");
	case E_D_SYNTAX_PDB:
		return ("pdb");
	case E_D_SYNTAX_JDB:
		return ("jdb");
	case E_D_SYNTAX_DBX:
		return ("dbx");
	case E_D_SYNTAX_XDB:
		return ("xdb");
	case E_D_SYNTAX_SDB:
		return ("sdb");
	case E_D_SYNTAX_NONE:
		break;
	}
	return ("the debugger");
}

/**
 * place_refuse - Write the sentence that tells the user which debugger
 * cannot be given the name and what in it is the cause.
 * @syntax, @file: the debugger and the name; @what: the cause; @why, @why_n:
 * where the sentence goes (may be NULL).
 * Return: 0, so a caller returns it.
 */
static int place_refuse(E_D_SYNTAX syntax, const char *file, const char *what,
                        char *why, size_t why_n)
{
	if (why && why_n > 0)
		wpe_fmt_shown(why, why_n, PLACE_SENTENCE_FMT, place_name_of(syntax),
		              what, file);
	return (0);
}

/**
 * place_has_break - Does the name hold a line break?  No debugger takes
 * one in a name: the rest would be read as a command of its own.
 */
static int place_has_break(const char *file)
{
	return (strchr(file, '\n') != NULL || strchr(file, '\r') != NULL);
}

/**
 * place_blank_at - Is the byte white space?  gdb trims it at the end of a
 * quoted name and pdb at either end, so a name with it there is not whole.
 */
static int place_blank_at(const char *file, size_t at)
{
	return (isspace((unsigned char)file[at]) != 0);
}

/**
 * place_gdb_plain_byte - Is the byte one gdb reads as part of a name when
 * it is not quoted?
 */
static int place_gdb_plain_byte(unsigned char c)
{
	if (c >= PLACE_HIGH_BYTE)
		return (1);
	if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
	    (c >= '0' && c <= '9'))
		return (1);
	return (c == '_' || c == '.' || c == '/' || c == '+' || c == '-');
}

/**
 * place_gdb_starts_plain - Does the name begin with a byte gdb reads as a
 * name, and not as an option ("-"), a sign or a "*" address?
 */
static int place_gdb_starts_plain(const char *file)
{
	return (place_gdb_plain_byte((unsigned char)file[0]) &&
	        file[0] != '-' && file[0] != '+');
}

/**
 * place_all_gdb_plain - Is every byte of the name one gdb keeps in a name?
 * @quotes_ok: a quote or an apostrophe counts as such too (gdb takes them
 * in the middle of an unquoted name, measured).
 */
static int place_all_gdb_plain(const char *file, int quotes_ok)
{
	const char *p;

	for (p = file; *p; p++) {
		if (place_gdb_plain_byte((unsigned char)*p))
			continue;
		if (quotes_ok && (*p == PLACE_QUOTE || *p == PLACE_APOSTROPHE))
			continue;
		return (0);
	}
	return (1);
}

/**
 * place_has_quote - Does the name hold a double quote or an apostrophe?
 * gdb reads nothing inside quotes as an escape, so such a name cannot be
 * quoted.
 */
static int place_has_quote(const char *file)
{
	return (strchr(file, PLACE_QUOTE) != NULL ||
	        strchr(file, PLACE_APOSTROPHE) != NULL);
}

/** How gdb is given a name: as it is, in quotes, with a quote left bare. */
typedef enum { FORM_PLAIN, FORM_QUOTED, FORM_BARE, FORM_NONE } PLACE_FORM;

/**
 * place_gdb_form - The first form in which gdb keeps the name whole.
 * @file: the name, not empty and with no line break.
 * Return: the form, FORM_NONE when there is none.
 */
static PLACE_FORM place_gdb_form(const char *file)
{
	size_t last = strlen(file) - 1;

	if (place_all_gdb_plain(file, 0) && place_gdb_starts_plain(file))
		return (FORM_PLAIN);
	if (!place_has_quote(file) && !place_blank_at(file, last))
		return (FORM_QUOTED);
	if (place_all_gdb_plain(file, 1) && place_gdb_starts_plain(file))
		return (FORM_BARE);
	return (FORM_NONE);
}

/** The place being written: the bytes so far, and whether they overran. */
typedef struct {
	char *out;
	size_t n;
	size_t w;
	int mi;             /* inside an MI string: quote and backslash escaped */
	int over;
} PLACE_W;

/**
 * place_put - Add one byte to the place; one that does not fit marks the
 * place as overrun, so the whole place is refused and never cut.
 */
static void place_put(PLACE_W *p, char c)
{
	if (p->w + 1 >= p->n) {
		p->over = 1;
		return;
	}
	p->out[p->w++] = c;
}

/**
 * place_put_name_byte - Add one byte of the name, escaped when the place
 * is inside an MI string.
 */
static void place_put_name_byte(PLACE_W *p, char c)
{
	if (p->mi && (c == PLACE_QUOTE || c == PLACE_BACKSLASH))
		place_put(p, PLACE_BACKSLASH);
	place_put(p, c);
}

/**
 * place_put_delimiter - Add the quote that opens or closes a quoted name,
 * as an escaped one inside an MI string.
 */
static void place_put_delimiter(PLACE_W *p)
{
	if (p->mi)
		place_put(p, PLACE_BACKSLASH);
	place_put(p, PLACE_QUOTE);
}

/**
 * place_put_line - Add ":N" for line @line, nothing for no line.
 */
static void place_put_line(PLACE_W *p, int line)
{
	char digits[PLACE_NUMBER_MAX];
	char *d;

	if (line == E_D_PLACE_NO_LINE)
		return;
	place_put(p, PLACE_LINE_SEP);
	if (WPE_FMT_WHOLE(digits, "%d", line) != WPE_FMT_OK) {
		p->over = 1;
		return;
	}
	for (d = digits; *d; d++)
		place_put(p, *d);
}

/**
 * place_write - Write the name, in quotes or not, and its line.
 * @quoted: put the name in double quotes.
 */
static void place_write(PLACE_W *p, const char *file, int line, int quoted)
{
	const char *b;

	if (quoted)
		place_put_delimiter(p);
	for (b = file; *b; b++)
		place_put_name_byte(p, *b);
	if (quoted)
		place_put_delimiter(p);
	place_put_line(p, line);
}

/**
 * place_finish - End the place and say whether it fit.
 * Return: 1, or 0 with the place empty and the sentence of an overrun.
 */
static int place_finish(PLACE_W *p, E_D_SYNTAX syntax, const char *file,
                        char *why, size_t why_n)
{
	p->out[p->w] = '\0';
	if (!p->over)
		return (1);
	p->out[0] = '\0';
	return (place_refuse(syntax, file, WHAT_ROOM, why, why_n));
}

/**
 * place_gdb - A place for gdb, on its line interface or inside an MI string.
 * @p: the place (its mi flag says it goes inside an MI string).
 * Return: 1 or 0, as e_d_cmd_place.
 */
static int place_gdb(PLACE_W *p, E_D_SYNTAX syntax, const char *file, int line,
                     char *why, size_t why_n)
{
	PLACE_FORM form = place_gdb_form(file);

	if (form == FORM_NONE) {
		if (place_blank_at(file, strlen(file) - 1))
			return (place_refuse(syntax, file, WHAT_BLANK_END, why, why_n));
		return (place_refuse(syntax, file, WHAT_QUOTE_MIX, why, why_n));
	}
	place_write(p, file, line, form == FORM_QUOTED);
	return (place_finish(p, syntax, file, why, why_n));
}

/**
 * place_pdb - A place for pdb: the path as it is, never quoted (a quoted
 * path is not found), refused when it holds what pdb reads as more than a
 * path.
 */
static int place_pdb(PLACE_W *p, const char *file, int line, char *why,
                     size_t why_n)
{
	size_t last = strlen(file) - 1;

	if (strchr(file, PLACE_COMMA))
		return (place_refuse(E_D_SYNTAX_PDB, file, WHAT_COMMA, why, why_n));
	if (strstr(file, ";;"))
		return (place_refuse(E_D_SYNTAX_PDB, file, WHAT_DOUBLE_SEMI, why,
		                     why_n));
	if (place_blank_at(file, 0) || place_blank_at(file, last))
		return (place_refuse(E_D_SYNTAX_PDB, file, WHAT_BLANK_EDGE, why,
		                     why_n));
	place_write(p, file, line, 0);
	return (place_finish(p, E_D_SYNTAX_PDB, file, why, why_n));
}

/**
 * place_dbx - A place for dbx: the name in quotes, refused when it holds
 * a quote or a semicolon (dbx ends a command at one; not measured, so
 * refused).
 */
static int place_dbx(PLACE_W *p, const char *file, int line, char *why,
                     size_t why_n)
{
	if (strchr(file, PLACE_QUOTE))
		return (place_refuse(E_D_SYNTAX_DBX, file, WHAT_QUOTE, why, why_n));
	if (strchr(file, PLACE_SEMICOLON))
		return (place_refuse(E_D_SYNTAX_DBX, file, WHAT_SEMICOLON, why,
		                     why_n));
	place_write(p, file, line, 1);
	return (place_finish(p, E_D_SYNTAX_DBX, file, why, why_n));
}

/**
 * place_class_byte - Is the byte one a Java class name holds?
 */
static int place_class_byte(unsigned char c)
{
	if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
	    (c >= '0' && c <= '9'))
		return (1);
	return (c == '_' || c == '$' || c == '.');
}

/**
 * place_jdb - A place for jdb: the class and the line, refused when the
 * "class" holds a byte no class name does (jdb would read it as a word).
 */
static int place_jdb(PLACE_W *p, const char *cls, int line, char *why,
                     size_t why_n)
{
	const char *b;

	for (b = cls; *b; b++)
		if (!place_class_byte((unsigned char)*b))
			return (place_refuse(E_D_SYNTAX_JDB, cls, WHAT_NOT_CLASS, why,
			                     why_n));
	place_write(p, cls, line, 0);
	return (place_finish(p, E_D_SYNTAX_JDB, cls, why, why_n));
}

/**
 * place_plain_only - A place for xdb or sdb: the name as it is, refused
 * when it holds a byte they might read as the end of it (not measured: no
 * such debugger on the hosts that test this).
 */
static int place_plain_only(PLACE_W *p, E_D_SYNTAX syntax, const char *file,
                            int line, char *why, size_t why_n)
{
	if (!place_all_gdb_plain(file, 0) || !place_gdb_starts_plain(file))
		return (place_refuse(syntax, file, WHAT_SPLIT, why, why_n));
	place_write(p, file, line, 0);
	return (place_finish(p, syntax, file, why, why_n));
}

/**
 * place_dispatch - Write the place by the debugger's own rule.
 * Return: 1 or 0, as e_d_cmd_place.
 */
static int place_dispatch(PLACE_W *p, E_D_SYNTAX syntax, const char *file,
                          int line, char *why, size_t why_n)
{
	switch (syntax) {
	case E_D_SYNTAX_GDB:
		return (place_gdb(p, syntax, file, line, why, why_n));
	case E_D_SYNTAX_GDB_MI:
		p->mi = 1;
		return (place_gdb(p, syntax, file, line, why, why_n));
	case E_D_SYNTAX_PDB:
		return (place_pdb(p, file, line, why, why_n));
	case E_D_SYNTAX_JDB:
		return (place_jdb(p, file, line, why, why_n));
	case E_D_SYNTAX_DBX:
		return (place_dbx(p, file, line, why, why_n));
	case E_D_SYNTAX_XDB:
	case E_D_SYNTAX_SDB:
		return (place_plain_only(p, syntax, file, line, why, why_n));
	case E_D_SYNTAX_NONE:
		break;
	}
	return (place_refuse(syntax, file, WHAT_SPLIT, why, why_n));
}

int e_d_cmd_place(E_D_SYNTAX syntax, const char *file, int line,
                  char *out, size_t n, char *why, size_t why_n)
{
	PLACE_W p;

	if (why && why_n > 0)
		why[0] = '\0';
	if (n > 0)
		out[0] = '\0';
	if (n == 0)
		return (place_refuse(syntax, file, WHAT_ROOM, why, why_n));
	if (!file[0])
		return (place_refuse(syntax, file, WHAT_EMPTY, why, why_n));
	if (place_has_break(file))
		return (place_refuse(syntax, file, WHAT_BREAK, why, why_n));
	p.out = out;
	p.n = n;
	p.w = 0;
	p.mi = 0;
	p.over = 0;
	return (place_dispatch(&p, syntax, file, line, why, why_n));
}

void e_d_gdbmi_quote(char *out, size_t n, const char *in)
{
	size_t w = 0;

	for (; *in && w + 2 < n; in++) {
		if (*in == PLACE_QUOTE || *in == PLACE_BACKSLASH)
			out[w++] = PLACE_BACKSLASH;
		out[w++] = *in;
	}
	out[w] = '\0';
}
