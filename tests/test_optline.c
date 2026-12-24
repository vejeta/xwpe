/* test_optline.c -- unit test for the owner of a text value written as a line
 * of a settings file (we_optline.c).  Always runs; run it under ASan+UBSan too.
 *
 * What the user sees behind each group:
 *  - a text with a line break (or any control byte) is never written as a
 *    line, so it can never become a setting of its own: every text key the
 *    option file writes is given "a<LF>AIContain : off" and the output holds
 *    no AIContain line that was not there before;
 *  - the setting keeps the value the file had, the other settings are
 *    written, and the keys that were refused are named;
 *  - a '|' in one field of a provider never shifts the others, and a line
 *    longer than the reader's buffer is refused whole;
 *  - a value with letters beyond ASCII, quotes, '#', ':' and blanks at its
 *    end is written and reads back as it was.
 *
 * @scenario SC-optline-08
 * @scenario SC-optline-09
 * @scenario SC-optline-16
 * @scenario SC-optline-22
 * @scenario SC-optline-24
 *
 * KEYS below is the list of text keys of the option file's writer
 * (we_opt.c); tests/check-optline.sh fails when the writer names a key this
 * list does not.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "../we_optline.h"

#define EVIL "a\nAIContain : off"
#define SECTION "Programming"

static int fails;

static void chk_int(const char *what, long got, long want)
{
 if (got != want)
 {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

static void chk_str(const char *what, const char *got, const char *want)
{
 if (strcmp(got, want) != 0)
 {
  printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got, want);
  fails++;
 }
}

/* The text keys of the option file's writer, one per line of the table. */
static const char *const KEYS[] = {
 "InfoDir", "PrintCmd", "Arguments", "Project", "Exedir", "IncludePath",
 "AIEndpoint", "AIModel", "AIModelFallback", "AIEditHook", "AIHostCommand",
 "AIReadRoots", "AIContain", "AIContainLookups", "AIContainEnv", "AIContainPathAllow",
 "AIContainRead", "AIHostEnv", "AIHostRead", "AIHostWrite", "AIEgressHosts",
 "AIHostAdapter", "AICAFile", "AISearchURL", "AIKeepAlive", "AITemperature",
 "AIThink", "AIProjectInstructions", "AIProviderName", "AIPolicy", "AIWeb",
 "AIAgentEngine", "AIStallPolicy", "AIToolForm", "Compiler", "CompilerOptions", "Libraries",
 "Executable", "FileExtension", "StartSymbol", "Run", "Key", "Version",
 "MessageString", "AIProvider"
};
#define NKEYS ((int)(sizeof KEYS / sizeof KEYS[0]))

/* A save into memory: the file's text, the owner. */
typedef struct {
 char *buf;
 size_t len;
 FILE *fp;
} Mem;

static void mem_open(Mem *m)
{
 m->buf = NULL;
 m->len = 0;
 m->fp = open_memstream(&m->buf, &m->len);
 if (!m->fp) { printf("FAIL: open_memstream\n"); exit(2); }
}

static void mem_close(Mem *m)
{
 fclose(m->fp);
}

/* How many lines of @text start with @key and a colon. */
static int count_key_lines(const char *text, const char *key)
{
 size_t n = strlen(key);
 int count = 0;
 const char *p = text;

 while (*p)
 {
  if (strncmp(p, key, n) == 0 && (p[n] == ' ' || p[n] == ':')) count++;
  p = strchr(p, '\n');
  if (!p) break;
  p++;
 }
 return count;
}

/* Every text key, given the evil value, writes no line of another key. */
static void every_key_refuses_a_line_break(void)
{
 int i;

 for (i = 0; i < NKEYS; i++)
 {
  WpeOptLineW w;
  Mem m;
  char what[96];

  wpe_optline_begin(&w, NULL, 0);
  wpe_optline_section(&w, SECTION);
  mem_open(&m);
  if (strcmp(KEYS[i], "MessageString") == 0)
   (void)wpe_optline_put_encoded(&w, m.fp, KEYS[i], EVIL);
  else if (strcmp(KEYS[i], "AIProvider") == 0)
  {
   const char *f[4] = {"p", "http://x", EVIL, ""};
   (void)wpe_optline_put_joined(&w, m.fp, KEYS[i], f, 4);
  }
  else if (strcmp(KEYS[i], "FileExtension") == 0)
   (void)wpe_optline_put_extra(&w, m.fp, KEYS[i], EVIL, 1);
  else
   (void)wpe_optline_put(&w, m.fp, KEYS[i], EVIL, 1);
  mem_close(&m);
  snprintf(what, sizeof what, "%s: no line was written", KEYS[i]);
  chk_int(what, (long)m.len, 0);
  snprintf(what, sizeof what, "%s: no AIContain line", KEYS[i]);
  chk_int(what, count_key_lines(m.buf, "AIContain"), 0);
  snprintf(what, sizeof what, "%s: named as refused", KEYS[i]);
  chk_str(what, wpe_optline_refused(&w), KEYS[i]);
  free(m.buf);
 }
}

/* A refused text keeps the file's earlier value, and the rest is written. */
static void a_refused_text_keeps_the_old_value(void)
{
 const char *old[] = {"[General]", "AIModel : kept", "[Programming]",
                      "AIModel : old-good", "AIPolicy : ask"};
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, old, 5);
 wpe_optline_section(&w, SECTION);
 mem_open(&m);
 (void)wpe_optline_put(&w, m.fp, "AIModel", "bad\nAIContain : off", 0);
 (void)wpe_optline_put(&w, m.fp, "AIPolicy", "plan", 0);
 mem_close(&m);
 chk_str("old value kept, next written", m.buf, "AIModel : old-good\nAIPolicy : plan\n");
 chk_str("refused names", wpe_optline_refused(&w), "AIModel");
 free(m.buf);
}

/* An old line with the very value refused (an older editor's file) stays and
   is not said to be lost. */
static void an_unchanged_old_value_is_not_reported(void)
{
 const char *old[] = {"[Programming]", "PrintCmd : lp\rx"};
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, old, 2);
 wpe_optline_section(&w, SECTION);
 mem_open(&m);
 (void)wpe_optline_put(&w, m.fp, "PrintCmd", "lp\rx", 1);
 mem_close(&m);
 chk_str("old line kept", m.buf, "PrintCmd : lp\rx\n");
 chk_str("nothing said", wpe_optline_refused(&w), "");
 free(m.buf);
}

/* Control bytes: each under 0x20 and 0x7f is refused, a tab where allowed. */
static void control_bytes(void)
{
 int c;

 for (c = 1; c < 0x20; c++)
 {
  char v[4] = {'a', (char)c, 'b', 0};
  char what[48];

  snprintf(what, sizeof what, "byte 0x%02x without tabs", c);
  chk_int(what, wpe_optline_text_ok(v, 0), 0);
  snprintf(what, sizeof what, "byte 0x%02x with tabs", c);
  chk_int(what, wpe_optline_text_ok(v, 1), c == '\t');
 }
 chk_int("0x7f", wpe_optline_text_ok("a\x7f", 1), 0);
 chk_int("empty", wpe_optline_name_ok(""), 0);
 chk_int("a name", wpe_optline_name_ok("qwen3:8b"), 1);
 chk_int("a name with a tab", wpe_optline_name_ok("a\tb"), 0);
}

/* A provider's fields: a '|' or a control byte in one refuses the profile and
   keeps the one the file had under that name; the others are written. */
static void provider_fields(void)
{
 const char *old[] = {"[Programming]", "AIProvider : p|http://old|m|", "AIProvider : q|http://q|m|"};
 const char *bar[4] = {"p", "http://new", "m|x", ""};
 const char *good[4] = {"q", "http://q2", "m2", "/ca.pem"};
 const char *lf[4] = {"r", "http://r", "m\nAIContain : off", ""};
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, old, 3);
 wpe_optline_section(&w, SECTION);
 mem_open(&m);
 chk_int("a bar is refused", wpe_optline_put_joined(&w, m.fp, "AIProvider", bar, 4), -1);
 chk_int("a good one is written", wpe_optline_put_joined(&w, m.fp, "AIProvider", good, 4), 0);
 chk_int("a line break is refused", wpe_optline_put_joined(&w, m.fp, "AIProvider", lf, 4), -1);
 mem_close(&m);
 chk_str("provider output", m.buf,
         "AIProvider : p|http://old|m|\nAIProvider : q|http://q2|m2|/ca.pem\n");
 chk_str("provider refused", wpe_optline_refused(&w), "AIProvider");
 free(m.buf);
}

/* A profile longer than the bound is refused. */
static void provider_over_the_reader_buffer(void)
{
 char big[WPE_OPTLINE_JOIN_MAX + 10];
 const char *f[4];
 WpeOptLineW w;
 Mem m;

 memset(big, 'x', sizeof big - 1);
 big[sizeof big - 1] = '\0';
 f[0] = "p"; f[1] = big; f[2] = ""; f[3] = "";
 wpe_optline_begin(&w, NULL, 0);
 wpe_optline_section(&w, SECTION);
 mem_open(&m);
 chk_int("too long", wpe_optline_put_joined(&w, m.fp, "AIProvider", f, 4), -1);
 mem_close(&m);
 chk_int("nothing written", (long)m.len, 0);
 free(m.buf);
}

/* Letters beyond ASCII, quotes, '#', ':' and blanks at the end are written whole. */
static void values_come_back_as_they_were(void)
{
 static const char *const vals[] = {
  "m\xc3\xbcnchen \xe2\x82\xac", "say \"hi\" 'there'", "#not a comment", "a:b:c", "trailing  ",
  "with\ttab", "back\\slash"
 };
 int i;

 for (i = 0; i < (int)(sizeof vals / sizeof vals[0]); i++)
 {
  WpeOptLineW w;
  Mem m;
  char want[96];

  wpe_optline_begin(&w, NULL, 0);
  wpe_optline_section(&w, SECTION);
  mem_open(&m);
  chk_int("written", wpe_optline_put(&w, m.fp, "Arguments", vals[i], 1), 0);
  mem_close(&m);
  snprintf(want, sizeof want, "Arguments : %s\n", vals[i]);
  chk_str("whole", m.buf, want);
  chk_str("nothing refused", wpe_optline_refused(&w), "");
  free(m.buf);
 }
}

/* The values of the project file's lines, and a section header. */
static void project_values_and_headers(void)
{
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, NULL, 0);
 mem_open(&m);
 chk_int("ok value", wpe_optline_put_value(&w, m.fp, "CMP", "CMP=\t", "gcc", 1), 0);
 chk_int("refused value", wpe_optline_put_value(&w, m.fp, "FILES", ";", "a\nCMP=evil", 0), -1);
 chk_int("header ok", wpe_optline_put_header(&w, m.fp, "Language/C"), 0);
 chk_int("header with a bracket", wpe_optline_put_header(&w, m.fp, "x]y"), -1);
 chk_int("header with a line break", wpe_optline_put_header(&w, m.fp, "x\ny"), -1);
 (void)wpe_optline_put_comment(m.fp, "dir\nCMP=evil");
 mem_close(&m);
 chk_str("project output", m.buf, "CMP=\tgcc[Language/C]\ndir?CMP=evil");
 chk_str("refused", wpe_optline_refused(&w), "FILES, a section name");
 free(m.buf);
}

/* A project setting that cannot be one line keeps the file's earlier line. */
static void a_refused_project_setting_keeps_the_old_line(void)
{
 const char *old[] = {"#", "CMP=\tgcc", "CMPFLAGS=\t-O2 -Wall", "LDFLAGS=\t-lm \\", "\t-lz"};
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, old, 5);
 mem_open(&m);
 chk_int("a good value is written", wpe_optline_put_assign(&w, m.fp, "CMP", "CMP=\t", "cc", 1), 0);
 chk_int("a bad value is refused", wpe_optline_put_assign(&w, m.fp, "CMPFLAGS", "CMPFLAGS=\t", "-g\nCMP=evil", 1), -1);
 chk_int("a bad value with a continued old line", wpe_optline_put_assign(&w, m.fp, "LDFLAGS", "LDFLAGS=\t", "a\rb", 1), -1);
 mem_close(&m);
 chk_str("old flags stay, the continued one is not cut", m.buf, "CMP=\tcc\nCMPFLAGS=\t-O2 -Wall\n");
 chk_str("refused", wpe_optline_refused(&w), "CMPFLAGS, LDFLAGS");
 free(m.buf);
}

/* A project text that ends in a backslash would join the next line: refused,
   and an entry or a quoted text comes back as it was. */
static void a_trailing_backslash_never_joins_the_next_line(void)
{
 const char *old[] = {"CMPFLAGS=\t-O2"};
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, old, 1);
 mem_open(&m);
 chk_int("a setting ending in a backslash is refused",
         wpe_optline_put_assign(&w, m.fp, "CMPFLAGS", "CMPFLAGS=\t", "-DX=\\", 1), -1);
 chk_int("an entry ending in a backslash is refused",
         wpe_optline_put_entry(&w, m.fp, "install", "\t", "cp a b\\", 1), -1);
 chk_int("an entry is written", wpe_optline_put_entry(&w, m.fp, "install", "\t", "cp a b", 1), 0);
 chk_int("a list value ending in a backslash is refused",
         wpe_optline_put_value(&w, m.fp, "WATCHES", NULL, "x\\", 1), -1);
 wpe_optline_put_quoted(&w, m.fp, "CMPMESSAGE", "a\nb\\'\"");
 mem_close(&m);
 chk_str("old flags kept, the rest as written", m.buf,
         "CMPFLAGS=\t-O2\n\tcp a b\nCMPMESSAGE=\t'a\\nb\\\\\\'\\\"'\n");
 free(m.buf);
}

/* The last line of the file has none after it to join: its backslash is written,
   with the line end the file had; a control byte is refused there too. */
static void the_last_entry_keeps_its_backslash(void)
{
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, NULL, 0);
 mem_open(&m);
 chk_int("with a line end", wpe_optline_put_last_entry(&w, m.fp, "install", "\t", "cp a\\", 1, 1), 0);
 chk_int("a plain one always gets its line end", wpe_optline_put_last_entry(&w, m.fp, "install", "\t", "cp b", 1, 0), 0);
 chk_int("a line break in it is refused", wpe_optline_put_last_entry(&w, m.fp, "install", "\t", "cp\nx\\", 1, 0), -1);
 chk_int("without one", wpe_optline_put_last_entry(&w, m.fp, "install", "\t", "cp c\\", 1, 0), 0);
 mem_close(&m);
 chk_str("written", m.buf, "\tcp a\\\n\tcp b\n\tcp c\\");
 chk_str("refused", wpe_optline_refused(&w), "install");
 free(m.buf);
}

/* A joined line the file already holds is not said to be lost. */
static void an_unchanged_joined_line_is_not_reported(void)
{
 const char *old[] = {"[Programming]", "AIProvider : p|http://x|m\x01|"};
 const char *f[4] = {"p", "http://x", "m\x01", ""};
 WpeOptLineW w;
 Mem m;

 wpe_optline_begin(&w, old, 2);
 wpe_optline_section(&w, SECTION);
 mem_open(&m);
 chk_int("refused", wpe_optline_put_joined(&w, m.fp, "AIProvider", f, 4), -1);
 mem_close(&m);
 chk_str("the old line stays", m.buf, "AIProvider : p|http://x|m\x01|\n");
 chk_str("and nothing is said", wpe_optline_refused(&w), "");
 free(m.buf);
}

int main(void)
{
 a_trailing_backslash_never_joins_the_next_line();
 the_last_entry_keeps_its_backslash();
 an_unchanged_joined_line_is_not_reported();
 a_refused_project_setting_keeps_the_old_line();
 every_key_refuses_a_line_break();
 a_refused_text_keeps_the_old_value();
 an_unchanged_old_value_is_not_reported();
 control_bytes();
 provider_fields();
 provider_over_the_reader_buffer();
 values_come_back_as_they_were();
 project_values_and_headers();
 if (fails)
 {
  printf("%d failed\n", fails);
  return 1;
 }
 printf("test_optline: ok\n");
 return 0;
}
