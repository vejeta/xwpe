/* we_ai_rest.h -- how the files were as a turn of a hosted engine ended, and what changed since.

   The engine lives on between two turns and may write; so may the user's git, or any other program.  Nobody
   can tell whose a change is, so it is claimed for nobody: the list is no checkpoint, nothing is put back from
   it.  It holds the files that are not as the last commit has them; the caller asks git for their names.

   Plain C with the look, path and format owners, so a unit test links it alone. */
#ifndef WE_AI_REST_H
#define WE_AI_REST_H

#include "we_fmt.h"
#include "we_seen.h"

/** One file and how it was. */
typedef struct {
 char   *path;
 WpeSeen seen;                       /* not known: no file was there */
} WpeRestFile;

/** The files of one moment, by name once wpe_rest_done has sorted them. */
typedef struct {
 WpeRestFile *file;
 int          n;
} WpeRest;

void wpe_rest_free(WpeRest *r);
/** Look at a file and add it.  Return: 0, or -1 when memory ran out. */
WPE_FMT_MUST_READ int wpe_rest_add(WpeRest *r, const char *path);
/** The list is whole: sort it.  Before any of the calls below. */
void wpe_rest_done(WpeRest *r);
/** The editor changed this file for him (his Save, his r): look at it again, or add it.  Return: 0, or -1. */
WPE_FMT_MUST_READ int wpe_rest_again(WpeRest *r, const char *path);
/** Name the files that are not in @now as @then has them.  @names: malloc'd, its names borrowed from the two
 *  lists.  Return: how many, or -1 when memory ran out. */
int wpe_rest_differs(const WpeRest *then, const WpeRest *now, const char ***names);
/** The line that names them, without the folder @root: three names, then how many more. */
void wpe_rest_sentence(char *out, size_t n, const char *const *names, int count, const char *root);

#endif
