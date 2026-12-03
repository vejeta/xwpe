/* debpath_place.c -- print the place e_d_cmd_place writes for a debugger.
 *
 * debpath_place SYNTAX FILE LINE
 *
 * SYNTAX is gdb, gdbmi or pdb.  The place is printed alone on one line and
 * the exit status is 0; a name the debugger cannot be told is refused with
 * the sentence for the user on one line, prefixed "REFUSED: ", and status 1.
 * The contract test hands the printed place to the real debugger, so a
 * debugger whose reader changes fails there, not in a user's session.
 * Links we_debpath.c and we_fmt.c only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_debpath.h"

#define PLACE_BUF 4096
#define EXIT_REFUSED 1
#define EXIT_USAGE 2
#define ARG_SYNTAX 1
#define ARG_FILE 2
#define ARG_LINE 3
#define ARG_COUNT 4

struct syntax_name {
	const char *name;
	E_D_SYNTAX syntax;
};

static const struct syntax_name SYNTAXES[] = {
	{ "gdb", E_D_SYNTAX_GDB },
	{ "gdbmi", E_D_SYNTAX_GDB_MI },
	{ "pdb", E_D_SYNTAX_PDB },
};

/** The syntax called @name, or -1 when there is none. */
static int syntax_of(const char *name)
{
	size_t i;

	for (i = 0; i < sizeof SYNTAXES / sizeof SYNTAXES[0]; i++)
		if (strcmp(SYNTAXES[i].name, name) == 0)
			return (int)SYNTAXES[i].syntax;
	return -1;
}

int main(int argc, char **argv)
{
	char place[PLACE_BUF];
	char why[PLACE_BUF];
	int syntax;

	if (argc != ARG_COUNT)
		return EXIT_USAGE;
	syntax = syntax_of(argv[ARG_SYNTAX]);
	if (syntax < 0)
		return EXIT_USAGE;
	if (!e_d_cmd_place((E_D_SYNTAX)syntax, argv[ARG_FILE],
			   atoi(argv[ARG_LINE]), place, sizeof place, why,
			   sizeof why)) {
		printf("REFUSED: %s\n", why);
		return EXIT_REFUSED;
	}
	printf("%s\n", place);
	return 0;
}
