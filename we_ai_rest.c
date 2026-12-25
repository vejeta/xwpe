/* we_ai_rest.c -- how the files were as a turn of a hosted engine ended, and what changed since (we_ai_rest.h). */
#include <stdlib.h>
#include <string.h>

#include "we_ai_rest.h"

#define REST_SHOWN 3                 /* how many names the line has before "and N more" */

static int rest_cmp(const void *a, const void *b)
{
 return strcmp(((const WpeRestFile *)a)->path, ((const WpeRestFile *)b)->path);
}

/** rest_look - How the file is now; a name with no file is a look that is not known. */
static void rest_look(const char *path, WpeSeen *seen)
{
 if (wpe_seen_look_name(path, 0, seen) != 0) wpe_seen_forget(seen);
}

/** rest_find - The entry of a path in a sorted list, or NULL. */
static WpeRestFile *rest_find(const WpeRest *r, const char *path)
{
 WpeRestFile key;

 key.path = (char *)path;
 return r->n > 0 ? bsearch(&key, r->file, (size_t)r->n, sizeof key, rest_cmp) : NULL;
}

/** wpe_rest_free - See we_ai_rest.h. */
void wpe_rest_free(WpeRest *r)
{
 int i;

 for (i = 0; i < r->n; i++) free(r->file[i].path);
 free(r->file);
 memset(r, 0, sizeof *r);
}

/** wpe_rest_add - See we_ai_rest.h. */
int wpe_rest_add(WpeRest *r, const char *path)
{
 WpeRestFile *grown = realloc(r->file, (size_t)(r->n + 1) * sizeof *grown);

 if (!grown) return -1;
 r->file = grown;
 grown[r->n].path = strdup(path);
 if (!grown[r->n].path) return -1;
 rest_look(path, &grown[r->n].seen);
 r->n++;
 return 0;
}

/** wpe_rest_done - See we_ai_rest.h. */
void wpe_rest_done(WpeRest *r)
{
 if (r->n > 0) qsort(r->file, (size_t)r->n, sizeof *r->file, rest_cmp);
}

/** wpe_rest_again - See we_ai_rest.h. */
int wpe_rest_again(WpeRest *r, const char *path)
{
 WpeRestFile *had = rest_find(r, path);

 if (had) {
  rest_look(path, &had->seen);
  return 0;
 }
 if (wpe_rest_add(r, path) != 0) return -1;
 wpe_rest_done(r);
 return 0;
}

/** rest_changed - Is it another file than it was, or written since, or gone, or there again? */
static int rest_changed(const WpeSeen *then, const WpeSeen *now)
{
 if (!wpe_seen_known(then) || !wpe_seen_known(now)) return wpe_seen_known(then) != wpe_seen_known(now);
 return wpe_seen_judge_untouched(then, now) != WPE_SEEN_SAME;
}

/** wpe_rest_differs - See we_ai_rest.h. */
int wpe_rest_differs(const WpeRest *then, const WpeRest *now, const char ***names)
{
 const char **l = malloc((size_t)(now->n + then->n + 1) * sizeof *l);
 WpeSeen seen;
 int i, n = 0;

 *names = l;
 if (!l) return -1;
 for (i = 0; i < now->n; i++) {
  const WpeRestFile *had = rest_find(then, now->file[i].path);

  if (!had || rest_changed(&had->seen, &now->file[i].seen)) l[n++] = now->file[i].path;
 }
 for (i = 0; i < then->n; i++) {     /* as the last commit has it now, or gone */
  if (rest_find(now, then->file[i].path)) continue;
  rest_look(then->file[i].path, &seen);
  if (rest_changed(&then->file[i].seen, &seen)) l[n++] = then->file[i].path;
 }
 return n;
}

/** rest_below - The name of a file without the folder it is in. */
static const char *rest_below(const char *path, const char *root)
{
 size_t l = strlen(root);

 if (l == 0 || strncmp(path, root, l) != 0) return path;
 while (path[l] == '/') l++;
 return path + l;
}

/** wpe_rest_sentence - See we_ai_rest.h. */
void wpe_rest_sentence(char *out, size_t n, const char *const *names, int count, const char *root)
{
 int i, shown = count < REST_SHOWN ? count : REST_SHOWN;
 WpeFmtText t;

 wpe_fmt_begin_shown(&t, out, n);
 wpe_fmt_add(&t, "[agent] %d %s changed while no turn ran: ", count, count == 1 ? "file" : "files");
 for (i = 0; i < shown; i++) wpe_fmt_add(&t, "%s%s", i ? ", " : "", rest_below(names[i], root));
 if (count > shown) wpe_fmt_add(&t, " and %d more", count - shown);
 wpe_fmt_add(&t, ". %s not in the next review.", count == 1 ? "It is" : "They are");
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED) (void)wpe_fmt_shown(out, n, "%s", "");
}
