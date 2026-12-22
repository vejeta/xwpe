/* @scenario SC-ai-sandbox-taint-unit
 * test_ai_taint.c -- the facts behind the question that follows text the assistant read (we_ai_taint.c). */
#include <stdio.h>
#include <string.h>
#include "linebuf.h"
#include "../we_ai_taint.h"

static int failures;

#define CHECK(cond) \
  do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static void nothing_read_asks_nothing(void)
{
 wpe_ai_taint_begin("fetch http://typed.example/a");
 CHECK(wpe_ai_taint_source() == NULL);
 CHECK(!wpe_ai_taint_asks("http://other.example/", "other.example"));
}

static void a_read_makes_an_untyped_host_ask_once_allowed(void)
{
 wpe_ai_taint_begin("summarise notes.txt");
 wpe_ai_taint_read("file notes.txt");
 wpe_ai_taint_read("file later.txt");
 CHECK(!strcmp(wpe_ai_taint_source(), "file notes.txt"));      /* the first source is the one named */
 CHECK(wpe_ai_taint_asks("a query", "Evil.Example"));
 wpe_ai_taint_allow("evil.EXAMPLE");
 CHECK(!wpe_ai_taint_asks("another query", "EVIL.example"));  /* the host's letters do not matter */
 CHECK(wpe_ai_taint_asks("a query", "other.example"));
}

static void what_the_user_typed_is_not_asked(void)
{
 wpe_ai_taint_begin("please read http://typed.example/page");
 wpe_ai_taint_read("file notes.txt");
 CHECK(!wpe_ai_taint_asks("http://typed.example/page", "typed.example"));
 CHECK(wpe_ai_taint_asks("http://typed.example/other", "typed.example"));
}

static void a_new_run_forgets_everything(void)
{
 wpe_ai_taint_begin(NULL);
 wpe_ai_taint_read("file notes.txt");
 wpe_ai_taint_allow("a.example");
 wpe_ai_taint_begin(NULL);
 CHECK(wpe_ai_taint_source() == NULL);
 wpe_ai_taint_read("file again.txt");
 CHECK(wpe_ai_taint_asks("q", "a.example"));
}

/* A page naming many hosts cannot push an allowed one out: past the room the list is full and every new host asks. */
static void a_full_list_does_not_drop_a_host(void)
{
 char host[32];
 int i;
 wpe_ai_taint_begin(NULL);
 wpe_ai_taint_read("web first.example");
 wpe_ai_taint_allow("first.example");
 for (i = 0; i < WPE_AI_TAINT_HOSTS_MAX + 8; i++) {
  snprintf(host, sizeof host, "h%d.example", i);
  wpe_ai_taint_allow(host);
 }
 CHECK(!wpe_ai_taint_asks("q", "first.example"));
 CHECK(wpe_ai_taint_asks("q", "h31.example"));       /* the one past the room was never kept */
}

int main(void)
{
 nothing_read_asks_nothing();
 a_read_makes_an_untyped_host_ask_once_allowed();
 what_the_user_typed_is_not_asked();
 a_new_run_forgets_everything();
 a_full_list_does_not_drop_a_host();
 if (failures) return 1;
 puts("test_ai_taint: ok");
 return 0;
}
