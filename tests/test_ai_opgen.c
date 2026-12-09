/* Unit test: a kept turn entry belongs to the run that queued it
 * (we_ai_opgen.h).  No editor, no network. */
#include <stdio.h>
#include "linebuf.h"
#include "we_ai_opgen.h"

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

int main(void)
{
 /* @scenario SC-lsp-turn-10 */
 check(ai_gen_still_current(1, 7, 7), "the same generation is the running task");
 check(!ai_gen_still_current(1, 8, 7),
       "a live task of a newer generation is not the entry's task");
 check(!ai_gen_still_current(1, 7, 8),
       "an entry of a generation not yet run is not current");
 check(!ai_gen_still_current(0, 7, 7), "no task runs: nothing is current");
 return fail;
}
