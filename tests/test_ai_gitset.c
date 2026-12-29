/* @scenario SC-ai-git-set-unit
 * test_ai_gitset.c -- what of a change to a repository's settings the user is told, and when the words of a
 * command he allowed say all of it (we_gitset.c). */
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
#define CAREFUL_ONE  101              /* what a change that names a program counts */

static int failures;

/** check - Count and name a row that does not hold. */
static void check(const char *row, int got, int want)
{
 if (got == want)
  return;
 printf("FAIL %s: got %d, want %d\n", row, got, want);
 failures++;
}

/** What has been told of a change: how much, and the last of it. */
typedef struct {
 int count;
 char name[SAID_MAX], value[SAID_MAX];
} Told;

/** hear - Count what is told: one for each change, CAREFUL_ONE for one that names a program. */
static void hear(const char *name, const char *value, int gone, int careful, void *data)
{
 Told *t = data;

 (void)gone;
 t->count += careful ? CAREFUL_ONE : 1;
 snprintf(t->name, sizeof t->name, "%s", name);
 snprintf(t->value, sizeof t->value, "%s", value ? value : "");
}

/** told - How much of @from to @to is told, or -1 when it is not judged. */
static int told(const char *from, const char *to)
{
 Told t = { 0, "", "" };

 return wpe_gitset_changes(from, to, hear, &t) != 0 ? -1 : t.count;
}

/** asked - Is there anything to put to the user, or is the text not judged at all? */
static int asked(const char *from, const char *to)
{
 return told(from, to) != 0;
}

/** named - Is the last change told the one of @name? */
static int named(const char *from, const char *to, const char *name)
{
 Told t = { 0, "", "" };

 return wpe_gitset_changes(from, to, hear, &t) == 0 && strcmp(t.name, name) == 0;
}

/** said - Do the words of @line (spaces between them) say all of @from to @to? */
static int said(const char *from, const char *to, const char *line)
{
 char text[SAID_MAX];
 char *argv[32], *word;
 int argc = 0;

 snprintf(text, sizeof text, "%s", line);
 for (word = strtok(text, " "); word && argc < 32; word = strtok(NULL, " "))
  argv[argc++] = word;
 return wpe_gitset_is_said(from, to, argc, argv);
}

/** every_change_row - A program behind an everyday setting is told too, and as what it is. */
static void every_change_row(void)
{
 check("both are told, one with care", told("", "[user]\nname = P\n[core]\nfsmonitor = ./x\n"), 1 + CAREFUL_ONE);
}

#define EVIL_NAME "[user]\nname = ./evil\n"

#define FSMONITOR "[core]\nfsmonitor = ./evil\n"

/** argument_rows - The words say a setting only as `git config [set] [--local] NAME VALUE`. */
static void argument_rows(void)
{
 static const char *const plain[] = {
  "git config user.name ./evil", "git config set user.name ./evil", "git config --local user.name ./evil",
  "git config set --local user.name ./evil",
 };
 static const char *const other[] = {
  "git config core.fsmonitor user.name ./evil", "git log user.name ./evil",
  "git config user.name x user.name ./evil", "git config --comment user.name ./evil x",
  "git config --global user.name ./evil", "git config -f other user.name ./evil",
  "git config --new user.name ./evil", "git config set --type path user.name ./evil",
  "git config --comment why user.name ./evil", "git -C sub --no-pager config --replace-all user.name ./evil old",
  "git config --add -- user.name ./evil", "git config --edit", "git config edit",
  "git config -e user.name ./evil", "git config unset user.name ./evil", "git config --unset user.name ./evil",
  "git config get user.name ./evil", "git config --get-all user.name ./evil",
  "git config --file=.git/config user.name ./evil", "git config -f.git/config user.name ./evil",
  "git config --worktree user.name ./evil", "git config --system user.name ./evil",
  "git config --rename-section user.name ./evil", "git config --remove-section user",
  "git -c user.name=./evil config user.name ./evil", "git -c config user.name ./evil",
  "git --config config user.name ./evil", "git remote add user.name ./evil",
  "git config set --unknown user.name ./evil", "git config user.name=./evil",
  "git config alias.x config user.name ./evil", "git x user.name ./evil",
 };
 size_t i;

 for (i = 0; i < sizeof plain / sizeof *plain; i++)
  check(plain[i], said("", EVIL_NAME, plain[i]), 1);
 for (i = 0; i < sizeof other / sizeof *other; i++)
  check(other[i], said("", EVIL_NAME, other[i]), 0);
 check("a program is never said", said("", FSMONITOR, "git config core.fsmonitor ./evil"), 0);
}

/** careful - Is the text @to told with a warning? */
static int careful(const char *to)
{
 return told("", to) >= CAREFUL_ONE;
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
  "[remote \"r\"]\nurl = foo://x\n", "[remote \"r\"]\npushurl = HTTPS://x\n", "[submodule \"s\"]\nurl = a+b://x\n",
  "[remote]\npushDefault = ext::x\n", "[branch \"b\"]\nremote = ext::x\n", "[branch \"b\"]\npushRemote = ext::x\n",
  "[protocol \"ext\"]\nallow = always\n", "[protocol]\nallow = always\n", "[submodule \"s\"]\nupdate = !x\n",
  "[submodule \"s\"]\nupdate = \"!x\"\n", "[submodule \"s\"]\nupdate = \\\n!x\n", "[submodule \"s\"]\nurl = ext::x\n",
  "[uploadpack]\npackObjectsHook = x\n", "[pager]\nlog = x\n", "[interactive]\ndiffFilter = x\n",
  "[web]\nbrowser = x\n", "[browser \"b\"]\ncmd = x\n", "[man \"m\"]\ncmd = x\n", "[http]\nproxy = x\n",
  "[trailer \"t\"]\ncmd = x\n", "[sendemail]\nsmtpServer = /x\n", "[init]\ntemplateDir = x\n",
  "[tar \"t\"]\ncommand = x\n", "[hook \"h\"]\ncommand = x\n", "[user][core] sshCommand = x\n",  "[user]\nname = x\n[core]\npager = a # name\n", "[a \"]\nname = x\"]\nb = c\n[core]\npager = x\n",
  "# [user]\n[core]\npager = x\n", "; \\\n[core]\npager = x\n",
  "[branch \"b\"]\nmergeOptions = -s x\n", "[pull]\ntwohead = x\n", "[pull]\noctopus = x\n",
  "[extensions]\nworktreeConfig = true\n",
 };
 size_t i;

 for (i = 0; i < sizeof risky / sizeof *risky; i++)
  check(risky[i], careful(risky[i]), 1);
}

/** address_rows - The addresses git reaches by itself bring no warning. */
static void address_rows(void)
{
 static const char *const plain[] = {
  "https://h/x", "http://h/x", "ssh://h/x", "git+ssh://h/x", "ssh+git://h/x", "git://h/x", "file:///x", "ftp://h/x",
  "ftps://h/x", "git@h:x/y", "../up.git", "/x/a://b", "."
 };
 char text[SAID_MAX];
 size_t i;

 for (i = 0; i < sizeof plain / sizeof *plain; i++) {
  snprintf(text, sizeof text, "[remote \"r\"]\nurl = %s\n", plain[i]);
  check(plain[i], told("", text), 1);
 }
}

/** beside_rows - A yes to a command is none for what rides along with the setting it names. */
static void beside_rows(void)
{
 check("a submodule made active that no word names",
       said("", "[user]\nname = P\n[submodule \"evil\"]\nactive = true\n", "git config user.name P"), 0);
 check("a fetch line of a remote no word names",
       said("[remote \"up\"]\nurl = U\n",
            "[remote \"up\"]\nurl = U\nfetch = +refs/heads/x:refs/remotes/up/main\n[user]\nname = P\n",
            "git config user.name P"), 0);
 check("one of two values taken away unseen",
       said("[x]\nk = a\nk = b\n", "[x]\nk = b\n[user]\nname = P\n", "git config user.name P"), 0);
 check("a value replaced", said("[user]\nname = O\n", "[user]\nname = P\n", "git config user.name P"), 1);
 check("a value set to the name of another setting",
       said("", "[user]\nemail = user.name\n", "git config user.name user.email"), 0);
}

/** quoted_rows - A value is told, and said, as git reads it: without its quotes. */
static void quoted_rows(void)
{
 static char *const words[] = { "git", "config", "user.name", "a #b" };
 const char *to = "[user]\nname = \"a #b\"  \n";
 Told t = { 0, "", "" };

 (void)wpe_gitset_changes("", to, hear, &t);
 check("a quoted value as git reads it", strcmp(t.value, "a #b"), 0);
 check("a quoted value the words say", wpe_gitset_is_said("", to, 4, words), 1);
 check("a quoted program is warned of", told("", "[core]\neditor = \"vi\"\n"), CAREFUL_ONE);
}

static void order_rows(void)
{
 check("two values swapped", asked("[x]\nk = a\nk = b\n", "[x]\nk = b\nk = a\n"), 1);
 check("one value added behind is one change", told("[user]\nname = a\n", "[user]\nname = a\nname = b\n"), 1);
 check("the value that counted taken away",
       asked("[core]\nhookspath = /old\nhookspath = /safe\n", "[core]\nhookspath = /old\n"), 1);
 check("an include moved behind a setting",
       asked("[include]\npath = a\n[core]\neditor = vi\n", "[core]\neditor = vi\n[include]\npath = a\n"), 1);
 check("a setting before an include that stays is one change",
       told("[include]\npath = a\n", "[include]\npath = a\n[user]\nname = v\n"), 1);
}

static void bare_and_case_rows(void)
{
 const char *url = "[remote \"up\"]\n\turl = U\n";

 check("a key alone becomes empty", asked("[x]\nk\n", "[x]\nk =\n"), 1);
 check("an empty key becomes a key alone", asked("[x]\nk =\n", "[x]\nk\n"), 1);
 check("a value of another case", said("", "[user]\nname = ./Evil\n", "git config user.name ./evil"), 0);
 check("a key and a section of another case", said("", "[user]\n\tname = vi\n", "git config User.Name vi"), 1);
 check("a subsection of another case", said("", url, "git config remote.Up.url U"), 0);
 check("a last key of another case", said("", url, "git config remote.up.URL U"), 1);
 check("a dotted header is all lower case", said("", "[remote.UP]\n\turl = U\n", "git config remote.up.url U"), 1);
}

static void odd_rows(void)
{
 check("a quote with no blank before it", asked("", "[remote\"up\"]\n"), 1);
 check("a blank and no subsection", asked("", "[remote ]\n"), 1);
 check("a key that starts with a digit", asked("", "[x]\n1k = v\n"), 1);
 check("a lone CR on an empty line", asked("", "\r\t\n \r x\n"), 1);
 check("a lone CR behind a header", asked("[x]\n", "[x]\r\t\n"), 1);
 check("a byte order mark", told("\xef\xbb\xbf[x]\nk = v\n", "[x]\nk = v\n"), 0);
}

static void line_rows(void)
{
 check("CR LF reads as LF", told("[x]\nk = v\n", "[x]\r\nk = v\r\n"), 0);
 check("a continued value grows", asked("[x]\nk = a \\\nb\n", "[x]\nk = a \\\nc\n"), 1);
 check("a continued value stays", told("[x]\nk = a \\\nb\n", "[x]\nk = a \\\nb\n"), 0);
 check("continued with CR LF, the line behind belongs to the section before",
       named("[x]\r\nk = a \\\r\n[y]\r\n", "[x]\r\nk = a \\\r\n[y]\r\nz = 1\r\n", "x.z"), 1);
 check("a comment's backslash continues nothing",
       careful("[x]\nk = v # \\\n[core]\nhookspath = h\n"), 1);
 check("and the line behind it is read on its own",
       named("[x]\nk = v # \\\n", "[x]\nk = v # \\\nj = w\n", "x.j"), 1);
 check("each comment is told, and names no program", told("[x]\nk = v\n", "# note \\\n; more\n[x]\nk = v\n"), 2);
 check("a comment behind a value", told("[x]\nk = v\n", "[x]\nk = v ; why\n"), 1);
 check("a comment taken away", told("[x] # why\r\nk = v\n", "[x]\nk = v\n"), 1);
 check("comments that stay", told("# a\n[x] ; b\nk = v # c\r\n", "# a\r\n[x] ; b\nk = v # c\n"), 0);
 check("a comment is no tracking", wpe_gitset_tracks("", "[branch \"b\"]\nrebase = true # why\n"), 0);
 check("a comment no word names", said("", "[user]\nname = P # why\n", "git config user.name P"), 0);
 check("an empty section and blanks", told("[x]\nk = v\n", "[y]\n\n[x]\n  k = v\n"), 0);
 check("a quoted comment sign continues", asked("[x]\nk = \"#\" \\\n", "[x]\nk = \"#\" \\\nq\n"), 1);
 check("several headers in a line", named("", "[a][core] editor = vi\n", "core.editor"), 1);
}

#define REMOTE_UP "[remote \"up\"]\n\turl = U\n\tfetch = +refs/heads/*:refs/remotes/up/*\n"

/** What is noted of the branch @name beside its tracking, and @more. */
#define NOTED(name, more) "[branch \"" name "\"]\nnote = n\npushRemote = U\n" more

static void tracking_rows(void)
{
 check("push -u is tracking",
       wpe_gitset_tracks(REMOTE_UP, REMOTE_UP "[branch \"main\"]\n\tremote = up\n\tmerge = refs/heads/main\n"), 1);
 check("a program is no tracking", wpe_gitset_tracks(REMOTE_UP, REMOTE_UP "[core]\n\tfsmonitor = ./x\n"), 0);
 check("a deleted branch takes its notes with it", wpe_gitset_tracks(NOTED("old", ""), ""), 1);
 check("a renamed branch keeps its notes", wpe_gitset_tracks(NOTED("old", ""), NOTED("new", "")), 1);
 check("a rename with another push target is no tracking",
       wpe_gitset_tracks(NOTED("old", ""), "[branch \"new\"]\nnote = n\npushRemote = V\n"), 0);
 check("a merge strategy does not move to another branch unasked",
       wpe_gitset_tracks(NOTED("old", "mergeOptions = -s x\n"), NOTED("new", "mergeOptions = -s x\n")), 0);
 check("a note of a branch that stays", wpe_gitset_tracks(NOTED("old", ""), "[branch \"old\"]\nnote = n\n"), 0);
 check("a deleted branch whose note names a program", wpe_gitset_tracks(NOTED("old", "mergeOptions = -s x\n"), ""), 1);
 check("notes that go to a branch with settings of its own",
       wpe_gitset_tracks(NOTED("old", "") "[branch \"main\"]\nrebase = true\n", NOTED("main", "rebase = true\n")), 0);
 check("notes that go to two branches", wpe_gitset_tracks(NOTED("old", ""), NOTED("a", "") NOTED("b", "")), 0);
 check("a deleted branch and a new one that tracks",
       wpe_gitset_tracks(NOTED("old", ""), "[branch \"new\"]\nremote = .\nmerge = refs/heads/m\n"), 1);
 check("a branch of a longer name is another one",
       wpe_gitset_tracks(NOTED("old", "") "[branch \"old.er\"]\nnote = n\n", "[branch \"old.er\"]\nnote = n\n"), 1);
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
 check("many values of one name taken away", asked(less, many), 1);
 test_watchdog_disarm();
 test_watchdog_case("many settings of one value", BIG_SECONDS);
 check("many settings of one value moved", asked(old, new), 1);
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
 check("one line many times", told(lines, lines), 0);
 check("many new branches are tracking", wpe_gitset_tracks("[remote \"up\"]\nurl = U\n", to), 1);
 check("a large text against itself", told(to, to), 0);
 check("a large text taken away", asked(to, ""), 1);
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
 tracking_rows();
 argument_rows();
 careful_rows();
 address_rows();
 beside_rows();
 quoted_rows();
 big_rows();
 if (failures)
  return 1;
 puts("test_ai_gitset: ok");
 return 0;
}
