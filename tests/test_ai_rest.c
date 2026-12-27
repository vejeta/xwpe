/* test_ai_rest.c -- unit test for the files that changed between two turns (we_ai_rest.c).
 *
 * Covers: a file nobody touched, one written, one made, one removed, one that is as the last commit has it
 * again, one the editor changed for him, and the line for one, three and more files.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_ai_rest.h"
#include "linebuf.h"
#include "testdir.h"

static int fails, rows;
static char dir[512];

static void check(const char *row, int ok)
{
 rows++;
 if (ok) return;
 fails++;
 fprintf(stderr, "FAIL: %s\n", row);
}

static const char *at(const char *name)
{
 static char path[1024];

 if (test_path_join(path, sizeof path, dir, name) != 0) path[0] = '\0';
 return path;
}

static void put(const char *name, const char *text)
{
 FILE *f = fopen(at(name), "w");

 if (!f) { check(name, 0); return; }
 fputs(text, f);
 fclose(f);
}

/** differs - Compare and write the names that differ, without the folder, with a blank behind each. */
static const char *differs(const WpeRest *then, const WpeRest *now)
{
 static char said[1024];
 const char **names;
 int i, n = wpe_rest_differs(then, now, &names);

 said[0] = '\0';
 for (i = 0; i < n; i++) {
  strncat(said, names[i] + strlen(dir) + 1, sizeof said - strlen(said) - 2);
  strcat(said, " ");
 }
 free(names);
 return said;
}

static void what_changed(void)
{
 WpeRest then, now;

 memset(&then, 0, sizeof then);
 memset(&now, 0, sizeof now);
 put("same", "a\n"); put("written", "a\n"); put("gone", "a\n"); put("clean", "a\n"); put("saved", "a\n"); put("back", "a\n");
 check("the list of the turn's end", !wpe_rest_add(&then, at("written")) && !wpe_rest_add(&then, at("same")) &&
       !wpe_rest_add(&then, at("gone")) && !wpe_rest_add(&then, at("clean")) && !wpe_rest_add(&then, at("saved")) &&
       !wpe_rest_add(&then, at("back")) && !wpe_rest_add(&then, at("never")));
 wpe_rest_done(&then);
 put("written", "a, and more\n"); put("made", "b\n"); put("clean", "as committed\n"); put("saved", "his own words\n");
 put("his", "his own words\n"); put("back", "what r put back\n");
 remove(at("gone"));
 check("his Save and his r", !wpe_rest_again(&then, at("saved")) && !wpe_rest_again(&then, at("his")) &&
       !wpe_rest_again(&then, at("back")));
 check("the list of the next task", !wpe_rest_add(&now, at("same")) && !wpe_rest_add(&now, at("written")) &&
       !wpe_rest_add(&now, at("saved")) && !wpe_rest_add(&now, at("made")) && !wpe_rest_add(&now, at("his")) &&
       !wpe_rest_add(&now, at("gone")));        /* git names a removed file too */
 wpe_rest_done(&now);
 check("made, written, removed, and one git calls clean again", !strcmp(differs(&then, &now), "gone made written clean "));
 check("nothing changed", !strcmp(differs(&now, &now), ""));
 wpe_rest_free(&then);
 wpe_rest_free(&now);
 check("two empty lists", !strcmp(differs(&then, &now), ""));
}

static void the_line(void)
{
 static const char *const names[] = { "/w/a.c", "/w/sub/b.c", "/w/c", "/w/d", "/w/e" };
 char line[200];

 wpe_rest_sentence(line, sizeof line, names, 1, "/w");
 check("one file", !strcmp(line, "[agent] 1 file changed while no turn ran: a.c. It is not in the next review."));
 wpe_rest_sentence(line, sizeof line, names, 3, "/w");
 check("three files", !strcmp(line, "[agent] 3 files changed while no turn ran: a.c, sub/b.c, c. They are not in the next review."));
 wpe_rest_sentence(line, sizeof line, names, 5, "/w");
 check("five files",
       !strcmp(line, "[agent] 5 files changed while no turn ran: a.c, sub/b.c, c and 2 more. They are not in the next review."));
}

int main(void)
{
 const char *top = getenv("TMPDIR");

 snprintf(dir, sizeof dir, "%s/xwpe-rest.XXXXXX", top && *top ? top : "/tmp");
 if (!mkdtemp(dir)) { fprintf(stderr, "FAIL: no folder to work in\n"); return 1; }
 what_changed();
 the_line();
 test_dir_remove_tree(dir);
 fails += test_dir_failures;
 if (fails) { fprintf(stderr, "test_ai_rest: %d of %d failed\n", fails, rows); return 1; }
 printf("test_ai_rest: %d checks\n", rows);
 return 0;
}
