/* we_ai_hostinit.c -- see we_ai_hostinit.h. */
#include <stdio.h>
#include <string.h>
#include <json-c/json.h>

#include "we_ai_hostinit.h"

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
	size_t i, len = 0, back;

	if (n == 0)
		return;
	for (i = 0; s[i] && len < INIT_NAME_SHOWN_MAX && len + 1 < n; i++)
		out[len++] = ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] == 0x7f) ? '?' : s[i];
	out[len] = '\0';
	if (s[i] && ((unsigned char)s[i] & 0xC0) == 0x80) {        /* the cut fell inside a letter: drop its start */
		back = len;
		while (back > 0 && ((unsigned char)out[back - 1] & 0xC0) == 0x80)
			back--;
		if (back > 0)
			out[back - 1] = '\0';
	}
}

/** init_first_name -The name of the first entry of an array field (a string, or an object's "name"), in @out. */
static void init_first_name(struct json_object *v, char *out, size_t n)
{
	struct json_object *e, *name;
	const char *s = "";

	out[0] = '\0';
	if (!v || !json_object_is_type(v, json_type_array) || json_object_array_length(v) == 0)
		return;
	e = json_object_array_get_idx(v, 0);
	if (e && json_object_is_type(e, json_type_string))
		s = json_object_get_string(e);
	else if (e && json_object_is_type(e, json_type_object) && json_object_object_get_ex(e, "name", &name)
	         && json_object_is_type(name, json_type_string))
		s = json_object_get_string(name);
	init_shown(out, n, s);
}

/** init_say - The sentence: what the engine started with, and what to do. */
static void init_say(char *why, size_t n, const char *what, const char *name)
{
	if (name[0])
		(void)snprintf(why, n, "[agent] the engine started with %s (%s) that was not asked for, so the session was ended. %s",
		               what, name, INIT_ADVICE);
	else
		(void)snprintf(why, n, "[agent] the engine started with %s that was not asked for, so the session was ended. %s",
		               what, INIT_ADVICE);
}

/** init_note - The sentence for something of the engine's own settings: what it started with, and what that means. */
static void init_note(char *why, size_t n, const char *what, const char *name)
{
	(void)snprintf(why, n, "[agent] the engine started with %s%s%s%s from its own settings: what it runs is outside "
	               "the editor's questions. Remove it from those settings to keep every action in front of you.",
	               what, name[0] ? " (" : "", name, name[0] ? ")" : "");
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
				(void)snprintf(out, n, "%s", refused[k]);
				return;
			}
	}
}

/**
 * init_own_settings - Tell, in one sentence, which of an MCP server, a plug-in and a hook the engine started with.
 * The engine reads the user's own settings, so these are the user's own: told, never refused.
 * Return: WPE_HOST_INIT_NOTE with @why, or WPE_HOST_INIT_OK when there is none.
 */
static int init_own_settings(struct json_object *o, char *why, size_t n)
{
	char what[2 * INIT_NAME_SHOWN_MAX + 96], mname[INIT_NAME_SHOWN_MAX + 8] = "", pname[INIT_NAME_SHOWN_MAX + 8] = "";
	char tmp[INIT_NAME_SHOWN_MAX + 1];
	int mcp = init_count(init_get(o, "mcp_servers")) > 0, plug = init_count(init_get(o, "plugins")) > 0;
	int hook = init_count(init_get(o, "hooks")) > 0;

	if (!mcp && !plug && !hook)
		return WPE_HOST_INIT_OK;
	init_first_name(init_get(o, "mcp_servers"), tmp, sizeof tmp);          /* each name stands behind its own word */
	if (mcp && tmp[0])
		(void)snprintf(mname, sizeof mname, " (%s)", tmp);
	init_first_name(init_get(o, "plugins"), tmp, sizeof tmp);
	if (plug && tmp[0])
		(void)snprintf(pname, sizeof pname, " (%s)", tmp);
	(void)snprintf(what, sizeof what, "%s%s%s%s%s%s%s", mcp ? "an MCP server" : "", mcp ? mname : "",
	               mcp && plug ? ", " : "", plug ? "a plug-in" : "", plug ? pname : "",
	               (mcp || plug) && hook ? " and " : "", hook ? "a hook" : "");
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
