/* The file names a debugger is started on, and the terminal it runs in:
 * copied or read whole, or refused, never cut.  A debugger started on a
 * shortened name fails at once, and the user would see the debugger end with
 * no reason given; refusing lets the editor say the name is too long instead.
 */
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
