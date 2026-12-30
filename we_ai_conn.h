/* we_ai_conn.h -- which API key may go to which server.
 *
 * A key is sent to the server it was typed for and no other.  This module holds the rule, the addresses
 * noted for the keys that do not carry their own (the "AIKeyAddress" lines of xwperc) and nothing that
 * reads a file or the environment: the caller gathers the facts, so the rule can be tested on its own.
 */
#ifndef WE_AI_CONN_H
#define WE_AI_CONN_H

/* The key variables, as the sources of an AIKeyAddress line and in the words shown to the user. */
#define WPE_AI_VAR_OPENAI    "OPENAI_API_KEY"
#define WPE_AI_VAR_ANTHROPIC "ANTHROPIC_API_KEY"
/* The key files in the configuration folder; a provider's is the first one with "-<name>". */
#define WPE_AI_FILE_OPENAI    "openai-api-key"
#define WPE_AI_FILE_ANTHROPIC "anthropic-api-key"
/* Where a key of each kind goes when nothing else is said of it. */
#define WPE_AI_URL_OPENAI    "https://api.openai.com"
#define WPE_AI_URL_ANTHROPIC "https://api.anthropic.com"

/* Where a key came from. */
typedef enum {
 WPE_AI_KEY_NONE = 0,
 WPE_AI_KEY_TYPED,          /* typed in Options > AI this session */
 WPE_AI_KEY_VARIABLE,       /* OPENAI_API_KEY or ANTHROPIC_API_KEY, or the file it names */
 WPE_AI_KEY_FILE            /* a key file of the configuration folder */
} WpeAiKeyFrom;

/* What is known of the keys there are.  Every string may be NULL: there is none. */
typedef struct {
 int claude;                /* 1: the request is for the Claude API */
 const char *name;          /* the active provider, NULL or "" for none (never set for Claude) */
 const char *typed;         /* the key typed this session */
 const char *typed_for;     /* the address it was typed for; NULL: nobody */
 int typed_claude;          /* it was typed for the Claude API */
 const char *variable;      /* the key the variable gives */
 const char *variable_note; /* the address Ok noted for OPENAI_API_KEY; "" nobody */
 const char *file_key;      /* the key file's first line */
 const char *file_for;      /* the address the key file itself names */
 const char *file_note;     /* the AIKeyAddress line of the file; "" nobody */
 const char *profile_at;    /* the address of the profile of @name */
 const char *loaded_at;     /* AIEndpoint as the settings were loaded */
 const char *base;          /* OPENAI_BASE_URL, or ANTHROPIC_BASE_URL for Claude */
 const char *env_endpoint;  /* XWPE_AI_ENDPOINT */
} WpeAiKeyFacts;

/* The first key that was there and not allowed to go. */
typedef struct {
 WpeAiKeyFrom from;         /* WPE_AI_KEY_NONE: none was held back */
 const char *for_server;    /* the address it belongs to, NULL when it is nobody's or the default */
 int file_has_address;      /* a held key file names its own address */
} WpeAiKeyHeld;

/** wpe_ai_same_server - Do two addresses name one server: the same scheme, host and port?  An empty
    address names none. */
int wpe_ai_same_server(const char *a, const char *b);

/**
 * wpe_ai_key_pick - The key that may go to the server of @url.
 * @f: the keys there are; @url: where the request goes; @held: receives the first key held back, or NULL.
 *
 * What the user gets: a key reaches the server it was typed for or the one they confirmed, and no other.
 * Return: one of the facts' keys, or NULL when none may go there.
 */
const char *wpe_ai_key_pick(const WpeAiKeyFacts *f, const char *url, WpeAiKeyHeld *held);

/** wpe_ai_note_set - Note @address ("" for nobody) as the one @source (a variable or key file) goes to. */
void wpe_ai_note_set(const char *source, const char *address);

/** wpe_ai_note_forget - Nothing is noted for @source again. */
void wpe_ai_note_forget(const char *source);

/** wpe_ai_note_get - The address noted for @source, "" for nobody, or NULL when nothing was noted. */
const char *wpe_ai_note_get(const char *source);

/** wpe_ai_note_read - Take one "source|address" value of an AIKeyAddress line. */
void wpe_ai_note_read(const char *value);

/** wpe_ai_note_at - The @i-th note; returns its source and sets @address, or NULL past the last. */
const char *wpe_ai_note_at(int i, const char **address);

/** wpe_ai_note_forget_all - Drop every note and the loaded address. */
void wpe_ai_note_forget_all(void);

/** wpe_ai_loaded_endpoint_set - Keep the AIEndpoint the user's settings file has. */
void wpe_ai_loaded_endpoint_set(const char *address);

/** wpe_ai_loaded_endpoint - The AIEndpoint the settings were loaded with, or NULL when they had none. */
const char *wpe_ai_loaded_endpoint(void);

/**
 * wpe_ai_notes_loaded - Give the keys an older xwpe left the address they were used with.
 * @openai: the loaded backend is the OpenAI-compatible one; @name: the active provider or NULL.
 *
 * What the user gets: an upgrade keeps a working setup.  Settings with no line for OPENAI_API_KEY are an
 * older xwpe's: the variable, and the unnamed key file, keep going to the loaded address when that is an
 * OpenAI-compatible server with no provider name, and to nobody else's.
 * Return: 1 when the settings were an older xwpe's.
 */
int wpe_ai_notes_loaded(int openai, const char *name);

/**
 * wpe_ai_note_provider_loaded - Note where the key file of provider @name went when the settings were loaded.
 * @source: its file name; @profile_at: the profile's address or NULL; @unclear: the settings are an older
 * xwpe's and @name is the active one, so an address that is not the profile's makes the key nobody's.
 */
void wpe_ai_note_provider_loaded(const char *source, const char *profile_at, int unclear);

#endif /* WE_AI_CONN_H */
