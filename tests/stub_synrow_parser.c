/* stub_synrow_parser.c -- what the syntax_def parser (WeSyntax.c) asks of
 * the rest of the editor, answered for a test that links the parser, the path
 * and format owners and nothing else.
 *
 * The test reads the syntax_def that ships with the editor through the real
 * parser, so the rules it walks are the rules the editor loads and not a copy
 * of its reader.  The data directory is $XWPE_LIB, else the folder the test
 * runs in (make check runs in the build directory, next to syntax_def).  No
 * personal file exists for it: there is no home folder.  An error box the
 * parser would show is counted and printed.
 */
#include <stdio.h>
#include <stdlib.h>
#include "../edit.h"
#include "../we_read.h"
#include "../we_places.h"
#include "../we_grid.h"

/** How many error boxes the parser asked for while a test read the file. */
int stub_syntax_errors = 0;

static const WpeGrid stub_grid = { 80, 24, NULL, NULL, NULL, NULL };
const WpeGrid *const wpe_grid_now = &stub_grid;

int e_error(char *text, int sw, FARBE *f)
{
 (void)sw;
 (void)f;
 fprintf(stderr, "syntax_def error box: %s\n", text);
 stub_syntax_errors++;
 return 0;
}

const char *e_lib_dir(void)
{
 const char *dir = getenv("XWPE_LIB");

 if (dir && *dir)
  return dir;
 dir = getenv("srcdir");
 return dir && *dir ? dir : ".";
}

int wpe_user_home(char *buf, size_t n)
{
 if (n)
  buf[0] = '\0';
 return -1;
}

FILE *wpe_read_stream_open(const char *path, const WpeReadAsk *ask,
                           WpeReadOutcome *o)
{
 (void)ask;
 (void)o;
 return fopen(path, "r");
}
