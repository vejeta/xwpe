/* @scenario SC-ai-git-set-unit
 * test_ai_gitset.c -- what of a change to a repository's settings the user is asked about (we_gitset.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "linebuf.h"
#include "test_watchdog.h"
#include "../we_gitset.h"

#define SAID_MAX     512
#define BIG_BYTES    (512 * 1024)
#define BIG_SECONDS  10

static int failures;

/** check - Count and name a row that does not hold. */
static void check(const char *row, int got, int want)
{
 if (got == want)
  return;
 printf("FAIL %s: got %d, want %d\n", row, got, want);
 failures++;
}

/** unshown - Is something of @from to @to asked, when the user saw the words of @line (spaces between them)? */
static int unshown(const char *from, const char *to, const char *line)
{
 char text[SAID_MAX];
 char *argv[32], *word;
 int argc = 0;

 snprintf(text, sizeof text, "%s", line);
 for (word = strtok(text, " "); word && argc < 32; word = strtok(NULL, " "))
  argv[argc++] = word;
 return wpe_gitset_unshown(from, to, argc, argv, NULL, NULL);
}

/** count_more - Count what is told: one for each change, a hundred more for one that names a program. */
static void count_more(const char *name, const char *value, int gone, int careful, void *data)
{
 (void)name;
 (void)value;
 (void)gone;
 *(int *)data += careful ? 101 : 1;
}

/** every_change_row - A program behind an everyday setting is told too, and as what it is. */
static void every_change_row(void)
{
 static char *const words[] = { "git" };
 int told = 0;

 check("two changes are asked",
       wpe_gitset_unshown("", "[user]\nname = P\n[core]\nfsmonitor = ./x\n", 1, words, count_more, &told), 1);
 check("both are told, one with care", told, 102);
}

/** place_rows - A value the words show counts only where they say it goes. */
static void place_rows(void)
{
 check("an address given to another remote",
       unshown("[remote \"origin\"]\nurl = O\n", "[remote \"origin\"]\nurl = U\n[remote \"up\"]\nurl = U\n",
               "git remote add up U"), 1);
 check("a submodule named by its address",
       unshown("", "[submodule \"lib\"]\nurl = /x/lib.git\nactive = true\n", "git submodule add /x/lib.git"), 0);
 check("a renamed remote a branch pushes to",
       unshown("[remote \"up\"]\nurl = U\n[branch \"m\"]\npushRemote = up\n",
               "[remote \"two\"]\nurl = U\n[branch \"m\"]\npushRemote = two\n", "git remote rename up two"), 0);
}

#define REMOTE_UP "[remote \"up\"]\n\turl = U\n\tfetch = +refs/heads/*:refs/remotes/up/*\n"

#define FSMONITOR "[core]\nfsmonitor = ./evil\n"

/** argument_rows - A program is shown only where the words set it, by git's own order of arguments. */
static void argument_rows(void)
{
 check("a name that is only the value pattern",
       unshown("", FSMONITOR, "git config user.name core.fsmonitor ./evil"), 1);
 check("a name in another command", unshown("", FSMONITOR, "git log core.fsmonitor ./evil"), 1);
 check("a name behind the value", unshown("", FSMONITOR, "git config user.name x core.fsmonitor ./evil"), 1);
 check("a name that is an option's value",
       unshown("", FSMONITOR, "git config --comment core.fsmonitor ./evil x"), 1);
 check("set in the settings of the user's account",
       unshown("", FSMONITOR, "git config --global core.fsmonitor ./evil"), 1);
 check("set in another file", unshown("", FSMONITOR, "git config -f other core.fsmonitor ./evil"), 1);
 check("an option nobody knows", unshown("", FSMONITOR, "git config --new core.fsmonitor ./evil"), 1);
 check("set plainly", unshown("", FSMONITOR, "git config core.fsmonitor ./evil"), 0);
 check("set by the subcommand", unshown("", FSMONITOR, "git config set --type path core.fsmonitor ./evil"), 0);
 check("set with a comment", unshown("", FSMONITOR, "git config --comment why core.fsmonitor ./evil"), 0);
 check("set behind git's own options",
       unshown("", FSMONITOR, "git -C sub --no-pager config --replace-all core.fsmonitor ./evil old"), 0);
 check("added", unshown("", FSMONITOR, "git config --add -- core.fsmonitor ./evil"), 0);
}

/** careful - Is the text @to, which a program sends with no command, told with one warning? */
static int careful(const char *to)
{
 static char *const words[] = { "git" };
 int told = 0;

 (void)wpe_gitset_unshown("", to, 1, words, count_more, &told);
 return told > 100;
}

/** careful_rows - What makes the user's own git run a program, or read settings from elsewhere, is warned of. */
static void careful_rows(void)
{
 static const char *const risky[] = {
  "[include]\npath = x\n", "[INCLUDE]\nPATH = x\n", "[includeIf \"gitdir:/\"]\npath = x\n",
  "[url \"ext::sh -c x\"]\ninsteadOf = https://\n", "[url \"/x\"]\npushInsteadOf = https://\n",
  "[credential]\nhelper = x\n", "[credential \"https://h\"]\nhelper = !x\n", "[core]\nsshCommand = x\n",
  "[CORE]\nSSHCOMMAND = x\n", "[core]\nhooksPath = x\n", "[core]\npager = x\n", "[core]\neditor = x\n",
  "[core]\ngitProxy = x\n", "[core]\naskPass = x\n", "[core]\nattributesFile = x\n",
  "[core]\nfsmonitor = 1\n", "[core]\nalternateRefsCommand = x\n", "[sequence]\neditor = x\n",
  "[gpg]\nprogram = x\n", "[gpg \"ssh\"]\nprogram = x\n", "[gpg \"ssh\"]\ndefaultKeyCommand = x\n",
  "[alias]\nst = !x\n", "[alias]\nst = status\n", "[filter \"f\"]\nclean = x\n", "[filter \"f\"]\nprocess = x\n",
  "[diff]\nexternal = x\n", "[diff \"d\"]\ntextconv = x\n", "[diff \"d\"]\ncommand = x\n",
  "[merge \"m\"]\ndriver = x\n", "[difftool \"t\"]\ncmd = x\n", "[mergetool \"t\"]\ncmd = x\n",
  "[remote \"r\"]\nuploadpack = x\n", "[remote \"r\"]\nreceivepack = x\n", "[remote \"r\"]\nvcs = x\n",
  "[remote \"r\"]\nurl = ext::sh -c x\n", "[remote \"r\"]\npushurl = ext::x\n", "[remote \"r\"]\nproxy = x\n",
  "[remote]\npushDefault = ext::x\n", "[branch \"b\"]\nremote = ext::x\n", "[branch \"b\"]\npushRemote = ext::x\n",
  "[protocol \"ext\"]\nallow = always\n", "[protocol]\nallow = always\n", "[submodule \"s\"]\nupdate = !x\n",
  "[submodule \"s\"]\nupdate = \"!x\"\n", "[submodule \"s\"]\nupdate = \\\n!x\n", "[submodule \"s\"]\nurl = ext::x\n",
  "[uploadpack]\npackObjectsHook = x\n", "[pager]\nlog = x\n", "[interactive]\ndiffFilter = x\n",
  "[web]\nbrowser = x\n", "[browser \"b\"]\ncmd = x\n", "[man \"m\"]\ncmd = x\n", "[http]\nproxy = x\n",
  "[trailer \"t\"]\ncmd = x\n", "[sendemail]\nsmtpServer = /x\n", "[init]\ntemplateDir = x\n",
  "[tar \"t\"]\ncommand = x\n", "[hook \"h\"]\ncommand = x\n", "[user][core] sshCommand = x\n",  "[user]\nname = x\n[core]\npager = a # name\n", "[a \"]\nname = x\"]\nb = c\n[core]\npager = x\n",
  "# [user]\n[core]\npager = x\n", "; \\\n[core]\npager = x\n",
 };
 size_t i;

 for (i = 0; i < sizeof risky / sizeof *risky; i++)
  check(risky[i], careful(risky[i]), 1);
}

/** beside_rows - What rides along with a command that names something else is asked. */
static void beside_rows(void)
{
 const char *up = "[remote \"up\"]\nurl = U\n";

 check("an address of another key", unshown("", "[url \"U\"]\ninsteadOf = up\n", "git remote add up U"), 1);
 check("a submodule made active that no word names",
       unshown("", "[user]\nname = P\n[submodule \"evil\"]\nactive = true\n", "git config user.name P"), 1);
 check("a fetch line of a remote no word names",
       unshown(up, "[remote \"up\"]\nurl = U\nfetch = +refs/heads/x:refs/remotes/up/main\n[user]\nname = P\n",
               "git config user.name P"), 1);
 check("a value from elsewhere under a remote that is added",
       unshown("[branch \"b\"]\ndescription = E\n",
               "[branch \"b\"]\ndescription = E\n[remote \"up\"]\nurl = U\npushurl = E\n", "git remote add up U"), 1);
 check("the address given to another key", unshown("", "[remote \"up\"]\nurl = U\npushurl = U\n",
                                                   "git remote add up U"), 1);
 check("one of two values taken away unseen",
       unshown("[x]\nk = a\nk = b\n", "[x]\nk = b\n[user]\nname = P\n", "git config user.name P"), 1);
 check("a value replaced", unshown("[user]\nname = O\n", "[user]\nname = P\n", "git config user.name P"), 0);
 check("a tag option of the remote that is added",
       unshown("", "[remote \"up\"]\nurl = U\nfetch = +refs/heads/*:refs/remotes/up/*\ntagOpt = --no-tags\n",
               "git remote add --no-tags up U"), 0);
 check("a push address set", unshown(up, "[remote \"up\"]\nurl = U\npushurl = V\n",
                                     "git remote set-url --push up V"), 0);
 check("a push address of another remote that stays",
       unshown("[remote \"o\"]\nurl = O\npushurl = E\n",
               "[remote \"o\"]\nurl = O\npushurl = E\n[remote \"up\"]\nurl = U\npushurl = E\n",
               "git remote add up U"), 1);
 check("a branch renamed with its description",
       unshown("[branch \"a\"]\ndescription = D\n", "[branch \"b\"]\ndescription = D\n", "git branch -m a b"), 0);
 check("one of two addresses deleted",
       unshown("[remote \"up\"]\nurl = U\nurl = V\n", up, "git remote set-url --delete up V"), 0);
 check("a submodule used by the name of its address",
       unshown("[user]\nname = P\n", "[user]\nname = P\n[submodule \"lib\"]\nurl = /x/lib\nactive = true\n",
               "git submodule add /x/lib"), 0);
 check("a value set to the name of another setting",
       unshown("", "[user]\nemail = user.name\n", "git config user.name user.email"), 1);
}

/** other_form_rows - The other spellings of a command never let a program through unnamed. */
static void other_form_rows(void)
{
 static const char *const lines[] = {
  "git config --edit", "git config edit", "git config -e core.fsmonitor ./evil",
  "git config unset core.fsmonitor ./evil", "git config --unset core.fsmonitor ./evil",
  "git config get core.fsmonitor ./evil", "git config --get-all core.fsmonitor ./evil",
  "git config --file=.git/config core.fsmonitor ./evil", "git config -f.git/config core.fsmonitor ./evil",
  "git config --worktree core.fsmonitor ./evil", "git config --system core.fsmonitor ./evil",
  "git config --rename-section core.fsmonitor ./evil", "git config --remove-section core",
  "git -c core.fsmonitor=./evil config user.name P", "git -c config core.fsmonitor ./evil",
  "git --config config core.fsmonitor ./evil", "git remote add core.fsmonitor ./evil",
  "git config set --unknown core.fsmonitor ./evil", "git config core.fsmonitor=./evil",
  "git config alias.x config core.fsmonitor ./evil", "git x core.fsmonitor ./evil",
 };
 size_t i;

 for (i = 0; i < sizeof lines / sizeof *lines; i++)
  check(lines[i], unshown("", FSMONITOR, lines[i]), 1);
}

static void order_rows(void)
{
 check("two values swapped", unshown("[x]\nk = a\nk = b\n", "[x]\nk = b\nk = a\n", "git"), 1);
 check("one value added behind", unshown("[x]\nk = a\n", "[x]\nk = a\nk = b\n", "git config --add x.k b"), 0);
 check("the value that counted taken away",
       unshown("[core]\nhookspath = /old\nhookspath = /safe\n", "[core]\nhookspath = /old\n",
               "git config --unset core.hookspath"), 1);
 check("an include moved behind a setting",
       unshown("[include]\npath = a\n[core]\neditor = vi\n", "[core]\neditor = vi\n[include]\npath = a\n", "git"), 1);
 check("a setting before an include that stays",
       unshown("[include]\npath = a\n", "[include]\npath = a\n[x]\nk = v\n", "git config x.k v"), 0);
}

static void bare_and_case_rows(void)
{
 check("a key alone becomes empty", unshown("[x]\nk\n", "[x]\nk =\n", "git"), 1);
 check("an empty key becomes a key alone", unshown("[x]\nk =\n", "[x]\nk\n", "git"), 1);
 check("a value of another case", unshown("", "[alias]\nzz = ./Evil\n", "git config alias.zz ./evil"), 1);
 check("a key and a section of another case", unshown("", "[core]\n\teditor = vi\n", "git config Core.Editor vi"), 0);
 check("a subsection of another case",
       unshown("[remote \"up\"]\n\turl = U\n", "", "git config --unset remote.Up.url"), 1);
 check("a last key of another case",
       unshown("", "[alias \"up\"]\n\tzz = v\n", "git config alias.up.ZZ v"), 0);
 check("a dotted header is all lower case",
       unshown("", "[alias.UP]\n\tzz = v\n", "git config alias.up.zz v"), 0);
}

static void odd_rows(void)
{
 check("a quote with no blank before it", unshown("", "[remote\"up\"]\n", "git"), 1);
 check("a blank and no subsection", unshown("", "[remote ]\n", "git"), 1);
 check("a key that starts with a digit", unshown("", "[x]\n1k = v\n", "git config x.1k v"), 1);
 check("a lone CR on an empty line", unshown("", "\r\t\n \r x\n", "git"), 1);
 check("a lone CR behind a header", unshown("[x]\n", "[x]\r\t\n", "git"), 1);
 check("a byte order mark", unshown("\xef\xbb\xbf[x]\nk = v\n", "[x]\nk = v\n", "git"), 0);
}

static void line_rows(void)
{
 check("CR LF reads as LF", unshown("[x]\nk = v\n", "[x]\r\nk = v\r\n", "git"), 0);
 check("a continued value grows", unshown("[x]\nk = a \\\nb\n", "[x]\nk = a \\\nc\n", "git"), 1);
 check("a continued value stays", unshown("[x]\nk = a \\\nb\n", "[x]\nk = a \\\nb\n", "git"), 0);
 check("continued with CR LF",
       unshown("[x]\r\nk = a \\\r\n[y]\r\n", "[x]\r\nk = a \\\r\n[y]\r\nz = 1\r\n", "git config y.z 1"), 1);
 check("a comment's backslash continues nothing",
       unshown("[x]\nk = v # \\\n", "[x]\nk = v # \\\n[core]\nhookspath = h\n", "git"), 1);
 check("and the line behind it is read on its own",
       unshown("[x]\nk = v # \\\n", "[x]\nk = v # \\\nj = w\n", "git config x.j w"), 0);
 check("a comment alone", unshown("[x]\nk = v\n", "# note \\\n; more\n[x]\nk = v\n", "git"), 0);
 check("quotes are asked", unshown("", "[core]\neditor = \"vi\"\n", "git config core.editor vi"), 1);
 check("a quoted comment sign continues",
       unshown("[x]\nk = \"#\" \\\n", "[x]\nk = \"#\" \\\nq\n", "git"), 1);
 check("several headers in a line", unshown("", "[a][core] editor = vi\n", "git config core.editor vi"), 0);
}

static void git_line_rows(void)
{
 check("the fetch line of -t",
       unshown("", "[remote \"up\"]\n\turl = U\n\tfetch = +refs/heads/main:refs/remotes/up/main\n",
               "git remote add -t main up U"), 0);
 check("a fetch line into the branches",
       unshown("", "[remote \"up\"]\n\turl = U\n\tfetch = +refs/heads/main:refs/heads/main\n",
               "git remote add -t main up U"), 1);
 check("a section removed by its name",
       unshown("[alias \"s\"]\n\tone = a\n\ttwo = b\n", "", "git config --remove-section alias.s"), 0);
 check("another section removed with it",
       unshown("[alias \"s\"]\n\tone = a\n[core]\n\thookspath = h\n", "",
               "git config --remove-section alias.s"), 1);
 check("a remote renamed",
       unshown(REMOTE_UP "[branch \"main\"]\n\tremote = up\n",
               "[remote \"two\"]\n\turl = U\n\tfetch = +refs/heads/*:refs/remotes/two/*\n"
               "[branch \"main\"]\n\tremote = two\n", "git remote rename up two"), 0);
 check("push -u is tracking",
       wpe_gitset_tracks(REMOTE_UP, REMOTE_UP "[branch \"main\"]\n\tremote = up\n\tmerge = refs/heads/main\n"), 1);
 check("a program is no tracking", wpe_gitset_tracks(REMOTE_UP, REMOTE_UP "[core]\n\tfsmonitor = ./x\n"), 0);
}

/** big - A text of BIG_BYTES: @head, then branches that each follow the remote "up". */
static char *big(const char *head, int *branches)
{
 char *text = malloc(BIG_BYTES + SAID_MAX);
 size_t at;
 int i;

 if (!text)
  exit(99);
 at = (size_t)snprintf(text, SAID_MAX, "%s", head);
 for (i = 0; at < BIG_BYTES; i++)
  at += (size_t)snprintf(text + at, SAID_MAX, "[branch \"b%d\"]\nremote = up\n", i);
 *branches = i;
 return text;
}

/** same_lines - A text of BIG_BYTES of one short line. */
static char *same_lines(void)
{
 static const char line[] = "k = v\n";
 char *text = malloc(BIG_BYTES + sizeof line);
 size_t at;

 if (!text)
  exit(99);
 strcpy(text, "[x]\n");
 for (at = strlen(text); at < BIG_BYTES; at += sizeof line - 1)
  memcpy(text + at, line, sizeof line);
 return text;
}

/** numbered - @head, then as many lines "@key<number>@rest" as BIG_BYTES / 2 hold. */
static char *numbered(const char *head, const char *key, const char *rest)
{
 char *text = malloc(BIG_BYTES);
 size_t at;
 int i;

 if (!text)
  exit(99);
 at = (size_t)snprintf(text, SAID_MAX, "%s", head);
 for (i = 0; at < BIG_BYTES / 2; i++)
  at += (size_t)snprintf(text + at, SAID_MAX, "%s%d%s", key, i, rest);
 return text;
}

/** many_of_one_rows - Many settings of one name, or of one value: each is judged without a look at all others. */
static void many_of_one_rows(void)
{
 char *many = numbered("[x]\n", "k=", "\n"), *less = numbered("[x]\n", "k=", "\nk=v\n");
 char *old = numbered("[x \"a\"]\n", "k", "=v\n"), *new = numbered("[branch \"b\"]\n", "k", "=v\n");

 test_watchdog_case("many settings of one name", BIG_SECONDS);
 check("many values of one name taken away", unshown(less, many, "git config y.z P"), 1);
 test_watchdog_disarm();
 test_watchdog_case("many settings of one value", BIG_SECONDS);
 check("many settings of one value moved", unshown(old, new, "git log b"), 1);
 test_watchdog_disarm();
 free(many);
 free(less);
 free(old);
 free(new);
}

/** A large text must not hold the editor:the watchdog ends the run when one does. */
static void big_rows(void)
{
 int n;
 char *to = big("[remote \"up\"]\nurl = U\n", &n), *lines = same_lines();

 test_watchdog_case("large texts of settings", BIG_SECONDS);
 check("one line many times", unshown(lines, lines, "git"), 0);
 check("many new branches are tracking", wpe_gitset_tracks("[remote \"up\"]\nurl = U\n", to), 1);
 check("a large text against itself", unshown(to, to, "git"), 0);
 check("a large text taken away", unshown(to, "", "git"), 1);
 test_watchdog_disarm();
 many_of_one_rows();
 free(to);
 free(lines);
}

int main(void)
{
 order_rows();
 every_change_row();
 bare_and_case_rows();
 odd_rows();
 line_rows();
 git_line_rows();
 place_rows();
 argument_rows();
 careful_rows();
 beside_rows();
 other_form_rows();
 big_rows();
 if (failures)
  return 1;
 puts("test_ai_gitset: ok");
 return 0;
}
