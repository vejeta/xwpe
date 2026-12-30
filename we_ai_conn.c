/* we_ai_conn.c -- which API key may go to which server (see we_ai_conn.h). */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "we_ai_conn.h"
#include "we_ai_http.h"

/* Room for the host of an address. */
#define AI_CONN_HOST_ROOM 256

/* One AIKeyAddress line. */
typedef struct {
 char *source;
 char *address;
} ai_conn_note;

static ai_conn_note *g_notes;
static int g_nnotes;
static char *g_loaded_endpoint;

/** ai_conn_server - The scheme, host and port of @url; 0, or -1 when it names none. */
static int ai_conn_server(const char *url, char *host, size_t hostsz, int *port, int *https)
{
 return wpe_http_parse_url(url ? url : "", host, hostsz, port, https, NULL, 0) != 0 ? -1 : 0;
}

int wpe_ai_same_server(const char *a, const char *b)
{
 char ha[AI_CONN_HOST_ROOM], hb[AI_CONN_HOST_ROOM];
 int pa = 0, pb = 0, sa = 0, sb = 0;
 if (!a || !*a || !b || !*b)
  return 0;
 if (ai_conn_server(a, ha, sizeof ha, &pa, &sa) != 0 || ai_conn_server(b, hb, sizeof hb, &pb, &sb) != 0)
  return strcmp(a, b) == 0;
 return pa == pb && sa == sb && strcasecmp(ha, hb) == 0;
}

/** ai_conn_is - Is there a value: not NULL and not empty? */
static int ai_conn_is(const char *s)
{
 return s && *s;
}

/** ai_conn_hold - Note the first key that was held back. */
static void ai_conn_hold(WpeAiKeyHeld *held, WpeAiKeyFrom from, const char *for_server, int file_has_address)
{
 if (held->from != WPE_AI_KEY_NONE)
  return;
 held->from = from;
 held->for_server = ai_conn_is(for_server) ? for_server : NULL;
 held->file_has_address = file_has_address;
}

/** ai_conn_maker_or_base - Is @url the maker's own server, or the one the maker's own variable names? */
static int ai_conn_maker_or_base(const WpeAiKeyFacts *f, const char *url)
{
 return wpe_ai_same_server(url, f->claude ? WPE_AI_URL_ANTHROPIC : WPE_AI_URL_OPENAI) ||
        wpe_ai_same_server(url, f->base);
}

/** ai_conn_variable_may - May the key variable go to @url?  A named provider never gets OPENAI_API_KEY. */
static int ai_conn_variable_may(const WpeAiKeyFacts *f, const char *url)
{
 if (f->claude)
  return ai_conn_maker_or_base(f, url);
 if (ai_conn_is(f->name))
  return 0;
 return ai_conn_maker_or_base(f, url) || wpe_ai_same_server(url, f->env_endpoint) ||
        wpe_ai_same_server(url, f->variable_note);
}

/** ai_conn_file_owner - The one address a key file is bound to: its own line, what was noted, or for a
    provider its profile's.  NULL: it has none, and the maker's addresses hold. */
static const char *ai_conn_file_owner(const WpeAiKeyFacts *f)
{
 if (ai_conn_is(f->file_for))
  return f->file_for;
 if (f->claude)
  return NULL;
 if (ai_conn_is(f->name)) {
  if (f->file_note)
   return f->file_note;
  if (f->profile_at)
   return f->profile_at;
  return f->loaded_at ? f->loaded_at : "";
 }
 return ai_conn_is(f->file_note) ? f->file_note : NULL;
}

/** ai_conn_file_may - May the key file's key go to @url?  @owner receives the address it is bound to. */
static int ai_conn_file_may(const WpeAiKeyFacts *f, const char *url, const char **owner)
{
 *owner = ai_conn_file_owner(f);
 if (*owner)
  return wpe_ai_same_server(url, *owner);
 if (f->claude)
  return ai_conn_maker_or_base(f, url);
 return ai_conn_maker_or_base(f, url) || wpe_ai_same_server(url, f->env_endpoint);
}

const char *wpe_ai_key_pick(const WpeAiKeyFacts *f, const char *url, WpeAiKeyHeld *held)
{
 WpeAiKeyHeld spare;
 const char *owner = NULL;

 if (!held)
  held = &spare;
 memset(held, 0, sizeof *held);
 if (ai_conn_is(f->typed) && f->typed_claude == f->claude) {
  if (wpe_ai_same_server(f->typed_for, url))
   return f->typed;
  ai_conn_hold(held, WPE_AI_KEY_TYPED, f->typed_for, 0);
 }
 if (ai_conn_is(f->variable) && (f->claude || !ai_conn_is(f->name))) {
  if (ai_conn_variable_may(f, url))
   return f->variable;
  ai_conn_hold(held, WPE_AI_KEY_VARIABLE, NULL, 0);
 }
 if (ai_conn_is(f->file_key)) {
  if (ai_conn_file_may(f, url, &owner))
   return f->file_key;
  ai_conn_hold(held, WPE_AI_KEY_FILE, owner, ai_conn_is(f->file_for));
 }
 return NULL;
}

/** ai_conn_note_find - The note of @source, or NULL. */
static ai_conn_note *ai_conn_note_find(const char *source)
{
 int i;
 for (i = 0; i < g_nnotes; i++)
  if (strcmp(g_notes[i].source, source) == 0)
   return &g_notes[i];
 return NULL;
}

void wpe_ai_note_set(const char *source, const char *address)
{
 ai_conn_note *n, *more;
 char *copy, *name;

 if (!ai_conn_is(source))
  return;
 copy = strdup(address ? address : "");
 if (!copy)
  return;
 n = ai_conn_note_find(source);
 if (n) {
  free(n->address);
  n->address = copy;
  return;
 }
 name = strdup(source);
 more = name ? realloc(g_notes, (size_t)(g_nnotes + 1) * sizeof *g_notes) : NULL;
 if (!more) {
  free(name);
  free(copy);
  return;
 }
 g_notes = more;
 g_notes[g_nnotes].source = name;
 g_notes[g_nnotes].address = copy;
 g_nnotes++;
}

void wpe_ai_note_forget(const char *source)
{
 ai_conn_note *n = source ? ai_conn_note_find(source) : NULL;

 if (!n)
  return;
 free(n->source);
 free(n->address);
 *n = g_notes[--g_nnotes];
}

const char *wpe_ai_note_get(const char *source)
{
 const ai_conn_note *n = source ? ai_conn_note_find(source) : NULL;
 return n ? n->address : NULL;
}

void wpe_ai_note_read(const char *value)
{
 const char *bar = value ? strchr(value, '|') : NULL;
 char *source;

 if (!bar || bar == value)
  return;
 source = strndup(value, (size_t)(bar - value));
 if (source)
  wpe_ai_note_set(source, bar + 1);
 free(source);
}

const char *wpe_ai_note_at(int i, const char **address)
{
 if (i < 0 || i >= g_nnotes)
  return NULL;
 *address = g_notes[i].address;
 return g_notes[i].source;
}

void wpe_ai_note_forget_all(void)
{
 int i;
 for (i = 0; i < g_nnotes; i++) {
  free(g_notes[i].source);
  free(g_notes[i].address);
 }
 free(g_notes);
 g_notes = NULL;
 g_nnotes = 0;
 free(g_loaded_endpoint);
 g_loaded_endpoint = NULL;
}

void wpe_ai_loaded_endpoint_set(const char *address)
{
 free(g_loaded_endpoint);
 g_loaded_endpoint = ai_conn_is(address) ? strdup(address) : NULL;
}

const char *wpe_ai_loaded_endpoint(void)
{
 return g_loaded_endpoint;
}

int wpe_ai_notes_loaded(int openai, const char *name)
{
 const char *at;

 if (wpe_ai_note_get(WPE_AI_VAR_OPENAI))
  return 0;
 at = openai && !ai_conn_is(name) ? g_loaded_endpoint : NULL;
 wpe_ai_note_set(WPE_AI_VAR_OPENAI, at);
 if (at && !wpe_ai_note_get(WPE_AI_FILE_OPENAI))
  wpe_ai_note_set(WPE_AI_FILE_OPENAI, at);
 return 1;
}

void wpe_ai_note_provider_loaded(const char *source, const char *profile_at, int unclear)
{
 const char *at = profile_at ? profile_at : g_loaded_endpoint;

 if (wpe_ai_note_get(source))
  return;
 if (unclear && profile_at && g_loaded_endpoint && !wpe_ai_same_server(profile_at, g_loaded_endpoint))
  at = NULL;
 wpe_ai_note_set(source, at);
}
