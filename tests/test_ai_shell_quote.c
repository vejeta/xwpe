/* test_ai_shell_quote.c -- one shell word of any length (wpe_ai_shell_quote_dup).
 *
 * The word is checked against /bin/sh itself: `printf %s <word>` must write
 * back exactly the argument, for 200 generated arguments (quotes, blanks,
 * dollars, backquotes, semicolons, newlines) and for one of 30000 quotes,
 * which the old arrays of the callers could not hold.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai.h"

#define CASES        200
#define MAX_PLAIN    64
#define BIG_QUOTES   30000
#define CMD_ROOM     16
#define ALPHABET     "'\" $`;\\\n\t&|<>*?aZ09"

static int fail;

/** run_sh - What `printf %s <word>` writes, in memory (free it); NULL on failure. */
static char *run_sh(const char *word, size_t *len)
{
 size_t room = strlen(word) + CMD_ROOM, got = 0, cap = 256;
 char *cmd = malloc(room), *out = malloc(cap);
 FILE *p;
 int c;
 if (!cmd || !out) exit(2);
 snprintf(cmd, room, "printf %%s %s", word);
 p = popen(cmd, "r");
 free(cmd);
 if (!p) { free(out); return NULL; }
 while ((c = fgetc(p)) != EOF) {
  if (got + 2 > cap) {
   cap *= 2;
   out = realloc(out, cap);
   if (!out) exit(2);
  }
  out[got++] = (char)c;
 }
 pclose(p);
 out[got] = '\0';
 *len = got;
 return out;
}

/** one_case - The word for @arg writes @arg back through the shell. */
static void one_case(const char *arg, size_t id)
{
 char *word = wpe_ai_shell_quote_dup(arg), *back;
 size_t len = 0;
 if (!word) { printf("FAIL: no word (case %lu)\n", (unsigned long)id); fail++; return; }
 back = run_sh(word, &len);
 if (!back || len != strlen(arg) || memcmp(back, arg, len)) {
  printf("FAIL: the shell did not write the argument back (case %lu)\n", (unsigned long)id);
  fail++;
 }
 free(back);
 free(word);
}

/** A command line, the words of one git call, and the part that says them (-1: not the same). */
static const struct { const char *line; const char *words; int part; } PARTS[] = {
 { "git config user.name New", "git config user.name New", 0 },
 { "  git  config\tuser.name New ;", "git config user.name New", 0 },
 { "cd x && git remote add up ../up.git", "git remote add up ../up.git", 1 },
 { "git fetch; git config a.b c\ngit status", "git config a.b c", 1 },
 { "git config a.b c && echo done", "git config a.b c", 0 },
 { "git config a.b c d", "git config a.b c", -1 },
 { "git config a.b", "git config a.b c", -1 },
 { "git config a.b cd", "git config a.b c", -1 },
 { "GIT_DIR=x git config a.b c", "git config a.b c", -1 },
 { "git config a.b c && git config a.b c", "git config a.b c", -1 },
 { "git config a.b 'c'", "git config a.b c", -1 },
 { "git config a.b c; echo \"x\"", "git config a.b c", -1 },
 { "git config a.b c; echo $(date)", "git config a.b c", -1 },
 { "git config a.b c; echo `date`", "git config a.b c", -1 },
 { "git config a.b c; echo $HOME", "git config a.b c", -1 },
 { "git config a.b c \\\n; true", "git config a.b c", -1 },
 { "git config a.b c | cat", "git config a.b c", -1 },
 { "git config a.b c || true", "git config a.b c", -1 },
 { "git config a.b c & true", "git config a.b c", -1 },
 { "git config a.b c > out", "git config a.b c", -1 },
 { "f() { git config a.b c; }", "git config a.b c", -1 },
 { "git config a.b c # why", "git config a.b c", -1 },
 { "git config a.b c\r", "git config a.b c", -1 },
 { "git add *.c; git config a.b c", "git config a.b c", -1 },
};

#define PARTS_WORDS_MAX 8

/** one_line - Row @id of the table. */
static void one_line(size_t id)
{
 char words[MAX_PLAIN + 1], *argv[PARTS_WORDS_MAX], *word;
 int argc = 0, part;

 snprintf(words, sizeof words, "%s", PARTS[id].words);
 for (word = strtok(words, " "); word && argc < PARTS_WORDS_MAX; word = strtok(NULL, " "))
  argv[argc++] = word;
 part = wpe_ai_shell_plain_part(PARTS[id].line, argc, argv);
 if (part != PARTS[id].part) {
  printf("FAIL: line %lu: part %d, expected %d\n", (unsigned long)id, part, PARTS[id].part);
  fail++;
 }
}

int main(void)
{
 size_t i, k, n;
 char plain[MAX_PLAIN + 1], *big;
 unsigned seed = 7;
 for (i = 0; i < CASES; i++) {
  n = 1 + (size_t)(rand_r(&seed) % MAX_PLAIN);
  for (k = 0; k < n; k++)
   plain[k] = ALPHABET[(size_t)(rand_r(&seed) % (sizeof ALPHABET - 1))];
  plain[n] = '\0';
  one_case(plain, i);
 }
 one_case("", CASES);
 big = malloc(BIG_QUOTES + 1);
 if (!big) return 2;
 memset(big, '\'', BIG_QUOTES);
 big[BIG_QUOTES] = '\0';
 one_case(big, CASES + 1);
 free(big);
 for (i = 0; i < sizeof PARTS / sizeof PARTS[0]; i++)
  one_line(i);
 if (fail) {
  printf("%d failure(s)\n", fail);
  return 1;
 }
 printf("ok: test_ai_shell_quote\n");
 return 0;
}
