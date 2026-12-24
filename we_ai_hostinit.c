/* we_ai_hostinit.c -- see we_ai_hostinit.h. */
#include <string.h>
#include <json-c/json.h>

#include "we_ai_hostinit.h"
#include "we_fmt.h"

#define INIT_FIRST_PRINTABLE 0x20      /* below it a byte is a control byte */
#define INIT_DEL             0x7f

#define INIT_NAME_SHOWN_MAX 48     /* the bytes of an engine's own name that a sentence quotes */

static const char *const INIT_ADVICE =
	"Remove it from the engine's own settings, or choose another engine in Options > AI.";

/** init_get - The field @key of @o, or NULL. */
static struct json_object *init_get(struct json_object *o, const char *key)
{
	struct json_object *v;

	return json_object_object_get_ex(o, key, &v) ? v : NULL;
}

/** init_count - How many things a field names: the entries of an array or an object, 1 for a string or a true, else 0. */
static size_t init_count(struct json_object *v)
{
	if (!v)
		return 0;
	if (json_object_is_type(v, json_type_array))
		return json_object_array_length(v);
	if (json_object_is_type(v, json_type_object))
		return (size_t)json_object_object_length(v);
	if (json_object_is_type(v, json_type_string))
		return json_object_get_string_len(v) > 0;
	if (json_object_is_type(v, json_type_boolean))
		return json_object_get_boolean(v) != 0;
	return 0;
}

/**
 * init_shown - An engine's own text as the pane may show it: cut at INIT_NAME_SHOWN_MAX bytes without splitting a
 * letter, control bytes (escapes, line ends) as "?", so a name cannot paint over the line or end it.
 */
static void init_shown(char *out, size_t n, const char *s)
{
	size_t i, len;

	if (n == 0)
		return;
	len = (size_t)wpe_fmt_cut_len(s, INIT_NAME_SHOWN_MAX);       /* never inside a letter */
	if (len + 1 > n)
		len = n - 1;
	for (i = 0; i < len; i++) {
		out[i] = s[i];
		if ((unsigned char)s[i] < INIT_FIRST_PRINTABLE || (unsigned char)s[i] == INIT_DEL)
			out[i] = '?';
	}
	out[len] = '\0';
}

/** init_name_of - The name of one entry of a list, a string or an object's "name"; NULL when it has none. */
static const char *init_name_of(struct json_object *e)
{
	struct json_object *name;

	if (e && json_object_is_type(e, json_type_string))
		return json_object_get_string(e);
	if (e && json_object_is_type(e, json_type_object) && json_object_object_get_ex(e, "name", &name)
	    && json_object_is_type(name, json_type_string))
		return json_object_get_string(name);
	return NULL;
}

/** init_first_name -The name of the first entry of an array field (a string, or an object's "name"), in @out. */
static void init_first_name(struct json_object *v, char *out, size_t n)
{
	const char *s;

	out[0] = '\0';
	if (!v || !json_object_is_type(v, json_type_array) || json_object_array_length(v) == 0)
		return;
	s = init_name_of(json_object_array_get_idx(v, 0));
	init_shown(out, n, s ? s : "");
}

/** init_end - Close a sentence builder; a sentence that could not be made is empty. */
static void init_end(WpeFmtText *t, char *text)
{
	if (wpe_fmt_end(t, NULL) == WPE_FMT_FAILED)
		text[0] = '\0';
}

/** init_say -The sentence: what the engine started with, and what to do. */
static void init_say(char *why, size_t n, const char *what, const char *name)
{
	WpeFmtText t;

	wpe_fmt_begin_shown(&t, why, n);
	wpe_fmt_add(&t, "[agent] the engine started with %s", what);
	if (name[0])
		wpe_fmt_add(&t, " (%s)", name);
	wpe_fmt_add(&t, " that was not asked for, so the session was ended. %s", INIT_ADVICE);
	init_end(&t, why);
}

/** init_note - The sentence for something of the engine's own settings: what it started with, and what that means. */
static void init_note(char *why, size_t n, const char *what, const char *name)
{
	WpeFmtText t;

	wpe_fmt_begin_shown(&t, why, n);
	wpe_fmt_add(&t, "[agent] the engine started with %s", what);
	if (name[0])
		wpe_fmt_add(&t, " (%s)", name);
	wpe_fmt_add(&t, " from its own settings: what it runs is outside the editor's questions. "
	            "Remove it from those settings to keep every action in front of you.");
	init_end(&t, why);
}

/* The permission modes that let the engine act without asking the editor.  A mode the gate does not know is
   not judged, so a newer engine's own name for "ask" still starts. */
static const char *const INIT_WIDE_MODES[] = { "bypassPermissions", "acceptEdits", "dontAsk", "auto", NULL };

/** init_mode_is_wide - Does this permission mode let the engine act without asking? */
static int init_mode_is_wide(const char *mode)
{
	size_t k;

	for (k = 0; INIT_WIDE_MODES[k]; k++)
		if (strcmp(mode, INIT_WIDE_MODES[k]) == 0)
			return 1;
	return 0;
}

/** init_refused_tool -The first tool of the event's "tools" that the editor disallowed, in @out, or "". */
static void init_refused_tool(struct json_object *tools, const char *const *refused, char *out, size_t n)
{
	size_t i, k;
	struct json_object *e;

	out[0] = '\0';
	if (!tools || !refused || !json_object_is_type(tools, json_type_array))
		return;
	for (i = 0; i < json_object_array_length(tools); i++) {
		e = json_object_array_get_idx(tools, i);
		if (!e || !json_object_is_type(e, json_type_string))
			continue;
		for (k = 0; refused[k]; k++)
			if (strcmp(json_object_get_string(e), refused[k]) == 0) {
				(void)wpe_fmt_shown(out, n, "%s", refused[k]);
				return;
			}
	}
}

/* What the engine itself says of a plug-in that ships inside it: its path is exactly this word, with no folder
   and no version (measured with claude 2.1.358: all seven it lists at every start).  A plug-in of the user's own
   has a folder under the engine's plug-in directory and a version, whatever it is named, so the name is never
   what decides: a later version of the engine that ships more is not told about, and a user's plug-in that calls
   itself like a shipped one is. */
#define INIT_SHIPPED_PATH "builtin"

/** init_plugin_ships - Does the entry say, by its path, that the plug-in ships inside the engine?  No for an entry with no path. */
static int init_plugin_ships(struct json_object *entry)
{
	struct json_object *path = entry && json_object_is_type(entry, json_type_object) ? init_get(entry, "path") : NULL;

	return path && json_object_is_type(path, json_type_string)
	    && strcmp(json_object_get_string(path), INIT_SHIPPED_PATH) == 0;
}

/**
 * init_users_plugins - The plug-ins of the event that did not ship inside the engine, as a list of their own.
 * @plugins: the event's field.  Return: a new list for the caller to put; an entry without a name is kept, and a
 * field that is no list comes back as it is.  NULL when there is none.
 */
static struct json_object *init_users_plugins(struct json_object *plugins)
{
	struct json_object *mine, *e;
	size_t i;

	if (!plugins || !json_object_is_type(plugins, json_type_array))
		return plugins ? json_object_get(plugins) : NULL;
	mine = json_object_new_array();
	for (i = 0; mine && i < json_object_array_length(plugins); i++) {
		e = json_object_array_get_idx(plugins, i);
		if (!init_plugin_ships(e))
			json_object_array_add(mine, json_object_get(e));
	}
	return mine;
}

/**
 * init_own_settings - Tell, in one sentence, which of an MCP server, a plug-in and a hook the engine started with.
 * The engine reads the user's own settings, so these are the user's own: told, never refused.
 * Return: WPE_HOST_INIT_NOTE with @why, or WPE_HOST_INIT_OK when there is none.
 */
static int init_own_settings(struct json_object *o, char *why, size_t n)
{
	char what[2 * INIT_NAME_SHOWN_MAX + 96], tmp[INIT_NAME_SHOWN_MAX + 1];
	WpeFmtText t;
	struct json_object *plugins = init_users_plugins(init_get(o, "plugins"));
	int mcp = init_count(init_get(o, "mcp_servers")) > 0, plug = init_count(plugins) > 0;
	int hook = init_count(init_get(o, "hooks")) > 0;

	if (!mcp && !plug && !hook) {
		json_object_put(plugins);
		return WPE_HOST_INIT_OK;
	}
	wpe_fmt_begin_shown(&t, what, sizeof what);
	if (mcp) {                                       /* each name stands behind its own word */
		init_first_name(init_get(o, "mcp_servers"), tmp, sizeof tmp);
		wpe_fmt_add(&t, "an MCP server");
		if (tmp[0])
			wpe_fmt_add(&t, " (%s)", tmp);
	}
	if (mcp && plug)
		wpe_fmt_add(&t, ", ");
	if (plug) {
		init_first_name(plugins, tmp, sizeof tmp);
		wpe_fmt_add(&t, "a plug-in");
		if (tmp[0])
			wpe_fmt_add(&t, " (%s)", tmp);
	}
	if ((mcp || plug) && hook)
		wpe_fmt_add(&t, " and ");
	if (hook)
		wpe_fmt_add(&t, "a hook");
	init_end(&t, what);
	json_object_put(plugins);
	init_note(why, n, what, "");
	return WPE_HOST_INIT_NOTE;
}

int wpe_host_init_gate(struct json_object *o, const WpeHostInitAsk *ask, char *why, size_t n)
{
	struct json_object *type = init_get(o, "type"), *sub = init_get(o, "subtype"), *mode;
	char name[INIT_NAME_SHOWN_MAX + 1];

	if (n)
		why[0] = '\0';
	if (!type || !sub || !json_object_is_type(type, json_type_string) || !json_object_is_type(sub, json_type_string)
	    || strcmp(json_object_get_string(type), "system") != 0 || strcmp(json_object_get_string(sub), "init") != 0)
		return WPE_HOST_INIT_NOT_INIT;
	/* What the editor refused comes first: a server of the user's own settings does not excuse a looser mode. */
	init_refused_tool(init_get(o, "tools"), ask ? ask->refused_tools : NULL, name, sizeof name);
	if (name[0]) {
		init_say(why, n, "a tool the editor refused", name);
		return WPE_HOST_INIT_REFUSED;
	}
	mode = init_get(o, "permissionMode");
	if (mode && json_object_is_type(mode, json_type_string) && init_mode_is_wide(json_object_get_string(mode))
	    && !(ask && ask->permission_mode && strcmp(json_object_get_string(mode), ask->permission_mode) == 0)) {
		init_shown(name, sizeof name, json_object_get_string(mode));
		init_say(why, n, "a looser permission mode", name);
		return WPE_HOST_INIT_REFUSED;
	}
	return init_own_settings(o, why, n);
}
