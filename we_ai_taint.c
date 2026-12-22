/* we_ai_taint.c -- text read in a run, and the hosts the user allowed after it.  See we_ai_taint.h. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "we_ai_taint.h"

static char *taint_user_text;                       /* what the user typed this run */
static char *taint_source;                          /* the first thing read, NULL when none */
static char *taint_hosts[WPE_AI_TAINT_HOSTS_MAX];   /* the hosts allowed, letters folded */
static int taint_nhosts;

/** taint_dup_folded - A copy of @s with the host's letters folded (Evil.EXAMPLE is evil.example); NULL out of memory. */
static char *taint_dup_folded(const char *s)
{
 size_t len = strlen(s), i;
 char *copy = malloc(len + 1);

 if (!copy) return NULL;
 for (i = 0; i < len; i++) copy[i] = (char)tolower((unsigned char)s[i]);
 copy[len] = '\0';
 return copy;
}

void wpe_ai_taint_begin(const char *user_text)
{
 int i;

 free(taint_user_text);
 taint_user_text = user_text ? strdup(user_text) : NULL;
 free(taint_source);
 taint_source = NULL;
 for (i = 0; i < taint_nhosts; i++) free(taint_hosts[i]);
 taint_nhosts = 0;
}

void wpe_ai_taint_read(const char *source)
{
 if (taint_source || !source || !*source) return;
 taint_source = strndup(source, strcspn(source, "\n"));
}

const char *wpe_ai_taint_source(void)
{
 return taint_source;
}

/** Did the user type @arg this run?  A request the user wrote out is the user's own decision. */
static int taint_user_typed(const char *arg)
{
 return arg && *arg && taint_user_text && strstr(taint_user_text, arg) != NULL;
}

/** Is @host allowed already? */
static int taint_host_allowed(const char *host)
{
 char *folded = taint_dup_folded(host);
 int i, found = 0;

 if (!folded) return 0;
 for (i = 0; i < taint_nhosts && !found; i++)
  found = strcmp(taint_hosts[i], folded) == 0;
 free(folded);
 return found;
}

int wpe_ai_taint_asks(const char *arg, const char *host)
{
 if (!taint_source) return 0;
 if (taint_user_typed(arg)) return 0;
 return !taint_host_allowed(host);
}

int wpe_ai_taint_asks_command(const char *arg)
{
 return taint_source != NULL && !taint_user_typed(arg);
}

void wpe_ai_taint_allow(const char *host)
{
 char *kept;

 if (taint_nhosts >= WPE_AI_TAINT_HOSTS_MAX || taint_host_allowed(host)) return;
 kept = taint_dup_folded(host);
 if (kept) taint_hosts[taint_nhosts++] = kept;
}
