/* test_lsp_doctor.c -- unit test for e_lsp_doc_is_new (we_lsp.c): the dedup gate
 * for a server-pushed display document (the Metals Doctor).  Metals re-PUSHES
 * the same Doctor on every build/index event, so the editor must render it only
 * when it actually changed -- otherwise the report flickers and the "Doctor
 * updated" note repeats in Messages.  The gate is also reset per language-server
 * session (the caller NULLs *last on each fresh start), so a re-started Metals
 * shows its Doctor again rather than being deduped away forever -- the
 * "only appears the first time LSP starts" bug.  Pure, no server, no skip. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>

#include "../we_lsp.h"
#include "test_watchdog.h"

#define MAIN_GUARD_S 60         /* the whole test, pure and fast: a hang is a bug */

static int fails;

static void check(const char *name, int got, int want)
{
 if (got == want)
  printf("ok   - %s\n", name);
 else
 {
  printf("FAIL - %s (want %d, got %d)\n", name, want, got);
  fails++;
 }
}

#define UTF8_LOCALE    "C.UTF-8"
#define NON_UTF8_LOCALE "C"
#define LATIN1_LOCALE  "en_US.ISO-8859-15"
#define LOCALE_REQUIRED 0
#define LOCALE_OPTIONAL 1

/* The decoder's answer for @html, compared to @want byte for byte. */
static void check_text(const char *name, const char *html, const char *want)
{
 char *got = e_lsp_html_to_text(html);

 if (got && !strcmp(got, want))
  printf("ok   - %s\n", name);
 else
 {
  printf("FAIL - %s (want \"%s\", got \"%s\")\n", name, want,
         got ? got : "(null)");
  fails++;
 }
 free(got);
}

/* A UTF-8 terminal: the entities of every form, the status icons as
   themselves, and the ones that must not reach the screen. */
static void rows_utf8_locale(void)
{
 if (!setlocale(LC_ALL, UTF8_LOCALE))
 {
  printf("FAIL - the %s locale is not installed\n", UTF8_LOCALE);
  fails++;
  return;
 }
 check_text("named entities", "a&amp;b &lt;c&gt; &quot;d&quot; e&nbsp;f",
            "a&b <c> \"d\" e f");
 check_text("apostrophe entity", "it&#39;s &#x27;x&#X27;", "it's 'x'");
 check_text("decimal and hex numeric entities", "&#65;&#x42;&#X43;&#97;",
            "ABCa");
 check_text("numeric entity above 127 is the character", "&#233;&#xe9;",
            "\xc3\xa9\xc3\xa9");
 check_text("cross icon", "&#10060; failed", "\xe2\x9d\x8c failed");
 check_text("check icon", "&#9989; ok", "\xe2\x9c\x85 ok");
 check_text("warning icon drops its emoji selector", "&#9888;&#65039; warn",
            "\xe2\x9a\xa0 warn");
 check_text("wide emoji past the BMP", "&#x1F600;", "\xf0\x9f\x98\x80");
 check_text("a literal icon passes", "\xe2\x9c\x85 ok", "\xe2\x9c\x85 ok");
 check_text("tags and entities together",
            "<h1>A &amp; B</h1><p>&#9989; x</p>", "A & B\n\xe2\x9c\x85 x\n");
 check_text("a lone emoji selector stays as it is", "a&#65039;b",
            "a\xef\xb8\x8f" "b");
 check_text("a no-column character past U+FFFF stays as it is",
            "x&#xE0100;y", "x\xf3\xa0\x84\x80y");
 check_text("a zero-width joiner in an emoji sequence stays",
            "&#x1F468;&#x200D;&#x1F4BB;",
            "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x92\xbb");
 check_text("a zero-width non-joiner in a Persian word stays",
            "\xd9\x85\xe2\x80\x8c\xd9\x8a", "\xd9\x85\xe2\x80\x8c\xd9\x8a");
 check_text("a combining mark stays on its letter", "e&#x301;",
            "e\xcc\x81");
 check_text("a byte order mark entity is written out", "x&#xFEFF;y",
            "x\\ufeffy");
 check_text("eight hex digits past the last code point stay as written",
            "&#xFFFFFFFF; &#x7FFFFFFF;", "&#xFFFFFFFF; &#x7FFFFFFF;");
 check_text("a right-to-left override entity is written out", "x&#8238;y",
            "x\\u202ey");
 check_text("a right-to-left override byte sequence is written out",
            "x\xe2\x80\xaey", "x\\u202ey");
 check_text("a zero-width mark entity is written out", "x&#8207;y",
            "x\\u200fy");
 check_text("a control entity stays as written", "x&#27;y", "x&#27;y");
 check_text("a hex control entity stays as written", "x&#x1b;y", "x&#x1b;y");
 check_text("a C1 control entity stays as written", "x&#133;y", "x&#133;y");
 check_text("a DEL entity stays as written", "x&#127;y", "x&#127;y");
 check_text("a raw escape byte is shown as ^[", "x\x1b[2Jy", "x^[[2Jy");
 check_text("a raw NUL-free C0 byte is shown as ^X", "a\x01" "b", "a^Ab");
 check_text("an unknown name stays as written", "&bogus; &amp", "&bogus; &amp");
 check_text("an entity with no digits stays as written", "&#; &#x; &#xZZ;",
            "&#; &#x; &#xZZ;");
 check_text("an entity with no semicolon stays as written", "&#65 &#x41",
            "&#65 &#x41");
 check_text("zero stays as written", "&#0; &#x0;", "&#0; &#x0;");
 check_text("past the last code point stays as written",
            "&#1114112; &#99999999999999;", "&#1114112; &#99999999999999;");
 check_text("a surrogate stays as written", "&#55296; &#xDFFF;",
            "&#55296; &#xDFFF;");
 check_text("an ampersand alone stays", "fish & chips", "fish & chips");
}

/* A terminal that is not UTF-8 (the C locale, Latin-9): the icons are words,
   never the raw entity and never a byte the terminal cannot show.  The C
   locale is always there; a builder may lack Latin-9 (@optional), which is
   then said and passed over, since C already holds every row. */
static void rows_plain_locale(const char *locale, int optional)
{
 char name[96];

 if (!setlocale(LC_ALL, locale) && optional)
 {
  printf("skip - the %s locale is not installed\n", locale);
  return;
 }
 if (!setlocale(LC_ALL, locale))
 {
  printf("FAIL - the %s locale is not installed\n", locale);
  fails++;
  return;
 }
 snprintf(name, sizeof name, "[%s] cross icon", locale);
 check_text(name, "&#10060; failed", "[x] failed");
 snprintf(name, sizeof name, "[%s] check icon", locale);
 check_text(name, "&#9989; ok", "[ok] ok");
 snprintf(name, sizeof name, "[%s] warning icon with its selector", locale);
 check_text(name, "&#9888;&#65039; warn", "[!] warn");
 snprintf(name, sizeof name, "[%s] a character it cannot show", locale);
 check_text(name, "a&#233;b &#x1F600;", "a?b ?");
 snprintf(name, sizeof name, "[%s] ASCII entities decode", locale);
 check_text(name, "&amp;&#65;&#x42;&lt;", "&AB<");
 snprintf(name, sizeof name, "[%s] override entity written out", locale);
 check_text(name, "x&#8238;y", "x\\u202ey");
 snprintf(name, sizeof name, "[%s] control entity stays", locale);
 check_text(name, "x&#27;y", "x&#27;y");
 snprintf(name, sizeof name, "[%s] a mark of no column it cannot show",
          locale);
 check_text(name, "e&#x301; a&#x200D;b", "e? a?b");
}

int main(void)
{
 char *last = NULL;                       /* the caller's per-session store */

 test_watchdog_arm("test_lsp_doctor", MAIN_GUARD_S);

 rows_utf8_locale();
 rows_plain_locale(NON_UTF8_LOCALE, LOCALE_REQUIRED);
 rows_plain_locale(LATIN1_LOCALE, LOCALE_OPTIONAL);

 /* 1. first push of a session: new -> render, and *last adopts the body. */
 check("first push is new", e_lsp_doc_is_new(&last, "Doctor v1"), 1);
 check("first push adopts body", last && !strcmp(last, "Doctor v1"), 1);

 /* 2. THE DEDUP: Metals re-pushes the identical Doctor -> ignore. */
 check("identical re-push is deduped", e_lsp_doc_is_new(&last, "Doctor v1"), 0);
 check("identical re-push keeps body", last && !strcmp(last, "Doctor v1"), 1);

 /* 3. content actually changed (a new build problem) -> render again. */
 check("changed body is new", e_lsp_doc_is_new(&last, "Doctor v2"), 1);
 check("changed body adopts", last && !strcmp(last, "Doctor v2"), 1);

 /* 4. NULL body never renders and never clobbers the stored copy. */
 check("NULL body is not new", e_lsp_doc_is_new(&last, NULL), 0);
 check("NULL body keeps last", last && !strcmp(last, "Doctor v2"), 1);

 /* 5. THE "first time only" BUG: a fresh session resets *last to NULL; the same
       Doctor body that a previous session showed must render again. */
 free(last);
 last = NULL;                             /* what e_lsp_ensure does per session */
 check("re-started session shows same Doctor again",
       e_lsp_doc_is_new(&last, "Doctor v2"), 1);

 free(last);
 if (fails)
 {  printf("%d failure(s)\n", fails);  return(1);  }
 printf("all doctor-dedup checks passed\n");
 return(0);
}
