/* test_ai_path_limit.c -- unit test for the assistant's paths on a system with
 * a short limit (we_ai_path.c: wpe_path_absolute_in, wpe_path_look_write,
 * wpe_path_resolve_for_read).
 *
 * macOS and the BSDs take a path of 1024 bytes, the editor's buffers hold
 * 4096.  A name between the two fits every buffer and is refused by every
 * call, so it must be refused where the path is made: the write box then says
 * the name is too long instead of asking for a write that cannot be.  This
 * system's limit is whatever it has, so the test says 1024 before the owners'
 * code is read, and builds that code into itself.  Kept apart from
 * test_ai_path.c, whose checks read this system's real limit.
 */
#include <errno.h>
#include <limits.h>
#include "linebuf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#undef PATH_MAX
#define PATH_MAX 1024

#include "../we_path.c"
#include "../we_ai_path.c"

#define SHORT_LIMIT  1024       /* the limit said above, its terminator counted */
#define NAME_PART    200        /* a name every system takes */

static int fails;

static void chk(const char *what, int ok)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		fails++;
	}
}

/* A relative name of @len bytes, in parts every system takes. */
static void name_of(char *out, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++)
		out[i] = (i % NAME_PART == NAME_PART - 1 && i + 1 < len) ? '/' : 'n';
	out[len] = '\0';
}

/* @scenario SC-path-buffers-14 */
static void the_limit_is_the_systems(void)
{
	char name[WPE_PATH_SIZE], abs[WPE_PATH_SIZE];
	const char *dir = "/w";
	size_t longest = SHORT_LIMIT - 1 - strlen("/w/");

	name_of(name, longest);
	chk("the longest path is made", wpe_path_absolute_in(dir, name, abs, sizeof abs) == 0);
	chk("and is whole", strlen(abs) == SHORT_LIMIT - 1);
	name_of(name, longest + 1);
	errno = 0;
	chk("one byte more is refused", wpe_path_absolute_in(dir, name, abs, sizeof abs) == -1);
	chk("as a name too long", errno == ENAMETOOLONG);
	chk("and leaves no path", abs[0] == '\0');
	name_of(name, SHORT_LIMIT);
	name[0] = '/';
	chk("an absolute one is refused too", wpe_path_absolute_in("", name, abs, sizeof abs) == -1);
	chk("below the root one slash", wpe_path_absolute_in("/", "a", abs, sizeof abs) == 0 && strcmp(abs, "/a") == 0);
}

/* @scenario SC-path-buffers-15 */
static void a_write_and_a_read_say_it(void)
{
	char name[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
	WpeWriteExpect x;

	name_of(name, SHORT_LIMIT + NAME_PART);
	errno = 0;
	chk("a write there is refused", wpe_path_look_write(name, real, sizeof real, &x) == -1);
	chk("as a name too long", errno == ENAMETOOLONG);
	errno = 0;
	chk("a read there is refused", wpe_path_resolve_for_read(name, real, sizeof real) == -1);
	chk("as a name too long too", errno == ENAMETOOLONG);
}

int main(void)
{
	the_limit_is_the_systems();
	a_write_and_a_read_say_it();
	if (fails) {
		printf("test_ai_path_limit: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_ai_path_limit: ok\n");
	return 0;
}
