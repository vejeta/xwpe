/* we_ai_hostinit.c -- see we_ai_hostinit.h. */
#include <stdlib.h>
#include <string.h>
#include <json-c/json.h>

#include "we_ai_hostinit.h"
#include "we_fmt.h"
#include "we_utf8.h"

#define INIT_FIRST_PRINTABLE 0x20      /* below it a byte is a control byte */
#define INIT_DEL             0x7f

#define INIT_NAME_SHOWN_MAX 48     /* the bytes of an engine's own name that a sentence quotes */
#define INIT_FOLDER_SHOWN_MAX 120  /* the bytes of a folder's name that a sentence shows, taken from its end */
#define INIT_LINE_MAX 512          /* one sentence */

/* What another working folder of the built-in engine does to the session. */
#define INIT_CWD_VERDICT WPE_HOST_INIT_NOTE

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

/** init_printable - Show each control byte (an escape, a line end) as "?", so a name cannot paint over the line or end it. */
static void init_printable(char *s)
{
	for (; *s; s++)
		if ((unsigned char)*s < INIT_FIRST_PRINTABLE || (unsigned char)*s == INIT_DEL)
			*s = '?';
}

/** init_shown - An engine's own text as the pane may show it: cut at INIT_NAME_SHOWN_MAX bytes without splitting a letter. */
static void init_shown(char *out, size_t n, const char *s)
{
	size_t len;

	if (n == 0)
		return;
	len = (size_t)wpe_fmt_cut_len(s, INIT_NAME_SHOWN_MAX);       /* never inside a letter */
	if (len + 1 > n)
		len = n - 1;
	memcpy(out, s, len);
	out[len] = '\0';
	init_printable(out);
}

/** init_folder_shown - A folder as the pane may show it: a long name keeps its end, which tells folders apart. */
static void init_folder_shown(char *out, size_t n, const char *path)
{
	const unsigned char *s = (const unsigned char *)path;
	int len = (int)strlen(path), cut, from;

	while (len > 1 && path[len - 1] == '/')          /* the editor's folders end in a slash */
		len--;
	cut = len > INIT_FOLDER_SHOWN_MAX ? len - INIT_FOLDER_SHOWN_MAX : 0;
	from = e_utf8_cluster_floor(s, len, cut);
	if (from < cut)                                  /* never inside a letter or before its accent */
		from = e_utf8_cluster_after(s, from, len);
	(void)wpe_fmt_shown(out, n, "%s%.*s", from ? WPE_FMT_CUT_MARK : "", len - from, path + from);
	init_printable(out);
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

/** init_first_name - The name of the first entry of an array field (a string, or an object's "name"), in @out. */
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

/** init_say - The sentence: what the engine started with, and what to do. */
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
static const char *const INIT_WIDE_MODES[] = { "bypassPermissions", "acceptEdits", "dontAsk", "auto",
                                               "auto-edit", "yolo",      /* Qwen's names for two of them */
                                               NULL };

/** init_mode_is_wide - Does this permission mode let the engine act without asking? */
static int init_mode_is_wide(const char *mode)
{
	size_t k;

	for (k = 0; INIT_WIDE_MODES[k]; k++)
		if (strcmp(mode, INIT_WIDE_MODES[k]) == 0)
			return 1;
	return 0;
}

/** init_refused_tool - The first tool of the event's "tools" that the editor disallowed, in @out, or "". */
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

/** init_string - The text of the field @key of @o, or NULL when it is absent or not a string. */
static const char *init_string(struct json_object *o, const char *key)
{
	struct json_object *v = init_get(o, key);

	return v && json_object_is_type(v, json_type_string) ? json_object_get_string(v) : NULL;
}

/** init_mode_is_looser - Does the record name a mode that acts unasked and is not the one the editor passed? */
static int init_mode_is_looser(const char *mode, const WpeHostInitAsk *ask)
{
	return mode && init_mode_is_wide(mode)
	    && !(ask && ask->permission_mode && strcmp(mode, ask->permission_mode) == 0);
}

/* The two spellings of the field that names the permission mode: claude's, and Qwen's. */
static const char *const INIT_MODE_KEYS[] = { "permissionMode", "permission_mode", NULL };

/** init_looser_mode - The mode of the record that is looser than asked, in whichever spelling it stands, or NULL. */
static const char *init_looser_mode(struct json_object *o, const WpeHostInitAsk *ask)
{
	size_t k;

	for (k = 0; INIT_MODE_KEYS[k]; k++)
		if (init_mode_is_looser(init_string(o, INIT_MODE_KEYS[k]), ask))
			return init_string(o, INIT_MODE_KEYS[k]);
	return NULL;
}

/** init_same_folder - Do two names lead to one folder?  1 also when either cannot be resolved: that is not judged. */
static int init_same_folder(const char *a, const char *b)
{
	char *real_a = realpath(a, NULL), *real_b = realpath(b, NULL);
	int same = !real_a || !real_b || strcmp(real_a, real_b) == 0;

	free(real_a);
	free(real_b);
	return same;
}

/**
 * init_other_folder - The sentence for an engine that works in another folder than the one it was started in.
 * Return: 1 with the sentence in @line, 0 when the folders are one or the record names none to judge.
 */
static int init_other_folder(struct json_object *o, const char *asked, char *line, size_t n)
{
	const char *cwd = init_string(o, "cwd");
	char there[INIT_FOLDER_SHOWN_MAX + sizeof WPE_FMT_CUT_MARK], here[INIT_FOLDER_SHOWN_MAX + sizeof WPE_FMT_CUT_MARK];

	if (!asked || !cwd || cwd[0] != '/' || init_same_folder(cwd, asked))
		return 0;
	init_folder_shown(there, sizeof there, cwd);
	init_folder_shown(here, sizeof here, asked);
	(void)wpe_fmt_shown(line, n, "[agent] the engine works in %s, not in %s: a relative path it names is another "
	                    "file here.", there, here);
	return 1;
}

/** init_add_line - Add the sentence @line to @why, on a line of its own. */
static void init_add_line(char *why, size_t n, const char *line)
{
	WpeFmtText t;

	if (!n)
		return;
	wpe_fmt_resume_shown(&t, why, n);
	wpe_fmt_add(&t, "%s%s", why[0] ? "\n" : "", line);
	init_end(&t, why);
}

int wpe_host_init_gate(struct json_object *o, const WpeHostInitAsk *ask, char *why, size_t n)
{
	const char *type = init_string(o, "type"), *sub = init_string(o, "subtype"), *mode;
	char name[INIT_NAME_SHOWN_MAX + 1], line[INIT_LINE_MAX];
	int own = ask && ask->own_command, told = 0;

	if (n)
		why[0] = '\0';
	if (!type || !sub || strcmp(type, "system") != 0 || strcmp(sub, "init") != 0)
		return WPE_HOST_INIT_NOT_INIT;
	/* What the editor refused comes first: a server of the user's own settings does not excuse a looser mode. */
	init_refused_tool(init_get(o, "tools"), ask ? ask->refused_tools : NULL, name, sizeof name);
	if (name[0] && !own) {
		init_say(why, n, "a tool the editor refused", name);
		return WPE_HOST_INIT_REFUSED;
	}
	if (name[0]) {
		(void)WPE_FMT_SHOWN(line, "[agent] your command's engine has %s of its own: the web switch "
		                    "of the editor does not reach it.", name);
		init_add_line(why, n, line);
		told = 1;
	}
	mode = init_looser_mode(o, ask);
	if (mode) {
		init_shown(name, sizeof name, mode);
		if (!own) {
			init_say(why, n, "a looser permission mode", name);
			return WPE_HOST_INIT_REFUSED;
		}
		(void)WPE_FMT_SHOWN(line, "[agent] your command's engine works in the mode %s: it may act "
		                    "without asking here.", name);
		init_add_line(why, n, line);
		told = 1;
	}
	/* A command of the user's own may change its folder; the built-in engine was given one. */
	if (!own && init_other_folder(o, ask ? ask->cwd : NULL, line, sizeof line)) {
		init_add_line(why, n, line);
		if (INIT_CWD_VERDICT == WPE_HOST_INIT_REFUSED)
			return WPE_HOST_INIT_REFUSED;
		told = 1;
	}
	if (init_own_settings(o, line, sizeof line) == WPE_HOST_INIT_NOTE) {
		init_add_line(why, n, line);
		told = 1;
	}
	return told ? WPE_HOST_INIT_NOTE : WPE_HOST_INIT_OK;
}
