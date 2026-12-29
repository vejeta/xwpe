/* Unit test: which API key may go to which server (we_ai_conn.c).  No editor, no network. */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>
#include "we_ai_conn.h"

#define OPENAI  "https://api.openai.com/v1"
#define ANTHRO  "https://api.anthropic.com"
#define MINE    "http://127.0.0.1:8080/v1"
#define OTHER   "http://127.0.0.1:9090/v1"

char *e_ai_cafile;      /* what the HTTP owner reads of the settings */

static int fail;
static void check(int cond, const char *msg)
{
 if (!cond) { printf("FAIL: %s\n", msg); fail = 1; }
 else printf("ok: %s\n", msg);
}

/* One row: the facts, where the request goes, and the key that may go there (NULL: none). */
typedef struct {
 const char *what;
 WpeAiKeyFacts f;
 const char *url;
 const char *key;
} row;

#define VAR .variable = "var"
#define FILEKEY .file_key = "file"
#define TYPED(at) .typed = "typed", .typed_for = at

static const row rows[] = {
 /* typed */
 {"a typed key goes to the server it was typed for", {TYPED(MINE)}, MINE "/models", "typed"},
 {"a typed key goes to no other port", {TYPED(MINE)}, OTHER, NULL},
 /* one server in other spellings, and others that look like it */
 {"the case of the host, its own port and a slash do not matter", {VAR}, "https://API.OpenAI.com:443/", "var"},
 {"another port of the maker's host is another server", {VAR}, "https://api.openai.com:8443/v1", NULL},
 {"a host before an @ is not the server", {VAR}, "https://api.openai.com@evil.example/v1", NULL},
 {"nor is one with the port before the @", {VAR}, "https://api.openai.com:443@evil.example/v1", NULL},
 {"nor a longer name that begins with it", {VAR}, "https://api.openai.com.evil.example/v1", NULL},
 {"an address nobody can read gets no key of the maker", {VAR}, "api.openai.com", NULL},
 {"nor does an empty one", {VAR, .variable_note = "", .env_endpoint = "", .base = ""}, "", NULL},
 {"a typed key nobody noted an address for goes nowhere", {TYPED(NULL)}, MINE, NULL},
 {"a typed key comes before the variable", {TYPED(OPENAI), VAR}, OPENAI, "typed"},
 {"a key typed elsewhere leaves the variable its own server", {TYPED(MINE), VAR}, OPENAI, "var"},
 {"a key typed for OpenAI is not a Claude key", {.claude = 1, TYPED(ANTHRO)}, ANTHRO, NULL},
 /* OPENAI_API_KEY */
 {"OPENAI_API_KEY goes to api.openai.com", {VAR}, OPENAI, "var"},
 {"OPENAI_API_KEY does not go there in clear under another scheme", {VAR}, "http://api.openai.com/v1", NULL},
 {"OPENAI_API_KEY does not follow the settings elsewhere", {VAR}, MINE, NULL},
 {"OPENAI_API_KEY goes where OPENAI_BASE_URL says", {VAR, .base = MINE}, MINE, "var"},
 {"OPENAI_API_KEY goes where XWPE_AI_ENDPOINT says", {VAR, .env_endpoint = MINE}, MINE, "var"},
 {"OPENAI_API_KEY goes to the address Ok noted", {VAR, .variable_note = MINE}, MINE, "var"},
 {"the noted address is that server only", {VAR, .variable_note = MINE}, OTHER, NULL},
 {"an empty note is nobody", {VAR, .variable_note = ""}, MINE, NULL},
 {"a named provider never gets OPENAI_API_KEY", {VAR, .name = "groq", .profile_at = OPENAI}, OPENAI, NULL},
 /* the unnamed key file */
 {"a key file goes to the address it names", {FILEKEY, .file_for = MINE}, MINE, "file"},
 {"a key file with an address goes to no other, api.openai.com included",
  {FILEKEY, .file_for = MINE, .base = OPENAI}, OPENAI, NULL},
 {"a key file without one goes to its noted address", {FILEKEY, .file_note = MINE}, MINE, "file"},
 {"and then not to api.openai.com", {FILEKEY, .file_note = MINE}, OPENAI, NULL},
 {"a key file nobody has an address for goes to api.openai.com", {FILEKEY}, OPENAI, "file"},
 {"or where OPENAI_BASE_URL says", {FILEKEY, .base = MINE}, MINE, "file"},
 {"or where XWPE_AI_ENDPOINT says", {FILEKEY, .env_endpoint = MINE}, MINE, "file"},
 {"and not to what only the variable was confirmed for", {FILEKEY, .variable_note = MINE}, MINE, NULL},
 {"the variable comes before the file", {VAR, FILEKEY}, OPENAI, "var"},
 {"a file goes where the variable may not", {VAR, FILEKEY, .file_for = MINE}, MINE, "file"},
 /* a named provider's file */
 {"a provider's file goes to its own line", {.name = "a", FILEKEY, .file_for = MINE, .profile_at = OTHER},
  MINE, "file"},
 {"else to its note", {.name = "a", FILEKEY, .file_note = MINE, .profile_at = OTHER}, OTHER, NULL},
 {"else to its profile", {.name = "a", FILEKEY, .profile_at = MINE}, MINE, "file"},
 {"and never elsewhere", {.name = "a", FILEKEY, .profile_at = MINE, .base = OTHER, .env_endpoint = OTHER},
  OTHER, NULL},
 {"without a profile to the loaded address", {.name = "a", FILEKEY, .loaded_at = MINE}, MINE, "file"},
 {"with nothing known to nobody", {.name = "a", FILEKEY}, OPENAI, NULL},
 /* Claude */
 {"ANTHROPIC_API_KEY goes to api.anthropic.com", {.claude = 1, VAR}, ANTHRO, "var"},
 {"or where ANTHROPIC_BASE_URL says", {.claude = 1, VAR, .base = MINE}, MINE, "var"},
 {"and not to another provider's address", {.claude = 1, VAR}, OPENAI, NULL},
 {"not by XWPE_AI_ENDPOINT", {.claude = 1, VAR, .env_endpoint = MINE}, MINE, NULL},
 {"not by what OPENAI_API_KEY was confirmed for", {.claude = 1, VAR, .variable_note = MINE}, MINE, NULL},
 {"a Claude key file without an address does as the variable", {.claude = 1, FILEKEY}, ANTHRO, "file"},
 {"and not the loaded address", {.claude = 1, FILEKEY, .loaded_at = MINE}, MINE, NULL},
 {"a Claude key file with an address goes there", {.claude = 1, FILEKEY, .file_for = MINE}, MINE, "file"},
};

/** check_rows - Every row of the table picks the key it says. */
static void check_rows(void)
{
 size_t i;

 for (i = 0; i < sizeof rows / sizeof *rows; i++) {
  const char *got = wpe_ai_key_pick(&rows[i].f, rows[i].url, NULL);
  check(rows[i].key ? got && strcmp(got, rows[i].key) == 0 : !got, rows[i].what);
 }
}

/** noted - Is @source noted for exactly @address? */
static int noted(const char *source, const char *address)
{
 const char *got = wpe_ai_note_get(source);
 return got && strcmp(got, address) == 0;
}

/** check_old_settings - An older xwpe's settings keep the variable and the unnamed file where they were used. */
static void check_old_settings(void)
{
 wpe_ai_note_forget_all();
 wpe_ai_loaded_endpoint_set(MINE);
 check(wpe_ai_notes_loaded(1, NULL) == 1, "settings without the line are an older xwpe's");
 check(noted(WPE_AI_VAR_OPENAI, MINE), "the variable keeps the loaded address");
 check(noted(WPE_AI_FILE_OPENAI, MINE), "and so does the unnamed key file");
 check(wpe_ai_notes_loaded(1, NULL) == 0, "once noted, they are not old");
 wpe_ai_note_forget_all();
 wpe_ai_loaded_endpoint_set(MINE);
 wpe_ai_notes_loaded(1, "groq");
 check(noted(WPE_AI_VAR_OPENAI, ""), "with a provider name the variable is nobody's");
 wpe_ai_note_provider_loaded("openai-api-key-groq", OTHER, 1);
 check(noted("openai-api-key-groq", ""), "a provider moved away from its profile has a key for nobody");
 wpe_ai_note_provider_loaded("openai-api-key-a", OTHER, 0);
 check(noted("openai-api-key-a", OTHER), "another provider's key keeps its profile's address");
 wpe_ai_note_forget_all();
 wpe_ai_note_read(WPE_AI_VAR_OPENAI "|" OTHER);
 wpe_ai_loaded_endpoint_set(MINE);
 check(wpe_ai_notes_loaded(1, NULL) == 0 && noted(WPE_AI_VAR_OPENAI, OTHER), "a written line stands");
 wpe_ai_note_forget_all();
}

int main(void)
{
 check_rows();
 check_old_settings();
 return fail;
}
