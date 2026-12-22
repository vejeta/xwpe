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
 CHECK(!wpe_ai_taint_asks("http://other.example/", "other.example", 1));
 CHECK(!wpe_ai_taint_asks_command("curl http://other.example/"));
}

static void a_read_makes_an_untyped_host_ask_once_allowed(void)
{
 wpe_ai_taint_begin("summarise notes.txt");
 wpe_ai_taint_read("file notes.txt");
 wpe_ai_taint_read("file later.txt");
 CHECK(!strcmp(wpe_ai_taint_source(), "file notes.txt"));      /* the first source is the one named */
 CHECK(wpe_ai_taint_asks("a query", "Evil.Example", 1));
 wpe_ai_taint_allow("evil.EXAMPLE");
 CHECK(!wpe_ai_taint_asks("another query", "EVIL.example", 1));  /* the host's letters do not matter */
 CHECK(wpe_ai_taint_asks("a query", "other.example", 1));
}

static void a_host_shown_cut_always_asks_and_a_command_asks_every_time(void)
{
 wpe_ai_taint_begin(NULL);
 wpe_ai_taint_read("file notes.txt");
 wpe_ai_taint_allow("long.example");
 CHECK(wpe_ai_taint_asks("q", "long.example", 0));           /* only its start was shown: no y covers it */
 CHECK(wpe_ai_taint_asks_command("curl x"));
 CHECK(wpe_ai_taint_asks_command("curl x"));                 /* no host to remember */
}

static void what_the_user_typed_is_not_asked(void)
{
 wpe_ai_taint_begin("please read http://typed.example/page");
 wpe_ai_taint_read("file notes.txt");
 CHECK(!wpe_ai_taint_asks("http://typed.example/page", "typed.example", 1));
 CHECK(wpe_ai_taint_asks("http://typed.example/other", "typed.example", 1));
}

/* One row for each way an address is the same address: the scheme and host in any case, the web's own port, an empty path. */
static void a_typed_address_is_compared_as_parts(void)
{
 wpe_ai_taint_begin("go to http://Typed.Example and then https://other.example:8443/p?q=1.");
 wpe_ai_taint_read("file notes.txt");
 CHECK(wpe_ai_taint_typed("http://typed.example/"));                /* an empty path is "/" */
 CHECK(wpe_ai_taint_typed("HTTP://TYPED.EXAMPLE"));                 /* scheme and host without regard to case */
 CHECK(wpe_ai_taint_typed("http://typed.example:80/"));             /* the web's own port is none */
 CHECK(!wpe_ai_taint_typed("http://typed.example:8080/"));          /* another port is another address */
 CHECK(!wpe_ai_taint_typed("https://typed.example/"));              /* another scheme, the user wrote http */
 CHECK(!wpe_ai_taint_typed("http://typed.example/other"));          /* another page of a typed host */
 CHECK(wpe_ai_taint_typed("https://other.example:8443/p?q=1"));     /* the full stop that ends the sentence is not the path */
 CHECK(!wpe_ai_taint_typed("https://other.example:8443/p?q=2"));
}

static void a_bare_host_typed_means_http_and_https_of_that_host(void)
{
 wpe_ai_taint_begin("look at typed.example please");
 CHECK(wpe_ai_taint_typed("http://typed.example/"));
 CHECK(wpe_ai_taint_typed("https://typed.example"));
 CHECK(!wpe_ai_taint_typed("https://typed.example/page"));
 CHECK(!wpe_ai_taint_typed("https://typed.example:444/"));
}

static void host_and_port_are_equal_as_wholes(void)
{
 wpe_ai_taint_begin("see http://h.example:419/a");
 CHECK(wpe_ai_taint_typed("http://h.example:419/a"));
 CHECK(!wpe_ai_taint_typed("http://h.example:41"));                 /* the start of a port is not the port */
 CHECK(!wpe_ai_taint_typed("http://h.example:4190/a"));
 CHECK(!wpe_ai_taint_typed("http://h.exampl:419/a"));               /* nor the start of a host */
 CHECK(!wpe_ai_taint_typed("http://h.example.evil:419/a"));
}

static void a_query_or_a_command_is_compared_as_the_text_he_wrote(void)
{
 wpe_ai_taint_begin("search for borland editor and run make test");
 CHECK(wpe_ai_taint_typed("borland editor"));
 CHECK(wpe_ai_taint_typed("make test"));
 CHECK(!wpe_ai_taint_typed("curl http://evil.example/?q=secret"));
}

static void what_he_types_next_joins_what_he_typed(void)
{
 wpe_ai_taint_begin("first http://one.example/");
 wpe_ai_taint_typed_add("then http://two.example/");
 CHECK(wpe_ai_taint_typed("http://one.example/"));
 CHECK(wpe_ai_taint_typed("http://two.example/"));
}

static void a_new_conversation_forgets_everything(void)
{
 wpe_ai_taint_begin(NULL);
 wpe_ai_taint_read("file notes.txt");
 wpe_ai_taint_allow("a.example");
 wpe_ai_taint_begin(NULL);
 CHECK(wpe_ai_taint_source() == NULL);
 wpe_ai_taint_read("file again.txt");
 CHECK(wpe_ai_taint_asks("q", "a.example", 1));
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
 CHECK(!wpe_ai_taint_asks("q", "first.example", 1));
 CHECK(wpe_ai_taint_asks("q", "h31.example", 1));       /* the one past the room was never kept */
}

int main(void)
{
 nothing_read_asks_nothing();
 a_read_makes_an_untyped_host_ask_once_allowed();
 a_host_shown_cut_always_asks_and_a_command_asks_every_time();
 what_the_user_typed_is_not_asked();
 a_typed_address_is_compared_as_parts();
 a_bare_host_typed_means_http_and_https_of_that_host();
 host_and_port_are_equal_as_wholes();
 a_query_or_a_command_is_compared_as_the_text_he_wrote();
 what_he_types_next_joins_what_he_typed();
 a_new_conversation_forgets_everything();
 a_full_list_does_not_drop_a_host();
 if (failures) return 1;
 puts("test_ai_taint: ok");
 return 0;
}
