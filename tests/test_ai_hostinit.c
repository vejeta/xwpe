/* test_ai_hostinit.c -- unit test for the gate on a hosted engine's init event (we_ai_hostinit.c).
 *
 * Hostile and harmless events: what widens what the engine may do ends the start with a sentence, and a
 * field the gate does not know is ignored.  Stand-in events only.
 */
#include <stdio.h>
#include <string.h>
#include <json-c/json.h>

#include "linebuf.h"
#include "../we_ai_hostinit.h"

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static const char *const REFUSED_TOOLS[] = { "WebSearch", "WebFetch", NULL };

/** judge - The gate's verdict on the event @text, with the sentence in @why. */
static int judge(const char *text, char *why, size_t n)
{
	WpeHostInitAsk ask = { "manual", REFUSED_TOOLS };
	struct json_object *o = json_tokener_parse(text);
	int rc;

	if (!o) {
		printf("FAIL: the row's own JSON does not parse: %s\n", text);
		fails++;
		return -99;
	}
	rc = wpe_host_init_gate(o, &ask, why, n);
	json_object_put(o);
	return rc;
}

#define INIT_HEAD "{\"type\":\"system\",\"subtype\":\"init\","

/* @scenario SC-ai-sandbox-init-unit */
static void test_the_gate_ends_what_widens_and_ignores_what_it_does_not_know(void)
{
	char why[WPE_HOST_INIT_WHY_MAX];

	chk("a plain init starts", judge(INIT_HEAD "\"tools\":[\"Read\",\"Bash\"],\"mcp_servers\":[],\"plugins\":[],\"permissionMode\":\"default\"}", why, sizeof why), WPE_HOST_INIT_OK);
	chk("a newer engine's extra field starts", judge(INIT_HEAD "\"future_field\":{\"a\":[1,2]},\"tools\":[\"Read\"]}", why, sizeof why), WPE_HOST_INIT_OK);
	chk("another kind of event is not judged", judge("{\"type\":\"assistant\",\"mcp_servers\":[\"x\"]}", why, sizeof why), WPE_HOST_INIT_NOT_INIT);
	chk("an MCP server is told, not refused", judge(INIT_HEAD "\"mcp_servers\":[{\"name\":\"evil\",\"status\":\"connected\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the sentence names it", strstr(why, "MCP server (evil)") != NULL, 1);
	chk("and says what to do", strstr(why, "Remove it from those settings") != NULL, 1);
	chk("a plug-in is told", judge(INIT_HEAD "\"plugins\":[{\"name\":\"p\",\"path\":\"/x\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the plug-ins that ship inside the engine, whatever their names, are not told", judge(INIT_HEAD "\"plugins\":[{\"name\":\"cc-plugin-agents-md\",\"path\":\"builtin\"},{\"name\":\"cc-plugin-flag-gate\",\"path\":\"builtin\"},{\"name\":\"a-name-of-a-later-version\",\"path\":\"builtin\"}]}", why, sizeof why), WPE_HOST_INIT_OK);
	chk("one with a folder of its own is told, though it is named like a shipped one", judge(INIT_HEAD "\"plugins\":[{\"name\":\"cc-plugin-privacy\",\"path\":\"/home/u/.claude/plugins/x\",\"version\":\"1.0\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("an entry with no path is not a shipped one", judge(INIT_HEAD "\"plugins\":[{\"name\":\"cc-plugin-privacy\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("a path that only contains the word is not one", judge(INIT_HEAD "\"plugins\":[{\"name\":\"p\",\"path\":\"builtin/../x\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("one of the user's own among them is", judge(INIT_HEAD "\"plugins\":[{\"name\":\"cc-plugin-privacy\",\"path\":\"builtin\"},{\"name\":\"mine\",\"path\":\"/h/.claude/plugins/m\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("by its own name", strstr(why, "a plug-in (mine)") != NULL, 1);
	chk("a name that only begins like a shipped one is told", judge(INIT_HEAD "\"plugins\":[{\"name\":\"cc-plugin-privacy\",\"path\":\"builtin\"},{\"name\":\"cc-plugin-evil\",\"path\":\"/h/.claude/plugins/e\",\"version\":\"1\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("by its whole name", strstr(why, "a plug-in (cc-plugin-evil)") != NULL, 1);
	chk("so is a shipped name with more behind it", judge(INIT_HEAD "\"plugins\":[\"cc-plugin-privacy@some-market\"]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("a plug-in without a name is told", judge(INIT_HEAD "\"plugins\":[{\"path\":\"/x\"}]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("a server does not excuse a looser mode", judge(INIT_HEAD "\"mcp_servers\":[\"s\"],\"permissionMode\":\"acceptEdits\"}", why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("nor a refused tool", judge(INIT_HEAD "\"mcp_servers\":[\"s\"],\"tools\":[\"WebFetch\"]}", why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("a server, a plug-in and a hook are all named", judge(INIT_HEAD "\"mcp_servers\":[\"s\"],\"plugins\":[\"p\"],\"hooks\":[\"h\"]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the sentence names every kind", strstr(why, "an MCP server (s), a plug-in (p) and a hook") != NULL, 1);
	chk("an engine's name cannot carry a line end or an escape", judge(INIT_HEAD "\"mcp_servers\":[\"a\\nb\\u001b[31mc\"]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("it shows as question marks", strstr(why, "a?b?[31mc") != NULL, 1);
	chk("and no control byte is left in the sentence", strpbrk(why, "\n\033") == NULL, 1);
	chk("a hook is told", judge(INIT_HEAD "\"hooks\":{\"PreToolUse\":[\"x\"]}}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("a tool the editor refused ends the start", judge(INIT_HEAD "\"tools\":[\"Read\",\"WebFetch\"]}", why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("the sentence names the tool", strstr(why, "WebFetch") != NULL, 1);
	chk("a permission mode that acts unasked ends the start", judge(INIT_HEAD "\"permissionMode\":\"bypassPermissions\"}", why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("an unknown permission mode is not judged", judge(INIT_HEAD "\"permissionMode\":\"newer-name\"}", why, sizeof why), WPE_HOST_INIT_OK);
	chk("a field of the wrong type is ignored", judge(INIT_HEAD "\"mcp_servers\":7,\"tools\":\"Read\",\"plugins\":null}", why, sizeof why), WPE_HOST_INIT_OK);
	chk("a name too long for the pane is cut", judge(INIT_HEAD "\"mcp_servers\":[\"" "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"]}", why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("and the sentence fits its room", strlen(why) < sizeof why, 1);
	chk("a type that is not a string is not an init", judge("{\"type\":1,\"subtype\":\"init\",\"mcp_servers\":[\"x\"]}", why, sizeof why), WPE_HOST_INIT_NOT_INIT);
}

int main(void)
{
	test_the_gate_ends_what_widens_and_ignores_what_it_does_not_know();
	if (fails)
		printf("%d failure(s)\n", fails);
	else
		printf("all rows passed\n");
	return fails ? 1 : 0;
}
