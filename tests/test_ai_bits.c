/* test_ai_bits.c -- unit test for the table of permission bits (we_ai_bits.c).
 *
 * What goes wrong if it breaks: a revert gives a file bits it never had, a private key opened to all or a script
 * that does not run, or a change of the bits is not seen.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_ai_bits.h"
#include "linebuf.h"

#define ROOT "/ws"
#define MANY 100000
#define SETUID_711 ((4u << 9) | 0711u)      /* a number in the table; no file gets it here */

static int fails, rows;

static void chk(const char *row, int ok)
{
 rows++;
 if (ok) return;
 fails++;
 printf("FAIL: %s\n", row);
}

static int has(const WpeBits *b, const char *path, mode_t want)
{
 mode_t got = 0;
 return wpe_bits_of(b, path, &got) && got == want;
}

static void some(WpeBits *b)
{
 memset(b, 0, sizeof *b);
 (void)wpe_bits_add(b, ROOT "/z run.sh", 0755);
 (void)wpe_bits_add(b, ROOT "/a.c", 0644);
 (void)wpe_bits_add(b, ROOT "/key\n2", 0600);
 (void)wpe_bits_add(b, ROOT "/b.c", 0644);
 (void)wpe_bits_add(b, ROOT "/su", SETUID_711);
 wpe_bits_settle(b);
}

/* @scenario SC-ai-revert-bits-U01: each file has its own bits back, from the table and from its text. */
static void row_each_file_has_its_bits(void)
{
 WpeBits b, back;
 char *text;
 int i;
 some(&b);
 text = wpe_bits_text(&b);
 chk("text: read back", text && wpe_bits_read(&back, text, ROOT, NULL) == 0);
 for (i = 0; i < 2; i++) {
  const WpeBits *t = i ? &back : &b;
  chk("the common ones", has(t, ROOT "/a.c", 0644) && has(t, ROOT "/b.c", 0644));
  chk("a script", has(t, ROOT "/z run.sh", 0755));
  chk("a private file, with a line break in its name", has(t, ROOT "/key\n2", 0600));
  chk("a program with setuid", has(t, ROOT "/su", SETUID_711));
  chk("only those that differ are kept by name", t->n == 3 && t->looked == 5);
 }
 wpe_bits_free(&back);
 wpe_bits_free(&b);
 free(text);
}

/* @scenario SC-ai-revert-bits-U02: a text that is cut or foreign is none, and a look that was cut answers nothing. */
static void row_what_is_not_whole_is_nothing(void)
{
 static const char *const bad[] = {
  "", "xwpe bits 2\nc 420 1 0\n=\n", "xwpe bits 1\n=\n", "xwpe bits 1\nc 420 1 0\n", "xwpe bits 1\nc 420 1 0\n=\nmore\n",
  "xwpe bits 1\nf 420 /ws/a\nc 420 1 0\n=\n", "xwpe bits 1\nc 420 1 0\nc 420 1 0\n=\n",
  "xwpe bits 1\nc 4096 1 0\n=\n", "xwpe bits 1\nc 420 1 0\nf 4096 /ws/a\n=\n", "xwpe bits 1\nc 420 1 0\nf 420 /etc/passwd\n=\n",
  "xwpe bits 1\nc 420 1 0\nf 420 /ws/../etc/passwd\n=\n", "xwpe bits 1\nc 420 -1 0\n=\n" };
 WpeBits b;
 mode_t got;
 char *text;
 size_t i, whole;
 int wrong = 0;
 for (i = 0; i < sizeof bad / sizeof bad[0]; i++) chk(bad[i], wpe_bits_read(&b, bad[i], ROOT, NULL) != 0 && b.n == 0);
 some(&b);
 text = wpe_bits_text(&b);
 wpe_bits_free(&b);
 whole = text ? strlen(text) : 0;
 for (i = 0; i < whole; i++) {
  char *part = strndup(text, i);
  wrong += !part || wpe_bits_read(&b, part, ROOT, NULL) == 0;
  free(part);
 }
 chk("cut anywhere", wrong == 0);
 free(text);
 memset(&b, 0, sizeof b);
 chk("nothing looked at", !wpe_bits_of(&b, ROOT "/a.c", &got));
 some(&b);
 b.cut = 1;
 chk("not every file looked at", !wpe_bits_of(&b, ROOT "/a.c", &got));
 wpe_bits_free(&b);
}

/* @scenario SC-ai-revert-bits-U03: a project of very many files is a short text. */
static void row_very_many_files(void)
{
 WpeBits b;
 char name[64], *text;
 int i, right = 0;
 memset(&b, 0, sizeof b);
 for (i = 0; i < MANY; i++) {
  snprintf(name, sizeof name, ROOT "/f%d", i);
  (void)wpe_bits_add(&b, name, i % 10000 ? 0644 : 0755);
 }
 wpe_bits_settle(&b);
 for (i = 0; i < MANY; i++) {
  snprintf(name, sizeof name, ROOT "/f%d", i);
  right += has(&b, name, i % 10000 ? 0644 : 0755);
 }
 chk("many: each has its bits", right == MANY);
 text = wpe_bits_text(&b);
 chk("many: a short text", text && strlen(text) < 1000);
 free(text);
 wpe_bits_free(&b);
}

int main(void)
{
 row_each_file_has_its_bits();
 row_what_is_not_whole_is_nothing();
 row_very_many_files();
 printf("test_ai_bits: %d checks, %d failed\n", rows, fails);
 return fails != 0;
}
