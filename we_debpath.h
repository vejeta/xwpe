#ifndef WPE_DEBPATH_H
#define WPE_DEBPATH_H

/* The file names a debugger is started on, and the terminal it runs in.  Kept
   in its own file, with no editor headers, so it can be unit tested directly:
   we_debug.c is far too entangled with the editor to link on its own, and a
   name long enough to be refused cannot be made through the file system to
   test it there. */

#include <stddef.h>

/**
 * e_d_copy_arg - Copy a path into a debugger start buffer without cutting it.
 * @out: destination; @n: its size; @src: the path to copy.
 *
 * A debugger given a shortened file name stops at once ("a68g ended
 * unexpectedly"), so a path that does not fit must be refused, not trimmed.
 * Return: 0 on success, -1 when @src does not fit (@out is then empty).
 */
int e_d_copy_arg(char *out, size_t n, const char *src);

/**
 * e_d_debuggee_path - Build "dir/name", the full path a debugger is started on.
 * @out: destination; @n: its size; @dir: the file's directory; @name: its name.
 *
 * pdb and a68g are given the source's full path so they find it from any
 * working directory, however deeply the file is nested.
 * Return: 0 on success, -1 when the result does not fit in @n (@out is empty).
 */
int e_d_debuggee_path(char *out, size_t n, const char *dir, const char *name);

/* How long the script has to send the terminal's name once it holds the pipe
   (ms): it writes the name at once, so ten seconds is a script that hung, and
   the refusal box beats an editor that never answers. */
#define E_D_TTY_NAME_WAIT_MS 10000L

/**
 * e_d_read_tty_name - Read the terminal's device name the debugger's helper
 * script sends.
 * @fd: the pipe the script writes the name to; @out: receives it; @n: its size.
 *
 * The script ends the name with a line break, so the reader stops there, or at
 * a NUL, and the editor opens the terminal the debugged program really runs
 * on.  The name always comes back terminated, which is what keeps the open
 * that follows and the refusal box from reading the bytes past the array, and
 * a name with no room for its terminator is refused whole instead of cut: cut
 * short it would name some other file, and the debugger would run on a
 * terminal that is not the program's.  A signal that interrupts the read does
 * not end the name, and a script that sends nothing for E_D_TTY_NAME_WAIT_MS
 * is refused, so the editor is never left waiting for ever.
 * Return: 0 on success, -1 when the name does not fit in @n, the script was
 * silent too long, or the read failed (@out is then empty).
 */
int e_d_read_tty_name(int fd, char *out, size_t n);

/** The debuggers a place can be written for: each reads it its own way. */
typedef enum {
	E_D_SYNTAX_GDB,         /* gdb's line interface and console */
	E_D_SYNTAX_GDB_MI,      /* inside an MI string of -break-insert */
	E_D_SYNTAX_PDB,         /* its "b", which reads a comma as the end of the place */
	E_D_SYNTAX_PDB_CLEAR,   /* its "clear", which does not */
	E_D_SYNTAX_JDB,         /* a class name, not a file */
	E_D_SYNTAX_DBX,
	E_D_SYNTAX_XDB,
	E_D_SYNTAX_SDB,
	E_D_SYNTAX_NONE         /* told no file at all (a68g): nothing to write */
} E_D_SYNTAX;

/** A place with no line: the file alone, as sdb's "e file" takes it. */
#define E_D_PLACE_NO_LINE 0

/**
 * e_d_cmd_place - Write a file and a line as one place the debugger reads
 * whole.
 * @syntax: which debugger it is for; @file: the file (for jdb the class);
 * @line: the 1-based line, or E_D_PLACE_NO_LINE for the file alone;
 * @out, @n: the place; @why, @why_n: the sentence for the user when refused.
 *
 * This is the only code that puts a file name next to a line number in a
 * command to a debugger.  A debugger splits a name at a comma, a colon or a
 * blank before a keyword (gdb), reads a comma as a condition and ";;" as
 * the next command (pdb), so the place is written in the one form that
 * debugger keeps whole, or refused.  The user then sees a breakpoint that
 * lands in the file, or is told which debugger cannot be given that name,
 * and never sees the debugger set it in another place or run a part of the
 * name as a command.
 * Return: 1 with the place in @out; 0 with @out empty and the sentence in
 * @why.
 */
int e_d_cmd_place(E_D_SYNTAX syntax, const char *file, int line,
                  char *out, size_t n, char *why, size_t why_n);

/**
 * e_d_gdbmi_quote - Copy @in into @out as the inside of an MI string:
 * quotes and backslashes escaped.
 * @out, @n: where it goes; a text that does not fit is cut at a whole byte.
 *
 * gdb over MI reads a console command or a place only through such a
 * string, so the user's command arrives as typed.
 */
void e_d_gdbmi_quote(char *out, size_t n, const char *in);

#endif /* WPE_DEBPATH_H */
