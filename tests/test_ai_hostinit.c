/* test_ai_hostinit.c -- unit test for the gate on a hosted engine's init event (we_ai_hostinit.c).
 *
 * Hostile and harmless events: what widens what the engine may do ends the start with a sentence, and a
 * field the gate does not know is ignored.  Stand-in events only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <locale.h>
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

/** judge_asked - The gate's verdict on the event @text for an engine started as @ask says, the sentences in @why. */
static int judge_asked(const char *text, const WpeHostInitAsk *ask, char *why, size_t n)
{
	struct json_object *o = json_tokener_parse(text);
	int rc;

	if (!o) {
		printf("FAIL: the row's own JSON does not parse: %s\n", text);
		fails++;
		return -99;
	}
	rc = wpe_host_init_gate(o, ask, why, n);
	json_object_put(o);
	return rc;
}

/** judge - judge_asked for the built-in engine at the ask dial with the web off. */
static int judge(const char *text, char *why, size_t n)
{
	const WpeHostInitAsk ask = { .permission_mode = "manual", .refused_tools = REFUSED_TOOLS };

	return judge_asked(text, &ask, why, n);
}

#define INIT_HEAD "{\"type\":\"system\",\"subtype\":\"init\","

static const WpeHostInitAsk OWN_COMMAND = { .permission_mode = "manual", .refused_tools = REFUSED_TOOLS,
                                            .own_command = 1 };

/* @scenario SC-ai-sandbox-init-unit */
static void test_a_command_of_the_users_own_is_told_what_the_built_in_engine_is_ended_for(void)
{
	const char *web = INIT_HEAD "\"tools\":[\"Read\",\"WebSearch\"]}";
	const char *wide = INIT_HEAD "\"permissionMode\":\"acceptEdits\"}";
	char why[WPE_HOST_INIT_WHY_MAX];

	chk("an own command that lists a web tool is told", judge_asked(web, &OWN_COMMAND, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the sentence names the tool", strstr(why, "your command's engine has WebSearch of its own") != NULL, 1);
	chk("an own command in a wide mode is told", judge_asked(wide, &OWN_COMMAND, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the sentence names the mode", strstr(why, "works in the mode acceptEdits") != NULL, 1);
	chk("the built-in engine is still ended for the web tool", judge(web, why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("and for the mode", judge(wide, why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("the other spelling of the mode is read", judge_asked(INIT_HEAD "\"permission_mode\":\"yolo\"}", &OWN_COMMAND, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the sentence names it", strstr(why, "works in the mode yolo") != NULL, 1);
	chk("its other wide mode too", judge_asked(INIT_HEAD "\"permission_mode\":\"auto-edit\"}", &OWN_COMMAND, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("a tool, a mode and a server are all told", judge_asked(INIT_HEAD "\"tools\":[\"WebFetch\"],\"permissionMode\":\"dontAsk\",\"mcp_servers\":[\"s\"]}", &OWN_COMMAND, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("one line each", strstr(why, "has WebFetch of its own") && strstr(why, "\n[agent] your command's engine works in the mode dontAsk")
	    && strstr(why, "\n[agent] the engine started with an MCP server (s)"), 1);
}

/* @scenario SC-ai-sandbox-init-unit */
static void test_both_spellings_of_the_mode_are_judged_and_the_looser_one_counts(void)
{
	char why[WPE_HOST_INIT_WHY_MAX];

	chk("a first spelling that is no text does not hide the second",
	    judge(INIT_HEAD "\"permissionMode\":7,\"permission_mode\":\"yolo\"}", why, sizeof why), WPE_HOST_INIT_REFUSED);
	chk("nor one that asks", judge(INIT_HEAD "\"permissionMode\":\"default\",\"permission_mode\":\"yolo\"}", why, sizeof why),
	    WPE_HOST_INIT_REFUSED);
	chk("the sentence names the looser mode", strstr(why, "(yolo)") != NULL, 1);
	chk("the looser one may stand first",
	    judge(INIT_HEAD "\"permissionMode\":\"acceptEdits\",\"permission_mode\":\"default\"}", why, sizeof why),
	    WPE_HOST_INIT_REFUSED);
	chk("an own command is told of it",
	    judge_asked(INIT_HEAD "\"permissionMode\":\"default\",\"permission_mode\":\"yolo\"}", &OWN_COMMAND, why, sizeof why),
	    WPE_HOST_INIT_NOTE);
	chk("by its name", strstr(why, "works in the mode yolo") != NULL, 1);
}

/** init_in - An init record that says the engine works in @cwd. */
static const char *init_in(const char *cwd)
{
	static char text[512];

	snprintf(text, sizeof text, INIT_HEAD "\"cwd\":\"%s\"}", cwd);
	return text;
}

/* @scenario SC-ai-sandbox-init-unit */
static void test_another_working_folder_is_told(void)
{
	WpeHostInitAsk ask = { .permission_mode = "manual", .cwd = "/usr/share/" };
	char why[WPE_HOST_INIT_WHY_MAX], dir[] = "/var/tmp/xwpe-hostinit-XXXXXX", real[64], link[64];

	chk("another folder is told", judge_asked(init_in("/usr"), &ask, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("the sentence names both", strstr(why, "works in /usr, not in /usr/share: ") != NULL, 1);
	ask.own_command = 1;
	chk("an own command may change its folder", judge_asked(init_in("/usr"), &ask, why, sizeof why), WPE_HOST_INIT_OK);
	ask.own_command = 0;
	chk("a record without a folder is not judged", judge_asked(INIT_HEAD "\"tools\":[]}", &ask, why, sizeof why), WPE_HOST_INIT_OK);
	chk("nor one whose folder is no text", judge_asked(INIT_HEAD "\"cwd\":7}", &ask, why, sizeof why), WPE_HOST_INIT_OK);
	if (!mkdtemp(dir)) {
		chk("the row's own folder", 0, 1);
		return;
	}
	snprintf(real, sizeof real, "%s/real", dir);
	snprintf(link, sizeof link, "%s/link", dir);
	chk("the row's folder and link", mkdir(real, 0700) == 0 && symlink(real, link) == 0, 1);
	ask.cwd = link;
	chk("a link to the same folder is the same folder", judge_asked(init_in(real), &ask, why, sizeof why), WPE_HOST_INIT_OK);
	unlink(link);
	rmdir(real);
	ask.cwd = dir;
	chk("nor one of a folder that is gone", judge_asked(init_in(real), &ask, why, sizeof why), WPE_HOST_INIT_OK);
	rmdir(dir);
}

#define E_AND_ACCENT "e\xcc\x81"      /* one letter of two code points, three bytes */
#define ACCENTED_LETTERS 50           /* more bytes than the sentence shows of a folder */

/* @scenario SC-ai-sandbox-init-unit */
static void test_a_long_folder_is_cut_before_a_whole_letter(void)
{
	const WpeHostInitAsk ask = { .permission_mode = "manual", .cwd = "/usr/share/" };
	char why[WPE_HOST_INIT_WHY_MAX], dir[] = "/var/tmp/xwpe-hostinit-XXXXXX", name[ACCENTED_LETTERS * 3 + 2] = "", real[256];
	int i;

	if (!mkdtemp(dir)) {
		chk("the row's own folder", 0, 1);
		return;
	}
	for (i = 0; i < ACCENTED_LETTERS; i++)
		memcpy(name + 3 * i, E_AND_ACCENT, 3);
	memcpy(name + 3 * i, "z", 2);              /* one byte more: the cut falls between the letter and its accent */
	snprintf(real, sizeof real, "%s/%s", dir, name);
	chk("the row's long folder", mkdir(real, 0700), 0);
	chk("the long folder is told", judge_asked(init_in(real), &ask, why, sizeof why), WPE_HOST_INIT_NOTE);
	chk("its end begins with a whole letter", strstr(why, "works in ..." E_AND_ACCENT) != NULL, 1);
	chk("and is whole", strstr(why, E_AND_ACCENT "z, not in /usr/share: ") != NULL, 1);
	rmdir(real);
	rmdir(dir);
}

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
	if (!setlocale(LC_ALL, "C.UTF-8") && !setlocale(LC_ALL, "en_US.UTF-8"))   /* which code points are accents */
		chk("a UTF-8 locale", 0, 1);
	test_the_gate_ends_what_widens_and_ignores_what_it_does_not_know();
	test_a_command_of_the_users_own_is_told_what_the_built_in_engine_is_ended_for();
	test_another_working_folder_is_told();
	test_a_long_folder_is_cut_before_a_whole_letter();
	test_both_spellings_of_the_mode_are_judged_and_the_looser_one_counts();
	if (fails)
		printf("%d failure(s)\n", fails);
	else
		printf("all rows passed\n");
	return fails ? 1 : 0;
}
