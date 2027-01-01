/* we_contain.c -- how the assistant's children are held.  See we_contain.h.
 *
 * The one place that decides what an assistant child is given: its
 * environment, the program it runs, its limits.  Everything here runs in the
 * editor's process before the fork, so it may allocate; the child only reads
 * the result (we_child.c).
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <ftw.h>
#include <poll.h>
#include <sys/file.h>                   /* flock: the lock of the session's layer */
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>

#include "we_ai_egress.h"
#include "we_fdloop.h"
#include "we_fileop.h"
#include "we_fmt.h"
#include "we_shown.h"
#include "we_gitfacts.h"
#include "we_gitscan.h"
#include "we_gitwatch.h"
#include "we_gitfront.h"
#include "we_gitdoor.h"
#include "we_journal.h"
#include "we_ai_gone.h"
#include "we_path.h"
#include "we_pin.h"
#include "we_places.h"
#include "we_read.h"
#include "we_write.h"
#include "we_platform.h"
#include "we_seen.h"
#include "we_startplan.h"
#include "we_procid.h"
#include "we_testseam.h"
#include "we_treedrop.h"
#include "we_contain.h"
#include "we_homehold.h"
#include "we_contain_lock.h"
#include "we_contain_proto.h"

extern char **environ;

static const char *contain_workspace_of(const WpeChildSpec *spec, char *buf, size_t n);
static int contain_components(const char *path);
static const char *contain_view_check(WpeContainView *v, const WpeContainProfile *p, int *memory);
static int contain_view_cover(WpeContainView *v, const WpeContainProfile *p);
static int contain_view_verify(WpeContainView *v, const WpeContainProfile *p);
static int contain_lane_masks(WpeContainView *v);
static int contain_name_lay_link(WpeContainView *v, const char *spot, const char *target);
static int contain_link_lay(WpeContainView *v, const char *name, const char *real);
static void contain_host_refuse(WpeContainView *v, const char *real, const char *why, const char *key);
static int contain_view_hides(const WpeContainView *v, const char *spot);
static int contain_check_once(const WpeContainView *v);
static int contain_check_place_names(const WpeContainView *v);
static void contain_roots_gate(WpeContainView *v);
static void contain_home_real(char *out, size_t n);
static int contain_check_hidden(WpeContainView *v, const WpeContainProfile *p);
static int contain_check_reach(const WpeContainView *v);
static int contain_check_reach_covered(const WpeContainView *v);
static const char *contain_place_why_not(const WpeContainView *v, const char *place, int shown);
static void contain_report_text(const WpeContainReport *rep, char *buf, size_t n);
static const char *contain_name_why_place(const WpeContainView *v, const char *real);
static int contain_runtime_touches(const char *real);
static int contain_view_show_file(WpeContainView *v, const char *path);
static int contain_dns_file_holds(const char *path, const char *text);
static size_t contain_argv_count(char *const *argv);
static int contain_git_note_place(const char *path, char *folder, size_t n, char *file, size_t fn,
                                  const char *top, const char *sub);
static void contain_say_reach(WpeContainView *v, const char *real, const char *why, const char *key);
static int contain_cover_reach(WpeContainView *v);
static int contain_credential_listed_note(WpeContainView *v, const char *real);
static void contain_reach_free(WpeContainView *v);
static int contain_masked(const WpeContainView *v, const char *path);
static int contain_host_write_list(WpeContainList *out);
static void contain_list_drop(WpeContainList *l, const char *path);
static int contain_watch_host(WpeGitWatch *watch);
/* The resolver file the system's name servers are read from (contain_dns_system judges it, contain_dns_is_system names it). */
#define CONTAIN_RESOLV_FILE "/etc/resolv.conf"
static int contain_net_in_force(const WpeContainProfile *p, const WpeContainSystem *sys);
static int contain_dns_is_system(const char *path);
static void contain_dns_system_in_run(char *out, size_t n);
static int contain_lane_places(WpeContainView *v);
static int contain_net_in_force(const WpeContainProfile *p, const WpeContainSystem *sys);
static int contain_in_landlock(const WpeContainProfile *p, const WpeContainSystem *sys);
static int contain_in_namespaces(const WpeContainProfile *p, const WpeContainSystem *sys);
static void contain_system_for(const WpeContainProfile *p, WpeContainSystem *s);
static int contain_force_abi(void);
static int contain_force_start_abi(void);
static int contain_force_is(const char *word);
static int contain_probe_key(void);
static int contain_under_any(const WpeContainList *l, const char *path);
static int contain_way_is_commands(const WpeContainView *v, const char *name);
static int contain_overlay_fits(const char *lower, const char *upper, const char *work);
static WpeContainList contain_layers_asked;   /* the folders contain_layers_work was last asked about */

/**
 * The one layer of this editor in which the downloads of the assistant's commands last until it ends.
 * @room: the folder in memory that holds it, "" while there is none.  @roots, @rw, @grants, @ro: what the
 * command it was made for could write and read; a command with anything else gets the layer of one command.
 * @caches: the caches that have an upper in the room; the i-th has `u<i>` and `w<i>`.  @asking: the view being
 * made is that of a command the editor is starting.  @held: that start was given the layer and its run is not
 * known yet.  @unsure: the last end that used it was not seen to be clean, so the next start asks first.
 * @whole: the run that holds it has the helper or the command as its sandbox's first process, so its end is
 * the end of the whole sandbox.  @note: what the pane has still to say about downloads that were dropped.
 * @lock: the editor's own hold on the room's lock file, its descriptor plus one, 0 without it.  @run: the
 * run that was given the layer.  @again: that run's command never ran and is to be started once more.
 */
static struct {
 char room[WPE_PATH_SIZE];
 WpeContainList roots, rw, grants, ro, caches;
 int asking, held, unsure, whole, note, lock, again;
 const void *run;
} contain_layer;

static void contain_layer_take(WpeContainView *v);
static void contain_layer_fit(WpeContainView *v);
static int contain_layer_mask(WpeContainView *v);
static char **contain_env_build(const WpeContainProfile *p, char *const *from,
                                const char *workspace, int in_sandbox);
static int contain_env_add_extras(char **vec, size_t *n, const WpeContainProfile *p,
                                  char *const *from, const char *workspace, int in_sandbox);
static int contain_network_in_force(const WpeContainProfile *p, const WpeContainSystem *sys, WpeContainDns *d);
static void contain_dns_probe(WpeContainDns *n, int forward);
static void contain_dns_own_drop(void);
static size_t contain_env_room(const WpeContainProfile *p);
static size_t contain_exported_room(char *const *from);

/* ---- the caches of hook managers (RC19) ------------------------------------------------------
   The user's hooks run with an empty home and no network, so a manager that keeps its installed
   tools in a cache of the user's finds none.  One table names the managers the owner knows: where the
   cache is on the host (the variable the manager reads, else a folder below the XDG cache base, else
   below the home), and the variable the hooks are told, because inside the sandbox the home is empty
   and the XDG base is elsewhere.  A cache that exists and passes the place gate is shown to the hooks
   as an overlay at the same host path (the manager's environments hold absolute paths): what the
   manager writes there lands in a layer that is dropped. */
typedef struct {
 const char *name;        /* the manager, for the manual */
 const char *env;         /* the variable the manager reads, and the hooks are told */
 const char *xdg_leaf;    /* the folder below the XDG cache base ($XDG_CACHE_HOME, else ~/.cache) */
} ContainHookCache;

static const ContainHookCache contain_hook_caches[] = {
 { "pre-commit", "PRE_COMMIT_HOME", "pre-commit" },
 { NULL, NULL, NULL }
};

/** contain_hook_cache_host - Where a manager's cache is on the host, from the editor's own environment; 0 when it names none. */
static int contain_hook_cache_host(const ContainHookCache *c, char *out, size_t sz)
{
 const char *own = getenv(c->env);
 char home[WPE_PATH_SIZE], base[WPE_PATH_SIZE];

 if (own && own[0] == '/')
  return wpe_fmt_whole(out, sz, "%s", own) == WPE_FMT_OK;
 if (wpe_user_home(home, sizeof home) != 0 || wpe_xdg_base(WPE_XDG_CACHE, home, 1, base, sizeof base) != 0)
  return 0;
 return wpe_fmt_whole(out, sz, "%s/%s", base, c->xdg_leaf) == WPE_FMT_OK;
}

/* The entries the owner adds to an environment that no list holds: PATH and TERM, the two of a git run in
   a repository above its workspace (GIT_DIR, GIT_WORK_TREE), a key and a value for each setting of the
   identity handed to git work, and the end of the vector.  The lists' own entries are counted from the lists (contain_env_room). */
#define CONTAIN_ENV_OWN_ENTRIES 2
#define CONTAIN_ENV_REPO_ENTRIES 2
/* a key and a value for each handed one and for each exported one, and their count */
#define CONTAIN_ENV_IDENTITY_ENTRIES (4 * WPE_GIT_IDENTITY_VALUES + 1)
#define CONTAIN_ENV_END_ENTRY 1

/* ---- the profiles --------------------------------------------------------- */

/* What becomes of what a profile's group leaves running, by who chose the
   program (the rest and reach fields).  A command the model chose, and the
   engines it works through, keep a background job until the editor ends (and
   an asked end ends it); the editor's own helpers (the hook, git, the probe)
   leave nothing behind.
   The engines (the claude CLI, the hosted engine) see the system read-only and an
   empty home with the folder they keep their login in (contain_view_engine), and
   the network is the endpoint, one forwarded port to the editor's egress proxy,
   or the open network while the web switch is on. */
const WpeContainProfile wpe_contain_tool = {
 .name = "tool", .engine = WPE_CONTAIN_ENGINE_NONE,
 .view = WPE_CONTAIN_VIEW_TOOL, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
const WpeContainProfile wpe_contain_tool_web = {
 .name = "tool", .engine = WPE_CONTAIN_ENGINE_NONE,
 .view = WPE_CONTAIN_VIEW_TOOL, .net = WPE_CONTAIN_NET_OPEN, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
const WpeContainProfile wpe_contain_tool_git = {
 .name = "tool", .engine = WPE_CONTAIN_ENGINE_NONE,
 .view = WPE_CONTAIN_VIEW_TOOL, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .with_git = 1,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
const WpeContainProfile wpe_contain_tool_web_git = {
 .name = "tool", .engine = WPE_CONTAIN_ENGINE_NONE,
 .view = WPE_CONTAIN_VIEW_TOOL, .net = WPE_CONTAIN_NET_OPEN, .signing = WPE_CONTAIN_SIGN_NONE,
 .with_git = 1,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
const WpeContainProfile wpe_contain_hook = {
 .name = "hook", .engine = WPE_CONTAIN_ENGINE_NONE,
 .view = WPE_CONTAIN_VIEW_HOOK, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
/* Every git the editor itself runs (and the probe) finds its programs along a
   PATH without a folder a command can write: path_skips_workspace is 1. */
const WpeContainProfile wpe_contain_git = {
 .name = "git", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .facts = WPE_CONTAIN_FACTS_NONE, .git_form = WPE_CONTAIN_FORM_READ,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_commit = {
 .name = "git-commit", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .facts = WPE_CONTAIN_FACTS_NONE, .git_form = WPE_CONTAIN_FORM_COMMIT,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_hooks = {
 .name = "git-hooks", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .facts = WPE_CONTAIN_FACTS_NONE, .git_form = WPE_CONTAIN_FORM_HOOKS,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_hooks_own = {
 .name = "git-hooks-own", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_USER, .signing = WPE_CONTAIN_SIGN_NONE,
 .facts = WPE_CONTAIN_FACTS_NONE, .git_form = WPE_CONTAIN_FORM_HOOKS, .home_read = 1,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_commit_ssh = {
 .name = "git-commit", .engine = WPE_CONTAIN_ENGINE_NONE, .keeps_ssh_agent = 1,
 .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_SSH,
 .facts = WPE_CONTAIN_FACTS_NONE, .git_form = WPE_CONTAIN_FORM_COMMIT,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_commit_gpg = {
 .name = "git-commit", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_GPG,
 .facts = WPE_CONTAIN_FACTS_NONE, .git_form = WPE_CONTAIN_FORM_COMMIT,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_facts = {
 .name = "git-facts", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_GIT, .net = WPE_CONTAIN_NET_OFF, .signing = WPE_CONTAIN_SIGN_NONE,
 .facts = WPE_CONTAIN_FACTS_REPO, .git_form = WPE_CONTAIN_FORM_READ,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_git_facts_user = {
 .name = "git-facts-user", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_NONE, .net = WPE_CONTAIN_NET_NONE, .signing = WPE_CONTAIN_SIGN_NONE,
 .facts = WPE_CONTAIN_FACTS_USER,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_probe = {
 .name = "probe", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_NONE, .net = WPE_CONTAIN_NET_NONE, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_LEADER, .reach = WPE_CHILD_REACH_GROUP };
const WpeContainProfile wpe_contain_cli_text = {
 .name = "cli-text", .engine = WPE_CONTAIN_ENGINE_CLAUDE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_ENDPOINT, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
const WpeContainProfile wpe_contain_host_claude = {
 .name = "host-claude", .engine = WPE_CONTAIN_ENGINE_CLAUDE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_ENDPOINT, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE, .git_front = 1 };
/* While the web switch is on an engine's own WebFetch and WebSearch need the web: its network is the open one. */
const WpeContainProfile wpe_contain_cli_text_web = {
 .name = "cli-text", .engine = WPE_CONTAIN_ENGINE_CLAUDE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_OPEN, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
const WpeContainProfile wpe_contain_host_claude_web = {
 .name = "host-claude", .engine = WPE_CONTAIN_ENGINE_CLAUDE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_OPEN, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE, .git_front = 1 };
const WpeContainProfile wpe_contain_host_command = {
 .name = "host-command", .engine = WPE_CONTAIN_ENGINE_COMMAND, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_ENDPOINT, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE, .git_front = 1 };
const WpeContainProfile wpe_contain_host_command_own = {
 .name = "host-command", .engine = WPE_CONTAIN_ENGINE_COMMAND, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_USER, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE, .git_front = 1 };
/* An engine that talks to a model server on this machine: no login variable at all (it has no secret), and
   a network whose one port leads to the Ollama filter, not to the server. */
const WpeContainProfile wpe_contain_local_model = {
 .name = "local-model", .engine = WPE_CONTAIN_ENGINE_NONE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_ENDPOINT, .endpoint = WPE_CONTAIN_ENDPOINT_OLLAMA,
 .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };

/* ---- the lists the environment is built from ------------------------------ */

/* Always given: the base of a working shell.  PATH and TERM are set apart. */
static const char *const contain_base_names[] = {
 "HOME", "LANG", "LANGUAGE", "TMPDIR", "USER", "LOGNAME", "TZ", NULL
};
#define CONTAIN_LOCALE_PREFIX "LC_"

/* Given when set: what the toolchains under a home need to find themselves. */
static const char *const contain_toolchain_names[] = {
 "JAVA_HOME", "GOPATH", "GOMODCACHE", "CARGO_HOME", "RUSTUP_HOME",
 "VIRTUAL_ENV", "CC", "CXX", "CFLAGS", "CXXFLAGS", "LDFLAGS",
 "PKG_CONFIG_PATH", "SDKMAN_DIR", "NVM_DIR", NULL
};

/* Never given to any program of any profile, whatever a list says: the class of what makes the dynamic
   loader, the C library or a shell run code, or open files, that the user did not choose.  It is the class
   glibc itself ignores in a set-user-ID program (its unsafe-variable list), reduced to what loads code or
   files by name: the loader's whole families (LD_*, GLIBC_* such as GLIBC_TUNABLES, DYLD_* on macOS) and the
   names the library reads for modules, locales and message catalogs; the shells' start-up files and the
   variables a shell expands as code; and the options variables with which an interpreter loads a module,
   an agent or a start-up file.  Three kinds, one row each:
     loader and C library: LD_*, GLIBC_*, DYLD_*, GCONV_PATH, LOCPATH, NLSPATH;
     shells: BASH_ENV, ENV (bash and ksh start-up file), SHELLOPTS (turns tracing on) and PS4 (expanded as
       code when tracing is on), PROMPT_COMMAND (run before each prompt of a shell on a terminal),
       ZDOTDIR (the folder of zsh's start-up files), BASH_FUNC_* (functions bash takes from the environment);
     interpreters: PYTHONSTARTUP, PERL5OPT (-M), RUBYOPT (-r), NODE_OPTIONS (--require),
       JAVA_TOOL_OPTIONS, _JAVA_OPTIONS and JDK_JAVA_OPTIONS (-javaagent).
   Passed on purpose, because they name data or folders the sandbox already shows and no code runs by itself:
   INPUTRC (key bindings only), BASHOPTS (switches of behaviour), and the search paths of the toolchains
   (PYTHONPATH, PERL5LIB, RUBYLIB, NODE_PATH, CLASSPATH), which only find code inside the folders of the view,
   as PATH does. */
static const char *const contain_loader_prefixes[] = {
 "LD_", "GLIBC_", "DYLD_", "BASH_FUNC_", NULL
};
static const char *const contain_loader_names[] = {
 "GCONV_PATH", "LOCPATH", "NLSPATH", "BASH_ENV", "ENV", "SHELLOPTS", "PS4", "PROMPT_COMMAND", "ZDOTDIR",
 "PYTHONSTARTUP", "PERL5OPT", "RUBYOPT", "NODE_OPTIONS", "JAVA_TOOL_OPTIONS", "_JAVA_OPTIONS",
 "JDK_JAVA_OPTIONS", "GETCONF_DIR", NULL
};

/* The variables that choose which config files the user's git reads: a git
   asked what it reads and runs is told the editor's own, so its answer is
   the one the user's git gives. */
static const char *const contain_facts_names[] = {
 "GIT_CONFIG_GLOBAL", "GIT_CONFIG_SYSTEM", "GIT_CONFIG_NOSYSTEM", NULL
};

/* Given to no profile unless it is that profile's own login (an engine), the
   agent socket of a signed commit, or the user's own AIHostEnv for the host
   command: the provider keys, the pointers to key files, the agent sockets,
   the desktop, the container daemon. */
static const char *const contain_secret_names[] = {
 "ANTHROPIC_API_KEY", "OPENAI_API_KEY", "XWPE_AI_KEY", "SSH_AUTH_SOCK",
 "GPG_AGENT_INFO", "DBUS_SESSION_BUS_ADDRESS", "DISPLAY", "WAYLAND_DISPLAY",
 "XAUTHORITY", "XDG_RUNTIME_DIR", "DOCKER_HOST", NULL
};
static const char *const contain_secret_prefixes[] = {
 "ANTHROPIC_", "OPENAI_", "XWPE_AI_KEY", "GIT_", NULL
};
#define CONTAIN_LOADER_PATH "LD_LIBRARY_PATH"

/* Of the settings of git the user exported, only the identity's keys pass
   (contain_env_add_exported_identity).  The identity git reads from the environment: a commit the user's own
   setup signs with these must still be made. */
static const char *const contain_git_identity[] = {
 "GIT_AUTHOR_NAME", "GIT_AUTHOR_EMAIL", "GIT_AUTHOR_DATE",
 "GIT_COMMITTER_NAME", "GIT_COMMITTER_EMAIL", "GIT_COMMITTER_DATE", NULL
};

/* The editor's own pointers to a key file (ANTHROPIC_API_KEY_FILE, ...): an
   engine does not read them, and they name where a key lives. */
#define CONTAIN_KEY_POINTER_TAIL "_FILE"
static const char *const contain_pointer_prefixes[] = {
 "ANTHROPIC_", "OPENAI_", "XWPE_AI_", NULL
};

/* An engine keeps what it needs to reach its provider: its login and, for a
   user behind a proxy or a private authority, the way out. */
static const char *const contain_claude_prefixes[] = {
 "ANTHROPIC_", "CLAUDE_CODE_", "CLAUDE_CONFIG_DIR", NULL
};
static const char *const contain_command_prefixes[] = {
 "OPENAI_", NULL
};
static const char *const contain_route_names[] = {
 "HTTPS_PROXY", "HTTP_PROXY", "NO_PROXY", "ALL_PROXY", "https_proxy",
 "http_proxy", "no_proxy", "all_proxy", "SSL_CERT_FILE", "SSL_CERT_DIR",
 "NODE_EXTRA_CA_CERTS", NULL
};

/* The prefixes the test seam may never name, so that it cannot be used to
   pass a key: the ones the lists above drop, and the ones that reach a
   desktop, an agent or the loader. */
static const char *const contain_pass_refused[] = {
 "ANTHROPIC_", "OPENAI_", "XWPE_AI_KEY", "SSH_", "DISPLAY", "WAYLAND_",
 "DBUS_", "XDG_RUNTIME", "LD_", "GIT_", "GPG_", "DOCKER_", "XAUTHORITY",
 "BASH_ENV", "ENV", NULL
};

/* The only prefix the test seam may name: the suites' stub variables. */
#define CONTAIN_PASS_PREFIX "XWPE_STUB_"
#define CONTAIN_DEFAULT_PATH "/usr/local/bin:/usr/bin:/bin"
#define CONTAIN_TERM_VALUE   "TERM=dumb"
#define CONTAIN_VARNAME_LIMIT 256   /* the longest environment name read from an entry */

/* What a list reader says (contain_word_next, contain_folder_next). */
#define CONTAIN_WORD_TOO_LONG (-1)  /* a word that does not fit: skipped, never cut */
#define CONTAIN_WORD_END      0     /* no word is left */
#define CONTAIN_WORD_READ     1     /* a word was read whole */

/* What separates the words of a list of names, and the folders of the list of folders. */
#define CONTAIN_NAME_SEPARATORS   ",: \t"
#define CONTAIN_FOLDER_SEPARATORS ":"

/* ---- settings ------------------------------------------------------------- */

static int   contain_mode = WPE_CONTAIN_MODE_STANDARD;
static int   contain_lookups = 1;       /* AIContainLookups: the file's choice, on by default */
#define CONTAIN_LOOKUPS_WORD_MAX 64     /* the longest value of the setting that is kept to be said */
#define CONTAIN_BLANKS " \t\r\n"
static char *contain_keep_names;        /* AIContainEnv */
static char *contain_host_names;        /* AIHostEnv */
static char *contain_path_allow;        /* AIContainPathAllow */
static int   contain_notice_said;
static char  contain_notice_net[16];   /* the engine's network the sentence last said: "endpoint", "open" */

/**
 * wpe_contain_mode_from_name - Read a containment mode as the user wrote it.
 * @name: "strict", "standard" or "off" (any case); anything else is standard.
 */
int wpe_contain_mode_from_name(const char *name)
{
 if (name && strcasecmp(name, "strict") == 0)
  return WPE_CONTAIN_MODE_STRICT;
 if (name && strcasecmp(name, "off") == 0)
  return WPE_CONTAIN_MODE_OFF;
 return WPE_CONTAIN_MODE_STANDARD;
}

/** wpe_contain_mode_name - A mode as it is written in the config file. */
const char *wpe_contain_mode_name(int mode)
{
 if (mode == WPE_CONTAIN_MODE_STRICT)
  return "strict";
 if (mode == WPE_CONTAIN_MODE_OFF)
  return "off";
 return "standard";
}

/** wpe_contain_mode_set - The mode the user's config file chose. */
void wpe_contain_mode_set(int mode)
{
 contain_mode = mode;
}

/**
 * wpe_contain_mode - The mode in force: XWPE_AI_CONTAIN wins over the file.
 *
 * Lets a user shut a run down to Strict, or look at one with Off, for one
 * session without editing the config.
 */
int wpe_contain_mode(void)
{
 const char *e = getenv(WPE_CONTAIN_ENV_MODE);

 if (e && *e)
  return wpe_contain_mode_from_name(e);
 return contain_mode;
}

/**
 * contain_mode_of - The mode in force for one profile.
 * @p: the profile.
 *
 * XWPE_AI_CONTAIN=off shuts the assistant's own commands off for one session, but it never unholds a
 * hosted program (a profile with the host view): that one is let go only by Off in the user's own config
 * file, so a variable left in an environment cannot take away the empty home of a program that holds a login.
 */
static int contain_mode_of(const WpeContainProfile *p)
{
 int mode = wpe_contain_mode();

 if (p && p->view == WPE_CONTAIN_VIEW_HOST && mode == WPE_CONTAIN_MODE_OFF)
  return contain_mode;
 return mode;
}

/** wpe_contain_mode_file - The mode the config file chose, for saving it back. */
int wpe_contain_mode_file(void)
{
 return contain_mode;
}

/* The one value of the setting that was no known word, as it was read, kept until the pane has said it. */
static char contain_lookups_unread[CONTAIN_LOOKUPS_WORD_MAX];
static int  contain_lookups_unread_said;

/** contain_lookups_word_is - Is @word (blanks off) the same as one of the spellings in @list, any case? */
static int contain_lookups_word_is(const char *word, const char *const *list)
{
 int i;

 for (i = 0; list[i]; i++)
  if (strcasecmp(word, list[i]) == 0)
   return 1;
 return 0;
}

/**
 * wpe_contain_lookups_from_name - Read AIContainLookups as the user wrote it.
 * @name: the text of the file's line or of the variable; blanks around it are not part of it.
 * Return: 1 for on, 1, yes or true (any case) and for nothing at all; 0 for off, 0, no or false; and 0 for
 * any other word, the safe side: it is kept to be said once (wpe_contain_lookups_unread), never taken for on.
 */
int wpe_contain_lookups_from_name(const char *name)
{
 static const char *const yes[] = { "on", "1", "yes", "true", NULL };
 static const char *const no[] = { "off", "0", "no", "false", NULL };
 char word[CONTAIN_LOOKUPS_WORD_MAX];
 size_t len;

 if (!name)
  return 1;
 name += strspn(name, CONTAIN_BLANKS);
 len = strlen(name);
 while (len > 0 && strchr(CONTAIN_BLANKS, name[len - 1]))
  len--;
 if (len == 0)
  return 1;
 if (len >= sizeof word)
  len = sizeof word - 1;
 memcpy(word, name, len);
 word[len] = '\0';
 if (contain_lookups_word_is(word, yes))
  return 1;
 if (!contain_lookups_word_is(word, no) && !contain_lookups_unread[0] && !contain_lookups_unread_said)
  WPE_FMT_SHOWN(contain_lookups_unread, "%s", word);
 return 0;
}

/** wpe_contain_lookups_unread - See we_contain.h. */
int wpe_contain_lookups_unread(char *word, size_t n)
{
 if (!contain_lookups_unread[0])
  return 0;
 wpe_fmt_shown(word, n, "%s", contain_lookups_unread);
 contain_lookups_unread[0] = '\0';
 contain_lookups_unread_said = 1;
 return 1;
}

/** wpe_contain_lookups_name - The choice as the config file writes it. */
const char *wpe_contain_lookups_name(int on)
{
 if (on)
  return "on";
 return "off";
}

/** wpe_contain_lookups_set - What the user's config file chose for AIContainLookups. */
void wpe_contain_lookups_set(int on)
{
 contain_lookups = on != 0;
}

/**
 * wpe_contain_lookups - Are names looked up inside a command on the open network?
 *
 * XWPE_AI_CONTAIN_LOOKUPS wins over the file for one session, and the choice is read at every command,
 * so turning the box off in Options > AI takes effect at the next command, with no restart.
 */
int wpe_contain_lookups(void)
{
 const char *e = getenv(WPE_CONTAIN_ENV_LOOKUPS);

 if (e)
  e += strspn(e, CONTAIN_BLANKS);
 if (e && *e)
  return wpe_contain_lookups_from_name(e);
 return contain_lookups;
}

/** wpe_contain_lookups_file - What the config file chose, for saving it back (never the session's override). */
int wpe_contain_lookups_file(void)
{
 return contain_lookups;
}

/**
 * contain_names_replace - Keep a copy of a list the config file gave.
 * @slot: where it is kept; @names: the new text, or NULL or empty for none.
 */
static void contain_names_replace(char **slot, const char *names)
{
 free(*slot);
 *slot = (names && *names) ? strdup(names) : NULL;
}

/** wpe_contain_keep_names_set - AIContainEnv: the names every profile keeps. */
void wpe_contain_keep_names_set(const char *names)
{
 contain_names_replace(&contain_keep_names, names);
}

/** wpe_contain_host_names_set - AIHostEnv: the names the host command keeps. */
void wpe_contain_host_names_set(const char *names)
{
 contain_names_replace(&contain_host_names, names);
}

/** wpe_contain_keep_names_file - What the file said for AIContainEnv, for saving. */
const char *wpe_contain_keep_names_file(void)
{
 return contain_keep_names;
}

/** wpe_contain_path_allow_set - AIContainPathAllow: folders an engine's PATH keeps inside the workspace. */
void wpe_contain_path_allow_set(const char *folders)
{
 contain_names_replace(&contain_path_allow, folders);
}

/** wpe_contain_path_allow_file - What the file said for AIContainPathAllow, for saving. */
const char *wpe_contain_path_allow_file(void)
{
 return contain_path_allow;
}

/** wpe_contain_host_names_file - What the file said for AIHostEnv, for saving. */
const char *wpe_contain_host_names_file(void)
{
 return contain_host_names;
}

/**
 * contain_names_in_force - The list a key and its environment shadow give.
 * @shadow: the variable's name; @file: what the config file said.
 * Return: the shadow when it is set and not empty, else the file's list.
 */
static const char *contain_names_in_force(const char *shadow, const char *file)
{
 const char *e = getenv(shadow);

 if (e && *e)
  return e;
 return file;
}

/* ---- small text helpers --------------------------------------------------- */

/**
 * contain_list_next - The next word of a list, whole or not at all.
 * @cursor: where the list is read (moved past the word, however long);
 * @seps: the characters that separate the words; @tok, @n: receive the word.
 *
 * A word that does not fit @tok is never written as a prefix of itself: a
 * folder cut short names another folder, and a name cut short names another
 * variable.  The word is skipped and the caller reads on.
 * Return: CONTAIN_WORD_READ, CONTAIN_WORD_END or CONTAIN_WORD_TOO_LONG (@tok
 * is then empty).
 */
static int contain_list_next(const char **cursor, const char *seps, char *tok, size_t n)
{
 const char *p = *cursor;
 size_t len;

 tok[0] = '\0';
 while (p && *p && strchr(seps, *p))
  p++;
 if (!p || !*p)
  return CONTAIN_WORD_END;
 len = 0;
 while (p[len] && !strchr(seps, p[len]))
  len++;
 *cursor = p + len;
 if (len >= n)
  return CONTAIN_WORD_TOO_LONG;
 memcpy(tok, p, len);
 tok[len] = '\0';
 return CONTAIN_WORD_READ;
}

/**
 * contain_word_next - The next name, or name prefix, of a list written with
 * commas, colons or spaces between the words (AIContainEnv, AIHostEnv, the
 * test seam's prefixes).
 * @cursor: where the list is read; @tok: receives the word, room for
 * CONTAIN_VARNAME_LIMIT bytes.
 * Return: as contain_list_next.
 */
static int contain_word_next(const char **cursor, char *tok, size_t n)
{
 return contain_list_next(cursor, CONTAIN_NAME_SEPARATORS, tok, n);
}

/**
 * contain_folder_next - The next folder of AIContainPathAllow, which is
 * colon separated: a folder may hold a space, so "/work/My Tools" is one
 * folder.
 * @cursor: where the list is read; @tok: receives the folder, room for
 * WPE_PATH_SIZE bytes.
 * Return: as contain_list_next; a folder the system could not open is
 * CONTAIN_WORD_TOO_LONG and the user's other folders are still read.
 */
static int contain_folder_next(const char **cursor, char *tok, size_t n)
{
 return contain_list_next(cursor, CONTAIN_FOLDER_SEPARATORS, tok, n);
}

/** contain_list_has - Is @name one of the words of the list @csv? */
static int contain_list_has(const char *csv, const char *name)
{
 char tok[CONTAIN_VARNAME_LIMIT];
 const char *c = csv;
 int rc;

 while (c && (rc = contain_word_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && strcmp(tok, name) == 0)
   return 1;
 return 0;
}

/** contain_in_array - Is @name one of the strings of the NULL-terminated @list? */
static int contain_in_array(const char *const *list, const char *name)
{
 int i;

 for (i = 0; list[i]; i++)
  if (strcmp(list[i], name) == 0)
   return 1;
 return 0;
}

/** contain_has_prefix_in - Does @name begin with one of the strings of @list? */
static int contain_has_prefix_in(const char *const *list, const char *name)
{
 int i;

 for (i = 0; list[i]; i++)
  if (strncmp(name, list[i], strlen(list[i])) == 0)
   return 1;
 return 0;
}

/**
 * contain_name_loads_code - Is @name of the class the loader, the C library or a shell reads to load code?
 * @name: an environment name.  Return: 1 for the loader's families and the names of contain_loader_names.
 *
 * What the user gets: one test, by class, for every way a name can enter (the user's lists, a lane's --env,
 * the test seam): a new LD_ or GLIBC_ variable of a later release is refused without a new line here.
 */
static int contain_name_loads_code(const char *name)
{
 return contain_has_prefix_in(contain_loader_prefixes, name) || contain_in_array(contain_loader_names, name);
}

/**
 * contain_name_of - The name of an environment entry.
 * @entry: "NAME=value"; @name: receives NAME.
 * Return: 1, or 0 when the entry has no '=' or its name does not fit.
 */
static int contain_name_of(const char *entry, char *name, size_t n)
{
 const char *eq = strchr(entry, '=');
 size_t len;

 if (!eq)
  return 0;
 len = (size_t)(eq - entry);
 if (len == 0 || len >= n)
  return 0;
 memcpy(name, entry, len);
 name[len] = '\0';
 return 1;
}

/* ---- the environment ------------------------------------------------------ */

/**
 * contain_is_key_pointer - Is @name the editor's pointer to a key file?
 * Those (ANTHROPIC_API_KEY_FILE, XWPE_AI_..._FILE) say where a key is kept,
 * and no program but the editor reads them.
 */
static int contain_is_key_pointer(const char *name)
{
 size_t n = strlen(name), t = strlen(CONTAIN_KEY_POINTER_TAIL);

 if (n < t || strcmp(name + n - t, CONTAIN_KEY_POINTER_TAIL) != 0)
  return 0;
 return contain_has_prefix_in(contain_pointer_prefixes, name);
}

/** contain_is_git_identity - Is @name the author or committer git reads from the environment? */
static int contain_is_git_identity(const char *name)
{
 return contain_in_array(contain_git_identity, name);
}

/**
 * contain_is_secret - Is @name one no profile gets unless it is its own?
 * @name: an environment name.
 */
static int contain_is_secret(const char *name)
{
 if (contain_is_git_identity(name))
  return 0;
 if (contain_in_array(contain_secret_names, name))
  return 1;
 if (contain_is_key_pointer(name))
  return 1;
 return contain_has_prefix_in(contain_secret_prefixes, name);
}

/**
 * contain_is_engine_login - Is @name what @p's engine needs to reach its provider?
 * @p: the profile; @name: an environment name.
 * Return: 1 for the engine's own login and route variables, never for a key pointer.
 */
static int contain_is_engine_login(const WpeContainProfile *p, const char *name)
{
 if (p->engine == WPE_CONTAIN_ENGINE_NONE || contain_is_key_pointer(name))
  return 0;
 if (contain_in_array(contain_route_names, name))
  return 1;
 if (p->engine == WPE_CONTAIN_ENGINE_CLAUDE)
  return contain_has_prefix_in(contain_claude_prefixes, name);
 return contain_has_prefix_in(contain_command_prefixes, name);
}

/**
 * contain_pass_prefix_refused - May the test seam name this prefix?
 * @prefix: one word of XWPE_AI_CONTAIN_PASS_ENV.
 * Return: 1 unless it begins with the suites' own prefix (CONTAIN_PASS_PREFIX):
 * the seam passes stub variables and nothing else, so it can never pass a
 * cloud key or a token whatever a test names.  A prefix that also overlaps a
 * refused one is refused as well.
 */
static int contain_pass_prefix_refused(const char *prefix)
{
 size_t i, a, b;

 if (strncmp(prefix, CONTAIN_PASS_PREFIX, strlen(CONTAIN_PASS_PREFIX)) != 0)
  return 1;
 for (i = 0; contain_pass_refused[i]; i++) {
  a = strlen(prefix);
  b = strlen(contain_pass_refused[i]);
  if (strncmp(prefix, contain_pass_refused[i], a < b ? a : b) == 0)
   return 1;
 }
 return 0;
}

/** contain_passes_by_seam - Does the test seam keep @name?  (Refused prefixes never match.) */
static int contain_passes_by_seam(const char *name)
{
 const char *c = getenv(WPE_CONTAIN_ENV_PASS);
 char tok[CONTAIN_VARNAME_LIMIT];
 int rc;

 while (c && (rc = contain_word_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && !contain_pass_prefix_refused(tok) &&
      strncmp(name, tok, strlen(tok)) == 0)
   return 1;
 return 0;
}

/** contain_is_base - Is @name part of the base every profile gets? */
static int contain_is_base(const char *name)
{
 if (strncmp(name, CONTAIN_LOCALE_PREFIX, strlen(CONTAIN_LOCALE_PREFIX)) == 0)
  return 1;
 if (contain_is_git_identity(name))
  return 1;
 return contain_in_array(contain_base_names, name) ||
        contain_in_array(contain_toolchain_names, name);
}

/**
 * contain_names_loader_path - Does a list the user wrote name LD_LIBRARY_PATH?
 * It is the one name of the drop list the user may keep, because a program in
 * a private toolchain can need it.
 */
static int contain_names_loader_path(const WpeContainProfile *p)
{
 const char *keep = contain_names_in_force(WPE_CONTAIN_ENV_KEEP, contain_keep_names);
 const char *host = contain_names_in_force(WPE_CONTAIN_ENV_HOST, contain_host_names);

 if (contain_list_has(keep, CONTAIN_LOADER_PATH))
  return 1;
 return p->engine == WPE_CONTAIN_ENGINE_COMMAND && contain_list_has(host, CONTAIN_LOADER_PATH);
}

/**
 * contain_keeps - Does @p's child get the variable @name?
 * @p: the profile; @name: an environment name.
 *
 * The one judge of the list.  Never the names that make the loader or the
 * shell run code; the engine's own login and route; the agent socket of a
 * signed commit; the user's AIHostEnv for the host command; then, unless the
 * name is one of the secrets, the base, the toolchains, the user's AIContainEnv
 * and the test seam.
 * Return: 1 to keep it.
 */
static int contain_keeps(const WpeContainProfile *p, const char *name)
{
 const char *keep = contain_names_in_force(WPE_CONTAIN_ENV_KEEP, contain_keep_names);
 const char *host = contain_names_in_force(WPE_CONTAIN_ENV_HOST, contain_host_names);

 if (strcmp(name, CONTAIN_LOADER_PATH) == 0)
  return contain_names_loader_path(p);       /* the one name of the class a private toolchain can need */
 if (contain_name_loads_code(name))
  return 0;
 if (p->facts && contain_in_array(contain_facts_names, name))
  return 1;
 if (contain_is_engine_login(p, name))
  return 1;
 if (p->keeps_ssh_agent && strcmp(name, "SSH_AUTH_SOCK") == 0)
  return 1;
 if (p->signing == WPE_CONTAIN_SIGN_GPG && strcmp(name, "GNUPGHOME") == 0)
  return 1;
 if (p->engine == WPE_CONTAIN_ENGINE_COMMAND && contain_list_has(host, name))
  return 1;
 if (contain_is_secret(name))
  return 0;
 if (contain_is_base(name) || contain_list_has(keep, name))
  return 1;
 return contain_passes_by_seam(name);
}

/** contain_env_count - How many entries the vector @from has. */
static size_t contain_env_count(char *const *from)
{
 size_t n = 0;

 while (from && from[n])
  n++;
 return n;
}

/**
 * contain_env_value - The value of @name in the vector @from.
 * Return: it (inside @from), or NULL when it is not there.
 */
static const char *contain_env_value(char *const *from, const char *name)
{
 size_t i, len = strlen(name);

 for (i = 0; from && from[i]; i++)
  if (strncmp(from[i], name, len) == 0 && from[i][len] == '=')
   return from[i] + len + 1;
 return NULL;
}

/**
 * contain_env_append - Add one entry to the vector under construction.
 * @vec: the vector; @n: its length so far (moved on); @entry: the text, copied.
 * Return: 0, or -1 out of memory.
 */
static int contain_env_append(char **vec, size_t *n, const char *entry)
{
 char *copy = strdup(entry);

 if (!copy)
  return -1;
 vec[(*n)++] = copy;
 return 0;
}

/**
 * contain_env_entry_is - Does the entry @have set the variable @entry sets?
 * @have: an entry of the vector; @entry: "NAME=VALUE"; @name_len: the length of the name in @entry.
 */
static int contain_env_entry_is(const char *have, const char *entry, size_t name_len)
{
 return strncmp(have, entry, name_len) == 0 && have[name_len] == '=';
}

/**
 * contain_env_drop_copies - Take the entries of one name out of a vector, from @from on.
 * @vec: the vector; @n: its length (moved down); @entry: "NAME=VALUE", whose name is meant;
 * @from: the first position looked at.
 *
 * What the user gets: an environment that held a name twice reaches the command with the value the
 * owner gave, once.  C, Go and Python read the first copy and a shell the last, so a copy left behind
 * would be read by one of them.
 */
static void contain_env_drop_copies(char **vec, size_t *n, const char *entry, size_t from)
{
 size_t name_len = strcspn(entry, "="), i, kept = from;

 for (i = from; i < *n; i++) {
  if (contain_env_entry_is(vec[i], entry, name_len))
   free(vec[i]);
  else
   vec[kept++] = vec[i];
 }
 for (i = kept; i < *n; i++)
  vec[i] = NULL;
 *n = kept;
}

/**
 * contain_env_replace - Put @entry in place of the entries of the same name, keeping one.
 * @vec: the vector; @n: its length (moved down when a second copy of the name is dropped);
 * @entry: "NAME=VALUE", copied.
 * Return: 1 when an entry of that name was replaced, 0 when there is none, -1 out of memory.
 */
static int contain_env_replace(char **vec, size_t *n, const char *entry)
{
 size_t name_len = strcspn(entry, "="), i;
 char *copy;

 for (i = 0; i < *n; i++)
  if (contain_env_entry_is(vec[i], entry, name_len))
   break;
 if (i == *n)
  return 0;
 copy = strdup(entry);
 if (!copy)
  return -1;
 free(vec[i]);
 vec[i] = copy;
 contain_env_drop_copies(vec, n, entry, i + 1);
 return 1;
}

/**
 * contain_env_set - Give the child one variable, once.
 * @vec: the vector under construction; @n: its length so far (moved on when the
 * name is new); @entry: "NAME=VALUE", copied.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a variable the sandbox sets reaches the command with the
 * sandbox's value only, even when the editor's own environment held the same
 * name and a list kept it.  Two entries of one name are read differently by
 * C, Go and Python (the first) and by a shell (the last).
 */
static int contain_env_set(char **vec, size_t *n, const char *entry)
{
 int replaced = contain_env_replace(vec, n, entry);

 if (replaced < 0)
  return -1;
 if (replaced > 0)
  return 0;
 return contain_env_append(vec, n, entry);
}

/**
 * contain_env_add_path - Add PATH, from the editor's PATH without the
 * entries the child may not trust.
 * @vec, @n: the vector; @from: the editor's environment; @p, @workspace as
 * for wpe_contain_path_make.
 * Return: 0, or -1 out of memory.
 */
static int contain_env_add_path(char **vec, size_t *n, char *const *from,
                                const WpeContainProfile *p, const char *workspace)
{
 const char *have = contain_env_value(from, "PATH");
 char *path = wpe_contain_path_make(p, have ? have : CONTAIN_DEFAULT_PATH, workspace);
 char *entry;
 size_t room;
 int rc;

 if (!path)
  return -1;
 room = strlen(path) + sizeof "PATH=";
 entry = malloc(room);
 if (!entry) {
  free(path);
  return -1;
 }
 snprintf(entry, room, "PATH=%s", path);
 free(path);
 rc = contain_env_set(vec, n, entry);
 free(entry);
 return rc;
}

/**
 * wpe_contain_env_make - The environment a profile gives its child.
 * @p: the profile; @from: the editor's environment; @workspace: the folder
 * the child works in, or NULL.
 *
 * Built from a list, never inherited: a command the assistant runs does not
 * see the provider key, the agent sockets or the desktop, whatever the
 * editor's own environment holds.  PATH is the editor's without the entries
 * a hostile folder could use; TERM is dumb.
 * Return: the vector, NULL-terminated, to free with wpe_contain_env_free;
 * NULL when out of memory.
 */
char **wpe_contain_env_make(const WpeContainProfile *p, char *const *from,
                            const char *workspace)
{
 return contain_env_build(p, from, workspace, 0);
}

/**
 * contain_env_name_skipped - Is @name one the list reader leaves to the owner's own entries?
 * The other names the owner sets replace an inherited entry when they are written
 * (contain_env_set), so they need no clause here.
 */
static int contain_env_name_skipped(const char *name)
{
 return strcmp(name, "PATH") == 0 || strcmp(name, "TERM") == 0;
}

/**
 * contain_env_build - The environment a profile gives its child.
 * @p, @from, @workspace: as wpe_contain_env_make; @in_sandbox: 1 when the child
 * runs in namespaces (its /tmp is a private one, so TMPDIR and the caches point there).
 * Return: as wpe_contain_env_make.
 */
static char **contain_env_build(const WpeContainProfile *p, char *const *from,
                                const char *workspace, int in_sandbox)
{
 char **vec = calloc(contain_env_count(from) + contain_exported_room(from) + contain_env_room(p), sizeof *vec);
 char name[CONTAIN_VARNAME_LIMIT];
 size_t i, n = 0;

 if (!vec)
  return NULL;
 for (i = 0; from && from[i]; i++) {
  if (!contain_name_of(from[i], name, sizeof name) || contain_env_name_skipped(name))
   continue;
  if (contain_keeps(p, name) && contain_env_append(vec, &n, from[i]) != 0)
   goto fail;
 }
 if (contain_env_add_path(vec, &n, from, p, workspace) != 0 ||
     contain_env_set(vec, &n, CONTAIN_TERM_VALUE) != 0 ||
     contain_env_add_extras(vec, &n, p, from, workspace, in_sandbox) != 0)
  goto fail;
 return vec;
fail:
 wpe_contain_env_free(vec);
 return NULL;
}

/** wpe_contain_env_free - Free what wpe_contain_env_make made. */
void wpe_contain_env_free(char **vec)
{
 size_t i;

 for (i = 0; vec && vec[i]; i++)
  free(vec[i]);
 free(vec);
}

/* ---- PATH and the program ------------------------------------------------- */

/**
 * contain_inside - Does @dir lie at or under @root?
 * @dir, @root: absolute paths.
 */
static int contain_inside(const char *dir, const char *root)
{
 size_t n = strlen(root);

 if (n > 1 && root[n - 1] == '/')
  n--;
 if (strncmp(dir, root, n) != 0)
  return 0;
 return dir[n] == '\0' || dir[n] == '/' || n == 1;
}

/**
 * contain_real - A folder's real path, or the text as given when it has none.
 * @dir: a path; @out, @n: receive it.
 *
 * A folder the system could not open (longer than a path may be) has no real
 * path and no text that fits: it is refused, never cut into the path of a
 * folder it only begins with.
 * Return: 0, or -1 with @out empty when @dir does not fit.
 */
static int contain_real(const char *dir, char *out, size_t n)
{
 char real[WPE_PATH_SIZE];

 if (realpath(dir, real) && strlen(real) < n)
  return wpe_path_copy(out, n, real);
 return wpe_path_copy(out, n, dir);
}

/**
 * contain_path_allowed_inside - Did the user name this folder (AIContainPathAllow,
 * or its environment shadow) as one an engine's PATH may keep although it lies
 * inside the workspace?
 * @dir: its real path.
 */
static int contain_path_allowed_inside(const char *dir)
{
 const char *c = contain_names_in_force(WPE_CONTAIN_ENV_PATH_OK, contain_path_allow);
 char tok[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END) {
  if (rc == CONTAIN_WORD_TOO_LONG || contain_real(tok, real, sizeof real) < 0)
   continue;
  if (strcmp(real, dir) == 0)
   return 1;
 }
 return 0;
}

static char contain_root[WPE_PATH_SIZE];       /* the folder the checkpoint works in */
static char contain_dns_start[WPE_PATH_SIZE];  /* the folder the latest start works in (its workspace), "" before one */
#define CONTAIN_GIVEN_RO_MAX 8
static WpeContainRoom *contain_given;          /* the room the next start of the editor's git writes into */
static const WpeContainRoom *contain_given_ro[CONTAIN_GIVEN_RO_MAX + 1];   /* the stores and held rooms it reads */
static int contain_rooms_real(char *out, size_t n);

/** What one start was given: its room and the rooms it may read, held aside while something else may start. */
typedef struct {
 WpeContainRoom *room;
 const WpeContainRoom *read_only[CONTAIN_GIVEN_RO_MAX + 1];
} ContainGiven;

/**
 * contain_given_hold - Take what the next start was given out of the globals.
 * @h: receives it.
 *
 * What the user gets: a replay that starts a git of its own, run inside a start, and a start a callback
 * makes while the first one waits, cannot take that start's room (the inner start gives and consumes
 * its own), so both get theirs.
 */
static void contain_given_hold(ContainGiven *h)
{
 h->room = contain_given;
 memcpy(h->read_only, contain_given_ro, sizeof h->read_only);
 contain_given = NULL;
 contain_given_ro[0] = NULL;
}

/** contain_given_back - Put back what contain_given_hold took. */
static void contain_given_back(const ContainGiven *h)
{
 contain_given = h->room;
 memcpy(contain_given_ro, h->read_only, sizeof contain_given_ro);
}

#define CONTAIN_GIT_PROFILE_PREFIX "git"       /* every profile of the editor's own git begins so */
#define CONTAIN_PROBE_PROFILE      "probe"

/**
 * contain_profile_is_editor_git - Is @p a git (or the probe) the editor itself runs?
 * @p: the profile.
 *
 * These are the starts the editor chooses, not the model: the program they
 * name must never come from a folder a command can write.
 */
static int contain_profile_is_editor_git(const WpeContainProfile *p)
{
 return strncmp(p->name, CONTAIN_GIT_PROFILE_PREFIX, strlen(CONTAIN_GIT_PROFILE_PREFIX)) == 0 ||
        strcmp(p->name, CONTAIN_PROBE_PROFILE) == 0;
}

/** contain_room_holds - Does @real lie in the folder that holds the rooms of the editor's git starts? */
static int contain_room_holds(const char *real)
{
 char rooms[WPE_PATH_SIZE];

 return contain_rooms_real(rooms, sizeof rooms) == 0 && contain_inside(real, rooms);
}

/**
 * contain_writable_place_holds - Does @real lie in a place a command of this session can write?
 * @real: a real path; @workspace: the real path of the folder the child works in.
 *
 * Judged against every writable place the session names, not the workspace
 * alone: the workspace, the checkpoint's folder and the rooms of the editor's
 * git starts.  A program found there could have been put there by a command.
 */
static int contain_writable_place_holds(const char *real, const char *workspace)
{
 char other[WPE_PATH_SIZE];

 if (workspace && contain_inside(real, workspace))
  return 1;
 if (contain_root[0] && contain_real(contain_root, other, sizeof other) == 0 && contain_inside(real, other))
  return 1;
 return contain_room_holds(real);
}

/* May an engine run what lies at a place of the home, when the home is the workspace? */
#define CONTAIN_HOME_KEEPS   0   /* it may: nothing a command did can have put it there */
#define CONTAIN_HOME_LOOSE   1   /* a command can have put or changed it, here or in a project */
#define CONTAIN_HOME_OFF     2   /* its place is the user's own, but AIContain is off, so a command can write it */
#define CONTAIN_HOME_UNHELD  3   /* ... but nothing holds a command on this system */

/**
 * contain_home_unheld - Why a command of this session can write the held places of the home.
 * @p: the engine's profile.
 *
 * The assistant's own commands are held by the sandbox, and those of the user's hosted command by the one it runs in.  Those of the login engine are never held in the home: each is put to the user
 * at every dial with those words, and it could change his shell's start files as well, so its yes counts as his.
 * Return: CONTAIN_HOME_*.
 */
static int contain_home_unheld(const WpeContainProfile *p)
{
 WpeContainSystem sys;

 if (wpe_contain_mode() == WPE_CONTAIN_MODE_OFF)
  return CONTAIN_HOME_OFF;
 contain_system_for(&wpe_contain_tool, &sys);
 if (!contain_in_namespaces(&wpe_contain_tool, &sys))
  return CONTAIN_HOME_UNHELD;
 if (p->engine == WPE_CONTAIN_ENGINE_CLAUDE)
  return CONTAIN_HOME_KEEPS;
 contain_system_for(p, &sys);
 return contain_in_namespaces(p, &sys) ? CONTAIN_HOME_KEEPS : CONTAIN_HOME_UNHELD;
}

/** contain_host_write_holds - Does @real lie in a folder the user lets his hosted command write (AIHostWrite)? */
static int contain_host_write_holds(const char *real)
{
 WpeContainList listed;
 int holds;

 memset(&listed, 0, sizeof listed);
 holds = contain_host_write_list(&listed) != 0 || contain_under_any(&listed, real);
 wpe_contain_list_free(&listed);
 return holds;
}

/**
 * contain_home_keeps - May an engine run @path, a PATH folder or a program inside the workspace?
 * @p: the engine's profile; @path: the folder or the program, as it is spelled; @root: the workspace's real path.
 *
 * What the user gets: he opens his home, and the engine in ~/.local/bin starts as it does from his shell.  In a
 * project, and for a place a command can write, the answer is no, as ever.
 * Return: CONTAIN_HOME_*.
 */
static int contain_home_keeps(const WpeContainProfile *p, const char *path, const char *root)
{
 char real[WPE_PATH_SIZE];
 int loose;

 if (!wpe_home_hold_keeps(root, path) || contain_real(path, real, sizeof real) < 0 || contain_host_write_holds(real))
  return CONTAIN_HOME_LOOSE;
 loose = contain_inside(real, root) ? contain_room_holds(real)       /* the checkpoint's folder is the home itself here */
                                    : contain_writable_place_holds(real, NULL);
 return loose ? CONTAIN_HOME_LOOSE : contain_home_unheld(p);
}

/** contain_name_has_dotdot - Does the path @name hold a ".." part? */
static int contain_name_has_dotdot(const char *name)
{
 size_t len = strlen(name);

 return strstr(name, "/../") != NULL || (len >= 3 && strcmp(name + len - 3, "/..") == 0);
}

/**
 * contain_path_entry_ok - May @entry stay on @p's PATH?
 * @p, @entry, @root: the profile, one PATH entry, the workspace's real path
 * (or NULL).
 *
 * An empty, "." or relative entry means "the folder the program runs in",
 * which for the assistant is the workspace: a `make` or a `claude` the model
 * wrote there would win over the real one.  An engine's PATH also drops every
 * entry inside the workspace, and an entry too long for the system to open,
 * which cannot be judged inside or outside and holds no program the kernel
 * could run.
 */
static int contain_path_entry_ok(const WpeContainProfile *p, const char *entry,
                                 const char *root)
{
 char real[WPE_PATH_SIZE];

 if (entry[0] != '/')
  return 0;
 if (!p->path_skips_workspace || !root)
  return 1;
 if (contain_real(entry, real, sizeof real) < 0)
  return 0;
 if (!contain_inside(real, root))
  return 1;
 return contain_path_allowed_inside(real) || contain_home_keeps(p, entry, root) == CONTAIN_HOME_KEEPS;
}

/** contain_git_entry_ok - The same for the editor's own git: no folder a command can write, and nothing opens one. */
static int contain_git_entry_ok(const WpeContainProfile *p, const char *entry, const char *root)
{
 char real[WPE_PATH_SIZE];

 (void)p;
 return entry[0] == '/' && contain_real(entry, real, sizeof real) == 0 && !contain_writable_place_holds(real, root);
}

/** The rule one PATH entry is judged by: contain_path_entry_ok or contain_git_entry_ok. */
typedef int (*ContainEntryRule)(const WpeContainProfile *p, const char *entry, const char *root);

/** contain_entry_rule - The rule the PATH of @p is made by. */
static ContainEntryRule contain_entry_rule(const WpeContainProfile *p)
{
 return contain_profile_is_editor_git(p) ? contain_git_entry_ok : contain_path_entry_ok;
}

/**
 * contain_path_make_by - The PATH a profile's child gets, by the rule given.
 * @p: the profile; @path: the editor's PATH; @workspace: the folder the child
 * works in, or NULL; @entry_ok: the rule.
 * Return: malloc'd, entries in their order; NULL out of memory.
 */
static char *contain_path_make_by(const WpeContainProfile *p, const char *path, const char *workspace,
                                  ContainEntryRule entry_ok)
{
 size_t cap = strlen(path) + 1, count = 1;
 char *out, *copy = strdup(path), *entry, *save = NULL, root[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 const char *rootp = NULL, *use;
 size_t len = 0;

 for (use = path; *use; use++)
  if (*use == ':')
   count++;
 out = calloc(1, cap + count * WPE_PATH_SIZE);        /* an entry with ".." goes in by its real path, which may be longer */
 if (!out || !copy) {
  free(out);
  free(copy);
  return NULL;
 }
 if (workspace && *workspace) {
  if (contain_real(workspace, root, sizeof root) < 0 && p->path_skips_workspace) {
   free(copy);      /* no folder can be judged against a workspace that is not known */
   return out;
  }
  rootp = root;
 } else if (contain_profile_is_editor_git(p) && getcwd(root, sizeof root)) {
  rootp = root;       /* the editor's own folder is the workspace of a git it starts with none named */
 }
 for (entry = strtok_r(copy, ":", &save); entry; entry = strtok_r(NULL, ":", &save)) {
  if (!entry_ok(p, entry, rootp))
   continue;
  use = entry;
  if (contain_name_has_dotdot(entry) && contain_real(entry, real, sizeof real) == 0)
   use = real;        /* what the kernel opens, not what the text folds to: nothing is laid for the spelling */
  if (len)
   out[len++] = ':';
  memcpy(out + len, use, strlen(use));        /* out holds the path and a real path for each entry */
  len += strlen(use);
 }
 free(copy);
 return out;
}

/** wpe_contain_path_make - See we_contain.h. */
char *wpe_contain_path_make(const WpeContainProfile *p, const char *path, const char *workspace)
{
 return contain_path_make_by(p, path, workspace, contain_entry_rule(p));
}

/** contain_is_runnable - Is @file a regular file the user may run? */
static int contain_is_runnable(const char *file)
{
 struct stat st;

 return stat(file, &st) == 0 && S_ISREG(st.st_mode) && access(file, X_OK) == 0;
}

/**
 * contain_program_ok - May @p run the program @file, found in a folder its PATH kept?
 * @p: the profile; @entry: the PATH folder; @root: the workspace's real path, or NULL.
 *
 * What the user gets: ~/.local/bin is his, but a link in it that leads into a project leads to what a command
 * wrote there, so the program is judged as its folder was.  A folder he named himself is taken with what is in it.
 */
static int contain_program_ok(const WpeContainProfile *p, const char *entry, const char *file, const char *root)
{
 char real[WPE_PATH_SIZE];

 if (!root || !p->path_skips_workspace || contain_profile_is_editor_git(p))
  return 1;
 if (contain_real(entry, real, sizeof real) < 0)
  return 0;
 return !contain_inside(real, root) || contain_path_allowed_inside(real) ||
        contain_home_keeps(p, file, root) == CONTAIN_HOME_KEEPS;
}

/**
 * wpe_contain_resolve - Where a program is, the way a shell finds it.
 * @name: a bare program name; @path: the PATH to look along.
 * Return: the absolute path, malloc'd; NULL when it is not there.
 */
char *wpe_contain_resolve(const char *name, const char *path)
{
 char *copy = strdup(path), *entry, *save = NULL, *found = NULL;
 size_t need;

 if (!copy)
  return NULL;
 for (entry = strtok_r(copy, ":", &save); entry && !found;
      entry = strtok_r(NULL, ":", &save)) {
  char *cand;

  if (entry[0] != '/')
   continue;
  need = strlen(entry) + strlen(name) + 2;
  cand = malloc(need);
  if (!cand)
   break;
  snprintf(cand, need, "%s/%s", entry, name);
  if (contain_is_runnable(cand))
   found = cand;
  else
   free(cand);
 }
 free(copy);
 return found;
}

/**
 * contain_resolve_for - Where the program a profile's start runs is: the first one along the PATH that it may run.
 * @p: the profile; @name: a bare program name; @path: the PATH the child gets; @root: the workspace's real path, or
 * NULL.
 * Return: the absolute path, malloc'd; NULL when there is none it may run.
 */
static char *contain_resolve_for(const WpeContainProfile *p, const char *name, const char *path, const char *root)
{
 char *copy = strdup(path), *entry, *save = NULL, *found = NULL;

 for (entry = copy ? strtok_r(copy, ":", &save) : NULL; entry && !found; entry = strtok_r(NULL, ":", &save)) {
  found = wpe_contain_resolve(name, entry);
  if (found && !contain_program_ok(p, entry, found, root)) {
   free(found);
   found = NULL;
  }
 }
 free(copy);
 return found;
}

static char contain_git_program[WPE_PATH_SIZE];    /* the pinned git, "" until found */
static WpeSeen contain_git_seen;                    /* the git as it was when found */
static int contain_git_looked;                      /* the search ran (found or not) */

/**
 * contain_git_find - Look for the git the editor will run, once.
 *
 * What the user gets: a git planted in .venv/bin or any folder a command wrote
 * is never the editor's own git, in the sandbox or on the host.
 */
static void contain_git_find(void)
{
 const char *have = getenv("PATH");
 char here[WPE_PATH_SIZE], real[WPE_PATH_SIZE], *safe, *found;

 contain_git_looked = 1;
 contain_git_program[0] = '\0';
 if (!have || !getcwd(here, sizeof here))
  return;
 safe = contain_path_make_by(&wpe_contain_git, have, here, contain_git_entry_ok);
 found = safe ? wpe_contain_resolve("git", safe) : NULL;
 free(safe);
 if (!found)
  return;
 if (realpath(found, real) && !contain_writable_place_holds(real, here) &&
     wpe_seen_look_name(real, 1, &contain_git_seen) == 0 &&
     wpe_path_copy(contain_git_program, sizeof contain_git_program, real) != 0)
  contain_git_program[0] = '\0';
 free(found);
}

/**
 * contain_git_pin_in_writable_place - Does the pinned git now lie where a command can write?
 *
 * What the user gets: the review never runs, on the host, a git that a later
 * command could have rewritten.  The writable places are read again at each
 * call (the editor's folder, the checkpoint's folder and git's scratch folder
 * as they are now), not as they were when the git was found.
 * Return: 1 when it does or cannot be judged, 0 when it lies outside them all.
 */
static int contain_git_pin_in_writable_place(void)
{
 char here[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (!getcwd(here, sizeof here) || !realpath(contain_git_program, real))
  return 1;
 return contain_writable_place_holds(real, here);
}

/** wpe_contain_git_pin_forget - See we_contain.h. */
void wpe_contain_git_pin_forget(void)
{
 contain_git_looked = 0;
 contain_git_program[0] = '\0';
 wpe_seen_forget(&contain_git_seen);
}

/** wpe_contain_git_program - See we_contain.h. */
int wpe_contain_git_program(char *out, size_t n)
{
 WpeSeen now;

 if (!contain_git_looked)
  contain_git_find();
 if (!contain_git_program[0] || wpe_seen_look_name(contain_git_program, 1, &now) != 0 ||
     wpe_seen_judge_untouched(&contain_git_seen, &now) != WPE_SEEN_SAME ||
     contain_git_pin_in_writable_place())
  return -1;
 return wpe_path_copy(out, n, contain_git_program);
}

/**
 * contain_note_make - The sentence for an engine whose program sits in a
 * folder its PATH does not trust.
 * @name: the program; @dir: the folder it was found in; @why: what the home, as the workspace, says of the program
 * (CONTAIN_HOME_*); @buf, @n: the text.
 */
static void contain_note_make(const char *name, const char *dir, int why, char *buf, size_t n)
{
 const char *when = "";

 if (why == CONTAIN_HOME_OFF)
  when = " while AIContain is off";
 else if (why == CONTAIN_HOME_UNHELD)
  when = " where no sandbox keeps commands from changing them";
 snprintf(buf, n, "%s is in %s, which is inside the workspace: an engine does not run "
          "programs from there%s. Name the folder in AIContainPathAllow, or start the "
          "editor in a project folder", name, dir, when);
}

/**
 * contain_note_make_loose - The same for a program whose folder the engine's PATH keeps: the program is the reason.
 * @p: the engine's profile; @name, @dir, @buf, @n: as for contain_note_make; @file: the program as it was found;
 * @root: the workspace's real path.
 */
static void contain_note_make_loose(const WpeContainProfile *p, const char *name, const char *dir, const char *file,
                                    const char *root, char *buf, size_t n)
{
 const char *what = "a file with a second name", *how = "inside the workspace, which a command can write";
 char real[WPE_PATH_SIZE];

 if (contain_real(file, real, sizeof real) < 0)
  real[0] = '\0';
 if (strcmp(real, file) != 0) {
  what = real;
  if (contain_home_keeps(p, real, root) == CONTAIN_HOME_KEEPS)     /* the program is his, the way to it is not */
   how = "reached through a folder a command can write";
 }
 (void)wpe_fmt_shown(buf, n, "%s in %s is %s %s: an engine does not run it. Name the folder in AIContainPathAllow, "
                     "or start the editor in a project folder", name, dir, what, how);
}

/**
 * wpe_contain_engine_program - The real path of the program an engine's start would run.
 * @p: the engine's profile; @name: its program ("claude"); @workspace: where it works, or NULL for the editor's folder.
 * Return: the path with links resolved, malloc'd; NULL when the engine's PATH does not find it.
 *
 * What the user gets: a talk kept with one program is not taken for another program of the same name: the path
 * is looked up along the same PATH the start uses, the one that leaves out the workspace's own folders.
 */
char *wpe_contain_engine_program(const WpeContainProfile *p, const char *name, const char *workspace)
{
 const char *have = getenv("PATH");
 char here[WPE_PATH_SIZE], root[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 char *safe, *found, *out = NULL;

 if (!have)
  return NULL;
 if (!workspace && !getcwd(here, sizeof here))
  return NULL;
 if (contain_real(workspace ? workspace : here, root, sizeof root) < 0)
  return NULL;
 safe = wpe_contain_path_make(p, have, root);
 if (!safe)
  return NULL;
 found = contain_resolve_for(p, name, safe, root);
 free(safe);
 if (!found)
  return NULL;
 if (contain_real(found, real, sizeof real) == 0)
  out = strdup(real);
 free(found);
 return out;
}

/**
 * wpe_contain_engine_note - Explain why an engine's program was not found.
 * @p: the engine's profile; @name: its program ("claude"); @workspace: where
 * it works, or NULL for the editor's folder; @buf, @n: receives the sentence.
 *
 * When the editor itself finds the program in a PATH folder inside the
 * workspace (the workspace is the home folder and the program is in
 * ~/.local/bin) the engine's PATH drops that folder, and without this the user
 * would read only "produced no output".
 * Return: 1 and the sentence naming the folder and the reason, when the
 * program is not found on the engine's PATH but is in a dropped folder of the
 * workspace; 0 otherwise.
 */
int wpe_contain_engine_note(const WpeContainProfile *p, const char *name,
                            const char *workspace, char *buf, size_t n)
{
 const char *have = getenv("PATH");
 char here[WPE_PATH_SIZE], root[WPE_PATH_SIZE], real[WPE_PATH_SIZE], cand[WPE_PATH_SIZE];
 char *copy, *entry, *save = NULL, *safe;
 int found = 0;

 if (!have || !p->path_skips_workspace)
  return 0;
 if (!workspace && !getcwd(here, sizeof here))
  return 0;
 if (contain_real(workspace ? workspace : here, root, sizeof root) < 0)
  return 0;
 safe = wpe_contain_path_make(p, have, root);
 if (safe && (copy = contain_resolve_for(p, name, safe, root)) != NULL) {
  free(copy);
  free(safe);
  return 0;
 }
 free(safe);
 copy = strdup(have);
 for (entry = copy ? strtok_r(copy, ":", &save) : NULL; entry && !found;
      entry = strtok_r(NULL, ":", &save)) {
  if (entry[0] != '/')
   continue;
  if (contain_real(entry, real, sizeof real) < 0 ||
      wpe_path_join(cand, sizeof cand, real, name) < 0)
   continue;
  if (contain_inside(real, root) && contain_is_runnable(cand)) {
   if (contain_profile_is_editor_git(p))
    contain_note_make(name, real, CONTAIN_HOME_LOOSE, buf, n);     /* whatever holds a command: its rule asks no more */
   else if (contain_path_entry_ok(p, entry, root))
    contain_note_make_loose(p, name, real, cand, root, buf, n);
   else
    contain_note_make(name, real, contain_home_keeps(p, cand, root), buf, n);
   found = 1;
  }
 }
 free(copy);
 return found;
}

/* ---- limits --------------------------------------------------------------- */

/**
 * contain_size_shift - How far a size unit shifts a count.
 * @unit: 'k', 'm' or 'g' in either case.
 * Return: 10, 20 or 30; 0 for any other letter.
 */
static int contain_size_shift(int unit)
{
 switch (tolower(unit)) {
 case 'k': return 10;
 case 'm': return 20;
 case 'g': return 30;
 default:  return 0;
 }
}

/**
 * wpe_contain_fsize_from_text - Read a file-size limit.
 * @text: digits with an optional K, M or G (powers of 1024); @ok: receives 1
 * when the text was one.
 * Return: the bytes (0 = no limit); the default when the text is not a size.
 */
unsigned long long wpe_contain_fsize_from_text(const char *text, int *ok)
{
 char *end;
 unsigned long long v;
 int shift;

 if (ok)
  *ok = 0;
 if (!text || !isdigit((unsigned char)*text))
  return WPE_CONTAIN_FSIZE_DEFAULT;
 v = strtoull(text, &end, 10);
 shift = contain_size_shift(*end);
 if (shift) {
  v <<= shift;
  end++;
 }
 if (*end)
  return WPE_CONTAIN_FSIZE_DEFAULT;
 if (ok)
  *ok = 1;
 return v;
}

/** contain_fsize_in_force - The file-size limit: XWPE_AI_CONTAIN_FSIZE, else the default. */
static unsigned long long contain_fsize_in_force(void)
{
 return wpe_contain_fsize_from_text(getenv(WPE_CONTAIN_ENV_FSIZE), NULL);
}

/**
 * contain_path_set - Copy a path where the source is known to fit, or leave
 * the destination empty when it does not.
 * @out, @n: the destination; @src: the path.
 *
 * For the places a path read from a file or from realpath goes into a buffer
 * of the same size: nothing is ever cut, and a path that does not fit is no
 * path (the caller then finds nothing there, and binds nothing).
 */
static void contain_path_set(char *out, size_t n, const char *src)
{
 if (wpe_path_copy(out, n, src) != 0 && n)
  out[0] = '\0';
}

/* ---- lists of paths --------------------------------------------------------- */

#define CONTAIN_LIST_FIRST_ROOM 8   /* the first allocation of a list, then it doubles */

/** wpe_contain_list_free - Free a list and what it holds. */
void wpe_contain_list_free(WpeContainList *l)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  free(l->v[i]);
 free(l->v);
 memset(l, 0, sizeof *l);
}

/**
 * wpe_contain_list_add - Add a path to a list unless it is there.
 * @l: the list; @path: copied.
 * Return: 0, or -1 out of memory.
 */
int wpe_contain_list_add(WpeContainList *l, const char *path)
{
 char *copy, **bigger;
 size_t i, room;

 for (i = 0; i < l->n; i++)
  if (strcmp(l->v[i], path) == 0)
   return 0;
 if (l->n == l->cap) {
  room = l->cap ? l->cap * 2 : CONTAIN_LIST_FIRST_ROOM;
  bigger = realloc(l->v, room * sizeof *l->v);
  if (!bigger)
   return -1;
  l->v = bigger;
  l->cap = room;
 }
 copy = strdup(path);
 if (!copy)
  return -1;
 l->v[l->n++] = copy;
 return 0;
}

/** contain_list_push - Add a path even when it is already there (a list kept in step with another). */
static int contain_list_push(WpeContainList *l, const char *path)
{
 char *copy, **bigger;
 size_t room;

 if (l->n == l->cap) {
  room = l->cap ? l->cap * 2 : CONTAIN_LIST_FIRST_ROOM;
  bigger = realloc(l->v, room * sizeof *l->v);
  if (!bigger)
   return -1;
  l->v = bigger;
  l->cap = room;
 }
 copy = strdup(path);
 if (!copy)
  return -1;
 l->v[l->n++] = copy;
 return 0;
}

/** wpe_contain_view_free - Free every list of a view. */
void wpe_contain_view_free(WpeContainView *v)
{
 wpe_hold_close(v->hold);
 v->hold = NULL;
 wpe_contain_list_free(&v->system);
 wpe_contain_list_free(&v->roots);
 wpe_contain_list_free(&v->grants);
 wpe_contain_list_free(&v->rw);
 wpe_contain_list_free(&v->ro);
 wpe_contain_list_free(&v->overlays);
 wpe_contain_list_free(&v->caches);
 wpe_contain_list_free(&v->cache_uppers);
 wpe_contain_list_free(&v->cache_works);
 wpe_contain_list_free(&v->overlay_uppers);
 wpe_contain_list_free(&v->overlay_works);
 wpe_contain_list_free(&v->sockets);
 wpe_contain_list_free(&v->pins);
 wpe_contain_list_free(&v->mask_dirs);
 wpe_contain_list_free(&v->mask_files);
 wpe_contain_list_free(&v->sinks);
 wpe_contain_list_free(&v->swap_src);
 wpe_contain_list_free(&v->swap_dst);
 wpe_contain_list_free(&v->mask_probe);
 wpe_contain_list_free(&v->gate_homes);
 wpe_contain_list_free(&v->gate_bases);
 wpe_contain_list_free(&v->gate_refused);
 wpe_contain_list_free(&v->names);
 wpe_contain_list_free(&v->name_reals);
 wpe_contain_list_free(&v->name_dirs);
 wpe_contain_list_free(&v->links);
 wpe_contain_list_free(&v->link_targets);
 wpe_contain_list_free(&v->rooms_ro);
 wpe_contain_list_free(&v->protect);
 wpe_contain_list_free(&v->additive_ro);
 wpe_contain_list_free(&v->additive_rw);
 wpe_contain_list_free(&v->additive_roots);
 wpe_contain_list_free(&v->hidden);
 wpe_contain_list_free(&v->credential_listed);
 wpe_contain_list_free(&v->links_unshown);
 wpe_contain_list_free(&v->links_unshown_from);
 contain_reach_free(v);
}

/* ---- what the assistant tells this file ---------------------------------------- */

static WpeContainGrantsFn contain_grants_fn;
static char contain_state[WPE_PATH_SIZE];      /* the editor's own state folder: the saved conversations */
static int contain_journals_replayed;          /* the journals left by dead editors were looked at, for this state folder */
static char *contain_read_folders;             /* AIContainRead */
static char *contain_host_read_folders;        /* AIHostRead */
static char *contain_host_write_folders;       /* AIHostWrite */
static WpeContainList contain_facts_files;     /* the user's git config files, shown to a git-facts run */
static char contain_facts_also[WPE_PATH_SIZE]; /* one further file an include names, shown to a git-facts run */

/** wpe_contain_grants_set - Where the folders the user granted for reading come from. */
void wpe_contain_grants_set(WpeContainGrantsFn fn)
{
 contain_grants_fn = fn;
}

/** wpe_contain_root_set - The folder the checkpoint and the review work in. */
void wpe_contain_root_set(const char *dir)
{
 if (!dir || wpe_path_copy(contain_root, sizeof contain_root, dir) != 0)
  contain_root[0] = '\0';
}

/** wpe_contain_facts_files_set - See we_contain.h. */
void wpe_contain_facts_files_set(const char *const *files, size_t n)
{
 size_t i;

 wpe_contain_list_free(&contain_facts_files);
 for (i = 0; files && i < n; i++)
  if (files[i][0] == '/' && wpe_contain_list_add(&contain_facts_files, files[i]) != 0)
   break;                  /* out of memory: the run is shown fewer files, and its answer says less */
}

/** wpe_contain_facts_file_also - See we_contain.h. */
void wpe_contain_facts_file_also(const char *file)
{
 if (!file || wpe_path_copy(contain_facts_also, sizeof contain_facts_also, file) != 0)
  contain_facts_also[0] = '\0';
}

/** wpe_contain_facts_file_shown - See we_contain.h. */
int wpe_contain_facts_file_shown(const char *file)
{
 size_t i;

 for (i = 0; i < contain_facts_files.n; i++)
  if (strcmp(contain_facts_files.v[i], file) == 0)
   return 1;
 return 0;
}

/**
 * wpe_contain_state_set - The editor's own state folder, which no sandbox shows.
 * @dir: the folder the state owner judged (the saved conversations are in it),
 * or NULL when there is none.  Given here because the one resolver of that
 * folder is the editor's write owner, which this file does not link.
 */
void wpe_contain_state_set(const char *dir)
{
 char before[WPE_PATH_SIZE];

 if (wpe_path_copy(before, sizeof before, contain_state) != 0)
  before[0] = '\0';
 if (!dir || wpe_path_copy(contain_state, sizeof contain_state, dir) != 0)
  contain_state[0] = '\0';
 if (strcmp(before, contain_state) != 0)
  contain_journals_replayed = 0;       /* another state folder: its journals have not been looked at */
}

/** wpe_contain_read_set - AIContainRead: folders every sandbox shows read-only. */
void wpe_contain_read_set(const char *folders)
{
 contain_names_replace(&contain_read_folders, folders);
}

/** wpe_contain_read_file - What the file said for AIContainRead, for saving. */
const char *wpe_contain_read_file(void)
{
 return contain_read_folders;
}

/** wpe_contain_host_read_set - AIHostRead: folders the user's own hosted command may read. */
void wpe_contain_host_read_set(const char *folders)
{
 contain_names_replace(&contain_host_read_folders, folders);
}

/** wpe_contain_host_read_file - What the file said for AIHostRead, for saving. */
const char *wpe_contain_host_read_file(void)
{
 return contain_host_read_folders;
}

/** wpe_contain_host_write_set - AIHostWrite: folders the user's own hosted command may read and write. */
void wpe_contain_host_write_set(const char *folders)
{
 contain_names_replace(&contain_host_write_folders, folders);
}

/** wpe_contain_host_write_file - What the file said for AIHostWrite, for saving. */
const char *wpe_contain_host_write_file(void)
{
 return contain_host_write_folders;
}

/* ---- the sandbox's argument vector -------------------------------------------- */

/* The folders of the system every sandbox shows read-only, when they exist
   (/bin and /lib are links on a merged-/usr system, and are bound as what
   they lead to).  Nothing else of the system is there: no /srv, /mnt, /media,
   /data, /home of the other users, /root. */
static const char *const contain_system_folders[] = {
 "/usr", "/etc", "/opt", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/libx32",
 "/nix/store", "/gnu/store", NULL
};

/* What a sandbox is made of, in the words of bubblewrap's options. */
#define CONTAIN_BW_USER     "--unshare-user"
#define CONTAIN_BW_PID      "--unshare-pid"
#define CONTAIN_BW_IPC      "--unshare-ipc"
#define CONTAIN_BW_UTS      "--unshare-uts"
#define CONTAIN_BW_NET      "--unshare-net"
#define CONTAIN_BW_SESSION  "--new-session"
#define CONTAIN_BW_DIE      "--die-with-parent"
#define CONTAIN_BW_AS_PID1  "--as-pid-1"
#define CONTAIN_BW_BIND     "--bind"
#define CONTAIN_BW_RO       "--ro-bind"
#define CONTAIN_BW_DEV_BIND "--dev-bind"
#define CONTAIN_BW_TMPFS    "--tmpfs"
#define CONTAIN_BW_DIR      "--dir"
#define CONTAIN_BW_OV_SRC   "--overlay-src"
#define CONTAIN_BW_OVERLAY  "--overlay"
#define CONTAIN_BW_OV_TMP   "--tmp-overlay"     /* the layer lies in the sandbox's own memory */
#define CONTAIN_BW_DEV      "--dev"
#define CONTAIN_BW_PROC     "--proc"
#define CONTAIN_BW_SYMLINK  "--symlink"
#define CONTAIN_BW_CHDIR    "--chdir"
#define CONTAIN_BW_CAPS     "--cap-drop"
#define CONTAIN_BW_END      "--"
#define CONTAIN_NULL_DEVICE "/dev/null"
#define CONTAIN_IP_NAME     "ip"
#define CONTAIN_SHELL       WPE_STARTPLAN_SHELL

/* pasta's options: its own addresses (a documentation range no real network
   uses, so no real host or LAN address is on-link inside), IPv4 only, no
   mapping of the host's loopback or gateway into the namespace, no forwarded
   ports (the one port of an endpoint is added after these: -T <port>). */
static const char *const contain_pasta_flags[] = {
 "--config-net", "--quiet", "--foreground", "--no-map-gw",
 "--map-host-loopback", "none", "--map-guest-addr", "none", "-4",
 "-a", "192.0.2.2", "-n", "24", "-g", "192.0.2.1",
 "-t", "none", "-u", "none", "-U", "none", NULL
};
/* A command asks its names of one address inside pasta's own link, forwarded to the host's first IPv4
   resolver wherever that is.  The address lies beside the guest (192.0.2.2) and the gateway (192.0.2.1),
   on-link and in no refused range, so the routes never judge it.  This is the one exception to "no
   mapping of the host": two ports (53 and 853) of the resolver's address, and nothing else; -T, -U,
   --map-host-loopback and --no-map-gw above stay as they are.  The option words and their order are one
   fact: `--dns none` after `--dns-host` switches the forward off (measured), so it comes first. */
#define CONTAIN_DNS_ADDR        "192.0.2.3"
/* What a decision says when names are not given: the reason, as the report and the pane word it. */
#define CONTAIN_DNS_WHY_NO_FILE   "no resolver file"
#define CONTAIN_DNS_WHY_OLD_PASTA "this pasta cannot forward names"
#define CONTAIN_DNS_WHY_NO_SERVER "no IPv4 name server"
#define CONTAIN_DNS_WHY_NO_PLACE  "no place for the resolver file"
#define CONTAIN_DNS_WHY_LINK      "the resolver file ends where the sandbox cannot put its own"
#define CONTAIN_DNS_WHY_WRITABLE  "the resolver file lies where a command can write"
#define CONTAIN_DNS_OPT_NONE    "--dns"
#define CONTAIN_DNS_OPT_FORWARD "--dns-forward"
#define CONTAIN_DNS_OPT_HOST    "--dns-host"
#define CONTAIN_PASTA_OUT_PORTS "-T"    /* ports of the namespace's loopback that reach the host's loopback */
#define CONTAIN_PASTA_NO_PORT   "none"
#define CONTAIN_ROUTE_DEFAULT   "default"
#define CONTAIN_PORT_TEXT       8        /* a port number as text, with its end */
#define CONTAIN_PORT_MAX        65535

/* The ranges nothing inside the open network may reach whatever this machine
   is: this host's own (0/8, loopback), the private ranges, carrier-grade NAT,
   link-local (the cloud metadata address is here), the benchmarking range,
   multicast and the reserved block.  The machine's own addresses, networks and
   routes are added to them (contain_refused_table). */
static const char *const contain_refused_v4[] = {
 "0.0.0.0/8", "10.0.0.0/8", "100.64.0.0/10", "127.0.0.0/8", "169.254.0.0/16",
 "172.16.0.0/12", "192.0.0.0/24", "192.168.0.0/16", "198.18.0.0/15",
 "224.0.0.0/4", "240.0.0.0/4", NULL
};
/* The same for IPv6: unique-local (the cloud metadata address fd00:ec2::254 is
   here), link-local, the old site-local range, multicast, IPv4-mapped, 6to4,
   Teredo and the local-use NAT64 block.  The NAT64 prefix that carries IPv4
   (64:ff9b::/96) is refused range by range, from the IPv4 table. */
static const char *const contain_refused_v6[] = {
 "fc00::/7", "fe80::/10", "fec0::/10", "ff00::/8", "::ffff:0:0/96", "2002::/16",
 "2001::/32", "64:ff9b:1::/48", NULL
};
/* The well-known NAT64 prefix: an IPv4 address behind it is reached through a translator. */
static const char contain_nat64_prefix[] = "64:ff9b::";
#define CONTAIN_NAT64_V4_AT    12            /* the byte where the IPv4 address starts inside it */
#define CONTAIN_NAT64_BASE_BITS 96
#define CONTAIN_WIDE_PLEN_V4    8             /* a network shorter than this is a default route in two halves, not a network */
#define CONTAIN_WIDE_PLEN_V6    16
#define CONTAIN_TABLE_MAX       256           /* prefixes the table holds; more is a start that fails, never a shorter table */
/* One sh -c argument is at most 128 KiB; the script stays well under it. */
#define CONTAIN_SCRIPT_MAX      (100 * 1024)
#define CONTAIN_PREFIX_TEXT     56            /* "address/length" of either family, with its end */

/* A vector under construction (unlike a WpeContainList it keeps repeats: an option appears many times). */
typedef struct {
 char **v;
 size_t n, cap;
} ContainVec;

/** contain_vec_add - Append a copy of @word; -1 out of memory. */
static int contain_vec_add(ContainVec *a, const char *word)
{
 char *copy, **bigger;
 size_t room;

 if (a->n + 2 > a->cap) {
  room = a->cap ? a->cap * 2 : 64;
  bigger = realloc(a->v, room * sizeof *a->v);
  if (!bigger)
   return -1;
  a->v = bigger;
  a->cap = room;
 }
 copy = strdup(word);
 if (!copy)
  return -1;
 a->v[a->n++] = copy;
 a->v[a->n] = NULL;
 return 0;
}

/** contain_vec_add2 - Append an option and its one argument. */
static int contain_vec_add2(ContainVec *a, const char *opt, const char *arg)
{
 return contain_vec_add(a, opt) || contain_vec_add(a, arg);
}

/** contain_vec_add3 - Append an option and its two arguments (a bind's source and place). */
static int contain_vec_add3(ContainVec *a, const char *opt, const char *x, const char *y)
{
 return contain_vec_add(a, opt) || contain_vec_add(a, x) || contain_vec_add(a, y);
}

/** contain_vec_add_each - Append @opt @path @path for every path of @l (a bind at its own place). */
static int contain_vec_add_each(ContainVec *a, const char *opt, const WpeContainList *l)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (contain_vec_add3(a, opt, l->v[i], l->v[i]))
   return -1;
 return 0;
}

/**
 * contain_view_system - Show the system folders that exist on this machine.
 * @v: the view.
 * Return: 0, or -1 out of memory.
 */
static int contain_view_system(WpeContainView *v)
{
 struct stat st;
 int i;

 for (i = 0; contain_system_folders[i]; i++)
  if (stat(contain_system_folders[i], &st) == 0 &&
      wpe_contain_list_add(&v->system, contain_system_folders[i]) != 0)
   return -1;
 return 0;
}

/** contain_argv_ids - The user's own numbers inside, stated and not left to a default. */
static int contain_argv_ids(ContainVec *a)
{
 char uid[24], gid[24];

 if (WPE_FMT_WHOLE(uid, "%u", (unsigned)getuid()) != WPE_FMT_OK ||
     WPE_FMT_WHOLE(gid, "%u", (unsigned)getgid()) != WPE_FMT_OK)
  return -1;
 return contain_vec_add2(a, "--uid", uid) || contain_vec_add2(a, "--gid", gid);
}

/** contain_argv_flags - The namespaces and the rest of what bwrap is asked for first. */
static int contain_argv_flags(ContainVec *a, const WpeContainView *v)
{
 if (contain_vec_add(a, CONTAIN_BW_USER) || contain_vec_add(a, CONTAIN_BW_PID) ||
     contain_vec_add(a, CONTAIN_BW_IPC) || contain_vec_add(a, CONTAIN_BW_UTS))
  return -1;
 if (v->net == WPE_CONTAIN_NET_OFF && contain_vec_add(a, CONTAIN_BW_NET))
  return -1;
 if (contain_vec_add(a, CONTAIN_BW_SESSION) || contain_vec_add(a, CONTAIN_BW_DIE) ||
     contain_vec_add2(a, CONTAIN_BW_CAPS, "ALL"))
  return -1;
 if (contain_argv_ids(a))
  return -1;
 if (v->as_pid1 && contain_vec_add(a, CONTAIN_BW_AS_PID1))
  return -1;
 return 0;
}

/**
 * contain_argv_dns_bind - Show the command the resolver file the editor made, over the system's own.
 * @a: the vector; @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: /etc/resolv.conf inside a command with the network open is the one line that
 * names the forwarded address (or no server at all), never the system's file with its servers and the
 * search list of the user's networks.  Bound after every place, so none can cover it (a folder the user
 * listed that holds /etc, a workspace the link leads into), and before the masks, which stay last.
 */
static int contain_argv_dns_bind(ContainVec *a, const WpeContainView *v)
{
 if (v->user_resolver[0])
  return contain_vec_add3(a, CONTAIN_BW_RO, v->user_resolver, v->user_resolver);
 if (v->net != WPE_CONTAIN_NET_OPEN || !v->dns.file[0] || !v->dns.target[0])
  return 0;
 return contain_vec_add3(a, CONTAIN_BW_RO, v->dns.file, v->dns.target);
}

/** contain_argv_system - The system, a minimal /dev and /proc of its own, and empty /tmp, /var/tmp and /run. */
static int contain_argv_system(ContainVec *a, const WpeContainView *v)
{
 if (contain_vec_add_each(a, CONTAIN_BW_RO, &v->system))
  return -1;
 if (contain_vec_add2(a, CONTAIN_BW_DEV, "/dev") || contain_vec_add2(a, CONTAIN_BW_PROC, "/proc"))
  return -1;
 if (contain_vec_add2(a, CONTAIN_BW_TMPFS, "/tmp") ||
     contain_vec_add2(a, CONTAIN_BW_TMPFS, "/var/tmp") ||
     contain_vec_add2(a, CONTAIN_BW_TMPFS, "/run"))
  return -1;
 return contain_vec_add3(a, CONTAIN_BW_SYMLINK, "../run", "/var/run");
}

/**
 * contain_swap_inner - The name at @dst of the place @inner, which lies strictly inside the swapped @src.
 * @dst: where @src is shown; @out, @n: receive it.  Return: 1 when @inner is inside @src, else 0.
 */
static int contain_swap_inner(const char *src, const char *dst, const char *inner, char *out, size_t n)
{
 size_t len = strlen(src);

 if (!contain_inside(inner, src) || strcmp(inner, src) == 0)
  return 0;
 if (len == 1 && src[0] == '/')
  len = 0;                                   /* "/" is not followed by a slash of its own */
 (void)wpe_fmt_shown(out, n, "%s%s", dst, inner + len);
 return 1;
}

/** contain_swap_holds - Does the folder @src lie at or inside one place of @l? */
static int contain_swap_holds(const WpeContainList *l, const char *src)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (contain_inside(src, l->v[i]))
   return 1;
 return 0;
}

/**
 * contain_swap_bind - The one bind that has two names: a swap's folder @src, shown at @dst.
 * @a: the vector; @opt: the bind option (read-write or read-only); @src, @dst: the folder and where it is shown.
 * Return: 0, or -1 out of memory.
 *
 * Only a swap binds a folder at a name that is not its own; contain_argv_swap and contain_argv_swap_masks call
 * this, and lay the masks and the read-only places inside @src again at @dst, so the second name shows no more
 * than the first.
 */
static int contain_swap_bind(ContainVec *a, const char *opt, const char *src, const char *dst)
{
 return contain_vec_add3(a, opt, src, dst);
}

/**
 * contain_argv_swap_masks - Lay again, at the name a swap gives, every mask and read-only place inside its source.
 * @a: the vector; @v: the view; @src, @dst: the swap.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a folder shown through a swap is as closed as the same folder at its own place.  The
 * credentials of a home, the pinned git folders and a --mask inside the source are hidden or read-only at the
 * new name too.
 */
static int contain_argv_swap_masks(ContainVec *a, const WpeContainView *v, const char *src, const char *dst)
{
 char there[WPE_PATH_SIZE];
 const WpeContainList *ro[2] = { &v->ro, &v->grants };
 size_t i, k;

 for (i = 0; i < v->mask_dirs.n; i++)
  if (contain_swap_inner(src, dst, v->mask_dirs.v[i], there, sizeof there) &&
      contain_vec_add2(a, CONTAIN_BW_TMPFS, there))
   return -1;
 for (i = 0; i < v->mask_files.n; i++)
  if (contain_swap_inner(src, dst, v->mask_files.v[i], there, sizeof there) &&
      contain_vec_add3(a, CONTAIN_BW_DEV_BIND, CONTAIN_NULL_DEVICE, there))
   return -1;
 for (k = 0; k < 2; k++)
  for (i = 0; i < ro[k]->n; i++)
   if (contain_swap_inner(src, dst, ro[k]->v[i], there, sizeof there) &&
       contain_swap_bind(a, CONTAIN_BW_RO, ro[k]->v[i], there))
    return -1;
 return 0;
}

/**
 * contain_argv_swap - Show the folder @src at @dst as the view shows it at its own place.
 * @a: the vector; @v: the view; @src, @dst: the swap.  Return: 0, or -1 out of memory.
 *
 * A source the view hides is hidden at @dst; one it shows read-only is read-only there; what is hidden or
 * read-only inside it is laid again, after the swap.
 */
static int contain_argv_swap(ContainVec *a, const WpeContainView *v, const char *src, const char *dst)
{
 if (contain_swap_holds(&v->mask_dirs, src))
  return contain_vec_add2(a, CONTAIN_BW_TMPFS, dst);
 if (contain_swap_holds(&v->ro, src) || contain_swap_holds(&v->grants, src)) {
  if (contain_swap_bind(a, CONTAIN_BW_RO, src, dst))
   return -1;
 } else if (contain_swap_bind(a, CONTAIN_BW_BIND, src, dst))
  return -1;
 return contain_argv_swap_masks(a, v, src, dst);
}

/**
 * contain_argv_masks - Hide what the table hides, over everything bound before, then lay a lane's own sinks and swaps.
 *
 * A hidden file and a sink (--discard FILE) are the null device shown at the file: it takes writes and drops them,
 * and reads end at once; the device bind is the only one that may be opened (a plain bind is mounted nodev, and a
 * tool that finds its settings there and cannot open them, as yarn with ~/.yarnrc.yml, fails).  A swap (--swap
 * SRC:DST) shows SRC read-write at DST, where the program keeps its own state.  Both come after the masks, so a
 * mask never hides what the lane asked for by name.
 */
static int contain_argv_masks(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->mask_dirs.n; i++)
  if (contain_vec_add2(a, CONTAIN_BW_TMPFS, v->mask_dirs.v[i]))
   return -1;
 for (i = 0; i < v->mask_files.n; i++)
  if (contain_vec_add3(a, CONTAIN_BW_DEV_BIND, CONTAIN_NULL_DEVICE, v->mask_files.v[i]))
   return -1;
 for (i = 0; i < v->sinks.n; i++)
  if (contain_vec_add3(a, CONTAIN_BW_DEV_BIND, CONTAIN_NULL_DEVICE, v->sinks.v[i]))
   return -1;
 for (i = 0; i < v->swap_dst.n && i < v->swap_src.n; i++)
  if (contain_argv_swap(a, v, v->swap_src.v[i], v->swap_dst.v[i]))
   return -1;
 return 0;
}

/* One place of the view as it will be bound: its option and its depth. */
typedef struct { const char *opt; const char *path; int depth; int order; } ContainBind;

/** contain_bind_find - The index of @path among the binds so far, or -1. */
static long contain_bind_find(const ContainBind *b, size_t n, const char *path)
{
 size_t i;

 for (i = 0; i < n; i++)
  if (strcmp(b[i].path, path) == 0)
   return (long)i;
 return -1;
}

/** contain_bind_take - Keep @path once: a read-only mention wins over a writable one. */
static int contain_bind_take(ContainBind *b, size_t *n, const char *opt, const char *path)
{
 long at = contain_bind_find(b, *n, path);

 if (at >= 0) {
  if (strcmp(opt, CONTAIN_BW_RO) == 0)
   b[at].opt = opt;
  return 0;
 }
 b[*n].opt = opt;
 b[*n].path = path;
 b[*n].depth = contain_components(path);
 b[*n].order = (int)*n;
 (*n)++;
 return 0;
}

/** contain_bind_before - Order of binds: parents before what lies inside them, else as listed. */
static int contain_bind_before(const ContainBind *x, const ContainBind *y)
{
 return x->depth != y->depth ? x->depth < y->depth : x->order < y->order;
}

/** contain_chain_above - The deepest place of @list strictly above @path, kept in @best when deeper than it. */
static void contain_chain_above(const WpeContainList *list, const char *path, const char **best)
{
 size_t i;

 for (i = 0; i < list->n; i++)
  if (strcmp(list->v[i], path) != 0 && contain_inside(path, list->v[i]) &&
      (!*best || strlen(list->v[i]) > strlen(*best)))
   *best = list->v[i];
}

/** contain_chain_has - Does @list hold exactly @path? */
static int contain_chain_has(const WpeContainList *list, const char *path)
{
 size_t i;

 for (i = 0; i < list->n; i++)
  if (strcmp(list->v[i], path) == 0)
   return 1;
 return 0;
}

/**
 * contain_chain_root - The writable place whose folders lead down to @place, or NULL.
 * @v: the view; @place: a place that is hidden, read-only or the helper's.
 *
 * The deepest place of the view that holds @place decides.  When it is
 * read-only, nothing on the way can be renamed and there is no chain.
 */
static const char *contain_chain_root(const WpeContainView *v, const char *place)
{
 const char *top = NULL, *low = NULL;

 contain_chain_above(&v->roots, place, &top);
 contain_chain_above(&v->rw, place, &top);
 contain_chain_above(&v->grants, place, &low);
 contain_chain_above(&v->ro, place, &low);
 if (!top || (low && strlen(low) > strlen(top)))
  return NULL;
 if (contain_chain_has(&v->grants, top) || contain_chain_has(&v->ro, top))
  return NULL;
 return top;
}

/** contain_chain_masked - Does a hidden folder hold @folder (so a bind of it would be covered)? */
static int contain_chain_masked(const WpeContainView *v, const char *folder)
{
 size_t i;

 for (i = 0; i < v->mask_dirs.n; i++)
  if (contain_inside(folder, v->mask_dirs.v[i]))
   return 1;
 return 0;
}

/**
 * contain_chain_add - Add each folder between @root and @place, not @root, not @place.
 * @chains: the list; @v: the view; @root: the writable place; @place: what lies inside it.
 * Return: 0, or -1 out of memory.
 */
static int contain_chain_add(WpeContainList *chains, const WpeContainView *v, const char *root, const char *place)
{
 char dir[WPE_PATH_SIZE], *slash;

 if (wpe_path_copy(dir, sizeof dir, place) != 0)
  return -1;
 for (;;) {
  slash = strrchr(dir, '/');
  if (!slash || slash == dir)
   return 0;
  *slash = '\0';
  if (strcmp(dir, root) == 0 || !contain_inside(dir, root))
   return 0;
  if (!contain_chain_masked(v, dir) && wpe_contain_list_add(chains, dir) != 0)
   return -1;
 }
}

/** contain_chain_place - Add the way down to @place when a writable place holds it. */
static int contain_chain_place(WpeContainList *chains, const WpeContainView *v, const char *place)
{
 const char *root = contain_chain_root(v, place);

 if (!root)
  return 0;
 return contain_chain_add(chains, v, root, place);
}

/**
 * wpe_contain_view_chains - Every folder on the way from a writable place down to a hidden or read-only place inside it.
 * @v: the view; @chains: an empty list that receives the folders (the caller frees it).
 *
 * What the user gets: a command that can write a folder cannot rename the
 * folder above a hidden credential place, and so cannot make the next start
 * show it.  The vector binds each of these folders onto itself, so a rename
 * of any of them is refused; a rename of a file into or out of one becomes a
 * copy.  The nested places are the masks (folders and files), the granted
 * folders, the read-only mentions and the helper's own file; when this
 * session runs a copy of the helper, the file the copy was made from is one
 * too (a later session reads the helper there, so the way down to it stays
 * held).  The view's pin lists these folders as binds too.
 * Return: 0, or -1 out of memory.
 */
int wpe_contain_view_chains(const WpeContainView *v, WpeContainList *chains)
{
 size_t i;

 for (i = 0; i < v->mask_dirs.n; i++)
  if (contain_chain_place(chains, v, v->mask_dirs.v[i]))
   return -1;
 for (i = 0; i < v->mask_files.n; i++)
  if (contain_chain_place(chains, v, v->mask_files.v[i]))
   return -1;
 for (i = 0; i < v->grants.n; i++)
  if (contain_chain_place(chains, v, v->grants.v[i]))
   return -1;
 for (i = 0; i < v->ro.n; i++)
  if (contain_chain_place(chains, v, v->ro.v[i]))
   return -1;
 if (v->helper && v->helper[0] && contain_chain_place(chains, v, v->helper))
  return -1;
 if (v->helper_found && contain_chain_place(chains, v, v->helper_found))
  return -1;
 return 0;
}

/**
 * contain_argv_binds - Bind every place once, parents first.
 *
 * A place bound twice shows through the second name what a mask hid at the
 * first, and a folder bound after something inside it covers it.  Every
 * place of the view is therefore listed once, with the read-only mention
 * winning, in order of depth.  The folders on the way to a hidden or
 * read-only place inside a writable one are bound onto themselves too, so
 * no command can rename them (wpe_contain_view_chains).
 * Return: 0, or -1 out of memory.
 */
static int contain_argv_binds(ContainVec *a, const WpeContainView *v)
{
 WpeContainList chains = { NULL, 0, 0 };
 size_t total, n = 0, i, k;
 ContainBind *b, tmp;
 int rc = 0;

 if (wpe_contain_view_chains(v, &chains) != 0) {
  wpe_contain_list_free(&chains);
  return -1;
 }
 total = v->roots.n + v->grants.n + v->rw.n + v->ro.n + chains.n;
 b = calloc(total ? total : 1, sizeof *b);
 if (!b) {
  wpe_contain_list_free(&chains);
  return -1;
 }
 for (i = 0; i < v->roots.n; i++)
  contain_bind_take(b, &n, CONTAIN_BW_BIND, v->roots.v[i]);
 for (i = 0; i < v->grants.n; i++)
  contain_bind_take(b, &n, CONTAIN_BW_RO, v->grants.v[i]);
 for (i = 0; i < v->rw.n; i++)
  contain_bind_take(b, &n, CONTAIN_BW_BIND, v->rw.v[i]);
 for (i = 0; i < v->ro.n; i++)
  contain_bind_take(b, &n, CONTAIN_BW_RO, v->ro.v[i]);
 for (i = 0; i < chains.n; i++)
  contain_bind_take(b, &n, CONTAIN_BW_BIND, chains.v[i]);
 for (i = 1; i < n; i++)
  for (k = i; k > 0 && contain_bind_before(&b[k], &b[k - 1]); k--) {
   tmp = b[k];
   b[k] = b[k - 1];
   b[k - 1] = tmp;
  }
 for (i = 0; i < n && rc == 0; i++)
  rc = contain_vec_add3(a, b[i].opt, b[i].path, b[i].path);
 free(b);
 wpe_contain_list_free(&chains);
 return rc;
}

/**
 * contain_argv_overlays - Show each overlaid folder as it is, with a private layer over it.
 * @a: the vector; @v: the view.
 *
 * What the user gets: a filter of theirs that stores its data beside the git
 * data (git-lfs does) can write there while the checkpoint runs, and nothing
 * of it reaches the real folder: the layer is dropped with the run.  After the
 * binds, so the folder it lies in is already shown.
 */
static int contain_argv_overlays(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 int broken = wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_WRAPPER) != 0;   /* a test: no source, so bubblewrap stops before the helper */

 for (i = 0; i < v->overlays.n && i < v->overlay_uppers.n && i < v->overlay_works.n; i++)
  if ((!broken && contain_vec_add2(a, CONTAIN_BW_OV_SRC, v->overlays.v[i])) ||
      contain_vec_add(a, CONTAIN_BW_OVERLAY) || contain_vec_add(a, v->overlay_uppers.v[i]) ||
      contain_vec_add(a, v->overlay_works.v[i]) || contain_vec_add(a, v->overlays.v[i]))
   return -1;
 return 0;
}

/**
 * contain_argv_cache - The words that show the @i-th cache of @v with its layer.
 * @a: the vector.  Return: 0, or -1 out of memory.
 */
static int contain_argv_cache(ContainVec *a, const WpeContainView *v, size_t i)
{
 const char *cache = v->caches.v[i];

 if (contain_vec_add2(a, CONTAIN_BW_OV_SRC, cache))
  return -1;
 if (i >= v->cache_uppers.n || i >= v->cache_works.n)
  return contain_vec_add2(a, CONTAIN_BW_OV_TMP, cache);
 return contain_vec_add(a, CONTAIN_BW_OVERLAY) || contain_vec_add(a, v->cache_uppers.v[i]) ||
        contain_vec_add(a, v->cache_works.v[i]) || contain_vec_add(a, cache) ? -1 : 0;
}

/**
 * contain_argv_caches - Show each cache of a build tool with a layer in memory over it.
 * @a: the vector; @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a build takes its locks and writes its index in the cache, and his own folder stays
 * as it was.  The layer is on no disk, so the end of a command does not wait for one to be written.  Where the
 * view names the session's layer, what a command downloads is there for the next one.
 */
static int contain_argv_caches(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->caches.n; i++)
  if (contain_argv_cache(a, v, i))
   return -1;
 return 0;
}

/**
 * contain_argv_names - The only emitter of a name: an empty folder for each one a ".." climbs, then a
 * link for each name that leads to a place bound at its real path.
 * @a: the vector; @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a name the command uses (through a link, with a "..", under the emptied home)
 * finds the folder where it really is, and never a second copy of it that a mask did not cover.  Made
 * after the binds and the masks, in both views.
 */
static int contain_argv_names(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->name_dirs.n; i++)
  if (contain_vec_add2(a, CONTAIN_BW_DIR, v->name_dirs.v[i]))
   return -1;
 for (i = 0; i < v->links.n && i < v->link_targets.n; i++)
  if (contain_vec_add3(a, CONTAIN_BW_SYMLINK, v->link_targets.v[i], v->links.v[i]))
   return -1;
 return 0;
}

/**
 * contain_argv_places - What the command is shown of the user's own files:
 * an empty home, then the workspace, the granted folders, the other places,
 * and last the masks.
 */
static int contain_argv_places(ContainVec *a, const WpeContainView *v)
{
 if (v->home[0] && contain_vec_add2(a, CONTAIN_BW_TMPFS, v->home))
  return -1;
 if (contain_argv_binds(a, v) || contain_argv_overlays(a, v) || contain_argv_caches(a, v))
  return -1;
 if (contain_vec_add_each(a, CONTAIN_BW_BIND, &v->sockets))
  return -1;
 if (contain_argv_dns_bind(a, v) || contain_argv_masks(a, v))
  return -1;
 return contain_argv_names(a, v);
}

/* ---- the helper's own restrictions, as options on its command line ----------------- */

#define CONTAIN_LOCK_DEV      "/dev"
#define CONTAIN_LOCK_PROC     "/proc"
#define CONTAIN_LOCK_RUN      "/run"
#define CONTAIN_LOCK_CAP_MAX  16

/* The scratch folders of a command in namespaces: its own tmpfs. */
static const char *const contain_lock_scratch[] = { "/tmp", "/var/tmp", NULL };

/* The device files a command without namespaces is given, each one a file: no
   terminal, no pseudo-terminal, no shared memory, no folder rule. */
static const char *const contain_lock_devices[] = {
 "/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom", NULL
};

/**
 * contain_lock_holds_mask - Does @place hold a path the view must hide?
 * @v: the view; @place: a place the command would be given.
 *
 * Landlock only adds: a folder it grants is granted whole, so a credential
 * folder inside it cannot be hidden the way a namespace hides it by putting an
 * empty folder over it.  The view lists only the masks that lie inside
 * something it shows.
 */
static int contain_lock_holds_mask(const WpeContainView *v, const char *place)
{
 size_t i;

 for (i = 0; i < v->mask_dirs.n; i++)
  if (contain_inside(v->mask_dirs.v[i], place))
   return 1;
 for (i = 0; i < v->mask_files.n; i++)
  if (contain_inside(v->mask_files.v[i], place))
   return 1;
 return 0;
}

/**
 * contain_lock_add_each - Append @opt and each path of @l to the helper's options.
 * @v: the view; @drop_masked: leave out a place that holds a path to hide.
 *
 * A place the command only reads is left out when it holds a hidden path and
 * there is no namespace to hide it: the toolchain folder that holds a
 * credentials file is then not shown, rather than shown with the credential.
 * Return: 0, or -1 out of memory.
 */
static int contain_lock_add_each(ContainVec *a, const WpeContainView *v, const char *opt,
                                 const WpeContainList *l, int drop_masked)
{
 size_t i;

 for (i = 0; i < l->n; i++) {
  if (drop_masked && contain_lock_holds_mask(v, l->v[i]))
   continue;
  if (contain_vec_add2(a, opt, l->v[i]))
   return -1;
 }
 return 0;
}

/** contain_lock_places_ro - The places the command may read and run programs from. */
static int contain_lock_places_ro(ContainVec *a, const WpeContainView *v)
{
 int host = v->lock == WPE_CONTAIN_LOCK_HOST;

 if (contain_lock_add_each(a, v, WPE_LOCK_OPT_RO, &v->system, host) ||
     contain_lock_add_each(a, v, WPE_LOCK_OPT_RO, &v->grants, host) ||
     contain_lock_add_each(a, v, WPE_LOCK_OPT_RO, &v->ro, host))
  return -1;
 if (host && contain_lock_add_each(a, v, WPE_LOCK_OPT_RO, &v->overlays, host))
  return -1;
 /* The resolver file the view binds is read where the system's link ends (WSL's /mnt/wsl/resolv.conf), a place
    no list above names: the one file is allowed, never its folder, so the names of the open network resolve. */
 if (v->net == WPE_CONTAIN_NET_OPEN && v->dns.file[0] && v->dns.target[0] &&
     contain_vec_add2(a, WPE_LOCK_OPT_RO, v->dns.target))
  return -1;
 return contain_vec_add2(a, WPE_LOCK_OPT_RO, CONTAIN_LOCK_PROC);
}

/**
 * contain_lock_add_scratch - The folders every command may use for scratch files.
 *
 * In namespaces, the command's own tmpfs.  Without them the host's /tmp is
 * not scratch but a place full of other programs' files of the same user
 * (ticket caches, the editor's own rooms): the command is given a folder of
 * its own that the editor made (v->scratch) and told about by TMPDIR, or none.
 */
static int contain_lock_add_scratch(ContainVec *a, const WpeContainView *v)
{
 int i;

 if (v->lock == WPE_CONTAIN_LOCK_HOST)
  return v->scratch[0] ? contain_vec_add2(a, WPE_LOCK_OPT_RW, v->scratch) : 0;
 for (i = 0; contain_lock_scratch[i]; i++)
  if (contain_vec_add2(a, WPE_LOCK_OPT_RW, contain_lock_scratch[i]))
   return -1;
 if (v->lock == WPE_CONTAIN_LOCK_NS && contain_vec_add2(a, WPE_LOCK_OPT_RW, CONTAIN_LOCK_RUN))
  return -1;
 return 0;
}

/**
 * contain_lock_add_writable - Append the places of @l the command may write,
 * except those the view also names read-only: as in the namespaces' binds, a
 * read-only mention wins over a writable one.
 * Return: 0, or -1 out of memory.
 */
static int contain_lock_add_writable(ContainVec *a, const WpeContainView *v, const WpeContainList *l)
{
 size_t i, k;
 int named_ro;

 for (i = 0; i < l->n; i++) {
  named_ro = 0;
  for (k = 0; k < v->grants.n; k++)
   if (strcmp(v->grants.v[k], l->v[i]) == 0)
    named_ro = 1;
  for (k = 0; k < v->ro.n; k++)
   if (strcmp(v->ro.v[k], l->v[i]) == 0)
    named_ro = 1;
  for (k = 0; k < v->additive_roots.n; k++)
   if (strcmp(v->additive_roots.v[k], l->v[i]) == 0)
    named_ro = 1;
  for (k = 0; k < v->protect.n; k++)
   if (contain_inside(l->v[i], v->protect.v[k]) ||
       (strcmp(l->v[i], v->protect.v[k]) != 0 && contain_inside(v->protect.v[k], l->v[i])))
    named_ro = 1;       /* a folder on the way to a protected place is opened entry by entry, never granted whole */
  if (!named_ro && contain_vec_add2(a, WPE_LOCK_OPT_RW, l->v[i]))
   return -1;
 }
 return 0;
}

/**
 * contain_lock_add_protected - The places that must stay unchanged inside a writable one,
 * and the entries of the folders that were opened up one by one (see contain_view_additive).
 * Return: 0, or -1 out of memory.
 */
static int contain_lock_add_protected(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 if (contain_lock_add_each(a, v, WPE_LOCK_OPT_RO, &v->additive_ro, 0) ||
     contain_lock_add_each(a, v, WPE_LOCK_OPT_PROTECT, &v->protect, 0))
  return -1;
 for (i = 0; i < v->additive_rw.n; i++)
  if (contain_vec_add2(a, WPE_LOCK_OPT_RW_ID, v->additive_rw.v[i]))
   return -1;
 return 0;
}

/**
 * contain_lock_add_devices - The few device files every command may use.
 *
 * Never the folder: /dev holds every terminal of the user (a command that can
 * write one types into it) and the host's shared memory, which is a place no
 * view names.  The command is given the files programs need and no more.
 */
static int contain_lock_add_devices(ContainVec *a)
{
 int i;

 for (i = 0; contain_lock_devices[i]; i++)
  if (contain_vec_add2(a, WPE_LOCK_OPT_RW, contain_lock_devices[i]))
   return -1;
 return 0;
}

/** contain_lock_places_rw - The places the command may write: the workspace and its own scratch. */
static int contain_lock_places_rw(ContainVec *a, const WpeContainView *v)
{
 if (contain_lock_add_writable(a, v, &v->roots) || contain_lock_add_writable(a, v, &v->rw) ||
     contain_lock_add_each(a, v, WPE_LOCK_OPT_RW, &v->sockets, 0))
  return -1;
 if (contain_lock_add_each(a, v, WPE_LOCK_OPT_RW, &v->sinks, 0) ||     /* a lane's sink and swapped folder: written */
     contain_lock_add_each(a, v, WPE_LOCK_OPT_RW, &v->swap_dst, 0))
  return -1;
 if (contain_lock_add_protected(a, v))
  return -1;
 if (v->lock == WPE_CONTAIN_LOCK_NS && (contain_lock_add_each(a, v, WPE_LOCK_OPT_RW, &v->overlays, 0) ||
                                        contain_lock_add_each(a, v, WPE_LOCK_OPT_RW, &v->caches, 0)))
  return -1;
 if (v->lock == WPE_CONTAIN_LOCK_NS && v->home[0] && contain_vec_add2(a, WPE_LOCK_OPT_RW, v->home))
  return -1;
 if (contain_lock_add_scratch(a, v))
  return -1;
 if (v->lock == WPE_CONTAIN_LOCK_HOST)
  return contain_lock_add_devices(a);
 return contain_vec_add2(a, WPE_LOCK_OPT_RW, CONTAIN_LOCK_DEV);
}

/**
 * contain_argv_lock - The restrictions the helper puts on itself, as its options.
 *
 * Built from the same view that decides what the namespaces show, so the
 * second layer allows exactly the places the first one does and a command
 * that gets past one meets the other.  Nothing when the view carries none.
 * Return: 0, or -1 out of memory.
 */
static int contain_argv_lock(ContainVec *a, const WpeContainView *v)
{
 char cap[CONTAIN_LOCK_CAP_MAX];

 if (v->lock == WPE_CONTAIN_LOCK_NONE)
  return 0;
 if (contain_vec_add(a, WPE_LOCK_OPT_FS) || contain_lock_places_ro(a, v) || contain_lock_places_rw(a, v))
  return -1;
 if (v->lock == WPE_CONTAIN_LOCK_HOST && contain_vec_add2(a, WPE_LOCK_OPT_STEP, WPE_LOCK_STEP_NOBWRAP))
  return -1;
 if (v->lock == WPE_CONTAIN_LOCK_HOST && getpid() == WPE_CONTAIN_INIT_PID && contain_vec_add(a, WPE_CONTAIN_OPT_PARENT_FIRST))
  return -1;
 if (v->lock_net_off && contain_vec_add(a, WPE_LOCK_OPT_NET_OFF))
  return -1;
 if (v->lock_no_unix && contain_vec_add(a, WPE_LOCK_OPT_NO_UNIX))
  return -1;
 if (v->lock_no_landlock && contain_vec_add(a, WPE_LOCK_OPT_NO_LANDLOCK))
  return -1;
 if (v->lock_no_filter && contain_vec_add(a, WPE_LOCK_OPT_NO_FILTER))
  return -1;
 if (v->lock_abi_cap > 0) {
  if (WPE_FMT_WHOLE(cap, "%d", v->lock_abi_cap) != WPE_FMT_OK)
   return -1;
  return contain_vec_add2(a, WPE_LOCK_OPT_ABI_MAX, cap);
 }
 return 0;
}

/**
 * contain_argv_streams - What the helper makes of the command's standard error,
 * and the seam's lines on its own stream.
 * @a: the vector; @v: the view.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: the result holds the command's output and nothing the
 * sandbox's programs say.  The one place the helper's stream options are named.
 */
static int contain_argv_streams(ContainVec *a, const WpeContainView *v)
{
 char count[CONTAIN_LOCK_CAP_MAX];

 if (v->streams == WPE_CONTAIN_STREAMS_OUT && contain_vec_add(a, WPE_CONTAIN_OPT_ERR_OUT))
  return -1;
 if (v->streams == WPE_CONTAIN_STREAMS_NULL && contain_vec_add(a, WPE_CONTAIN_OPT_ERR_NULL))
  return -1;
 if (v->streams == WPE_CONTAIN_STREAMS_OWN && contain_vec_add(a, WPE_CONTAIN_OPT_ERR_OWN))
  return -1;
 if (v->marks <= 0)
  return 0;
 if (WPE_FMT_WHOLE(count, "%ld", v->marks) != WPE_FMT_OK)
  return -1;
 return contain_vec_add2(a, WPE_CONTAIN_OPT_SAY_MARK, count);
}

/**
 * contain_pin_watched - Does the helper compare pin number @i of the view inside the sandbox?
 * @v: the view; @i: the index of a pin.
 * Return: 1 for a place the sandbox shows as it is, 0 for one that an overlay shows (the place itself
 * or one below it).
 *
 * What the user gets: a start is never refused for a folder whose identity cannot be read from inside.
 * Inside an overlay a folder has the overlay's device and not its own (measured), so the hooks' form,
 * which lays a private layer over the workspace and the git folders, would be refused every time.  An
 * overlaid place is still pinned by the editor, which refuses a link there, but its lower folder is not
 * held against a swap after the plan until the overlay's own watch lands.  The one question both the
 * helper's entries (contain_argv_same) and the plan's list (contain_plan_pins_keep) ask, so the number
 * the helper answers names the same place in both.
 */
static int contain_pin_watched(const WpeContainView *v, size_t i)
{
 const char *place = wpe_pin_entry_path(v->pins.v[i]);

 return place && !contain_under_any(&v->overlays, place) && !contain_under_any(&v->caches, place);
}

/**
 * contain_argv_same - The places the helper looks at inside the sandbox before it runs anything.
 * @a: the vector; @v: the view.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: the sandbox never runs a command in a view whose folder was replaced after the
 * plan.  One option for each watched pin of the view (contain_pin_watched), in the order of v->pins,
 * which is also the order the plan keeps them in (contain_plan_pins_keep), so the number the helper
 * answers names the same place.  The only function that writes the helper's --same entries.
 */
static int contain_argv_same(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->pins.n; i++)
  if (contain_pin_watched(v, i) && contain_vec_add2(a, WPE_CONTAIN_OPT_SAME, v->pins.v[i]))
   return -1;
 return 0;
}

/**
 * contain_argv_hold - Tell the helper to wait for the editor's order after its checks.
 * @a: the vector; @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: the start of an overlay is held (contain_hold_open) until the editor has read
 * its watch.  The only function that writes the helper's --hold.
 */
static int contain_argv_hold(ContainVec *a, const WpeContainView *v)
{
 if (!v->hold)
  return 0;
 return contain_vec_add(a, WPE_CONTAIN_OPT_HOLD);
}

/** contain_argv_layer_lock - Tell the helper to hold the lock of the session's layer this sandbox mounts. */
static int contain_argv_layer_lock(ContainVec *a, const WpeContainView *v)
{
 if (!v->layer_lock[0])
  return 0;
 return contain_vec_add2(a, WPE_CONTAIN_OPT_LAYER_LOCK, CONTAIN_LAYER_LOCK_INSIDE);
}

/**
 * contain_argv_helper - The helper and the restrictions it puts on itself, up to the command.
 * @a: the vector; @v: the view.
 *
 * What the user gets: in both steps, in namespaces and without bubblewrap, the helper checks the places
 * the plan pinned before it does anything else, and in the step without bubblewrap it makes its rules
 * on the very descriptors it compared.
 */
static int contain_argv_helper(ContainVec *a, const WpeContainView *v)
{
 return contain_vec_add(a, v->helper) || contain_vec_add(a, WPE_CONTAIN_HELPER_STAGE2) ||
        contain_argv_lock(a, v) || contain_argv_streams(a, v) || contain_argv_same(a, v) ||
        contain_argv_hold(a, v) || contain_argv_layer_lock(a, v) || contain_vec_add(a, WPE_CONTAIN_HELPER_SEP);
}

/* The last stage of a sandbox that has no helper (the namespace step without one): the shell that
   makes the command's standard error before it becomes the command, so what the programs before
   it write on descriptor 2 stays the sandbox's own stream. */
#define CONTAIN_SHELL_ERR_OUT  "exec \"$@\" 2>&1"
#define CONTAIN_SHELL_ERR_NULL "exec \"$@\" 2>/dev/null"
#define CONTAIN_SHELL_ERR_OWN  "printf '" WPE_CONTAIN_ERRORS_MARK_OCTAL "' >&2; exec \"$@\""

/** contain_shell_script - What the last shell does for the view's @streams. */
static const char *contain_shell_script(int streams)
{
 if (streams == WPE_CONTAIN_STREAMS_NULL)
  return CONTAIN_SHELL_ERR_NULL;
 if (streams == WPE_CONTAIN_STREAMS_OWN)
  return CONTAIN_SHELL_ERR_OWN;
 return CONTAIN_SHELL_ERR_OUT;
}

/**
 * contain_argv_shell_streams - The shell that gives the command its standard
 * error, for a sandbox with no helper.
 * @a: the vector; @v: the view.
 * Return: 0, or -1 out of memory.  Nothing is added for a view that asks no
 * parting or that has a helper (the helper does it).
 */
static int contain_argv_shell_streams(ContainVec *a, const WpeContainView *v)
{
 if (v->streams == WPE_CONTAIN_STREAMS_MERGED || (v->helper && v->helper[0]))
  return 0;
 return contain_vec_add(a, CONTAIN_SHELL) || contain_vec_add(a, "-c") ||
        contain_vec_add(a, contain_shell_script(v->streams)) || contain_vec_add(a, "sh");
}

/** contain_argv_command - The command's own words, last. */
static int contain_argv_command(ContainVec *a, char *const *program)
{
 size_t i;

 for (i = 0; program[i]; i++)
  if (contain_vec_add(a, program[i]))
   return -1;
 return 0;
}

/**
 * contain_argv_hosted_check - A hosted engine's first process inside the view: the helper that looks
 * at the places and becomes the engine.
 * @a: the vector; @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: what is mounted is what the engine will see.  The helper compares every place
 * the editor judged (--same) after bubblewrap has mounted them, so a folder swapped for a link
 * between the judgement and the mount ends the start with the folder named, and the engine never
 * runs.  It then execs the engine: the engine keeps its descriptors, environment and signals.
 */
static int contain_argv_hosted_check(ContainVec *a, const WpeContainView *v)
{
 return contain_vec_add(a, v->hosted_check) || contain_vec_add(a, WPE_CONTAIN_HELPER_STAGE2) ||
        contain_vec_add(a, WPE_CONTAIN_OPT_EXEC) ||
        (v->net == WPE_CONTAIN_NET_USER && contain_vec_add(a, WPE_CONTAIN_OPT_NO_ABSTRACT)) ||
        contain_argv_same(a, v) ||
        contain_vec_add(a, WPE_CONTAIN_HELPER_SEP);
}

/**
 * contain_lock_bind - Show the lock of the session's layer, the editor's own file @src, at the fixed
 * name the helper opens: the sandbox holds it, so no other sandbox mounts the layer meanwhile.
 */
static int contain_lock_bind(ContainVec *a, const char *src)
{
 return contain_vec_add3(a, CONTAIN_BW_RO, src, CONTAIN_LAYER_LOCK_INSIDE);
}

/** contain_argv_program - The helper as the sandbox's first process, then the command. */
static int contain_argv_program(ContainVec *a, const WpeContainView *v, char *const *program)
{
 if (v->helper && v->helper[0] && contain_vec_add3(a, CONTAIN_BW_RO, v->helper, v->helper))
  return -1;
 if (v->hosted_check && v->hosted_check[0] && contain_vec_add3(a, CONTAIN_BW_RO, v->hosted_check, v->hosted_check))
  return -1;
 if (v->layer_lock[0] && contain_lock_bind(a, v->layer_lock))
  return -1;
 if (v->chdir[0] && contain_vec_add2(a, CONTAIN_BW_CHDIR, v->chdir))
  return -1;
 if (contain_vec_add(a, CONTAIN_BW_END))
  return -1;
 if (v->helper && v->helper[0] && contain_argv_helper(a, v))
  return -1;
 if (v->hosted_check && v->hosted_check[0] && contain_argv_hosted_check(a, v))
  return -1;
 if (contain_argv_shell_streams(a, v))
  return -1;
 return contain_argv_command(a, program);
}

/**
 * wpe_contain_host_argv - The vector that runs @program under the helper alone,
 * with no namespace: the system without bubblewrap.
 * @v: the view, with its helper and lock set; @program: the command.
 *
 * The helper restricts itself to the view's places as the host has them, and
 * then runs the command.  It first opens each place the plan pinned and compares
 * it, and makes its rules on those descriptors, so a folder swapped for a link
 * after the plan is never granted.  The user gets the files, the network and the
 * sockets of the profile held on a system where the namespaces cannot be made.
 * Return: the NULL-terminated vector (wpe_contain_env_free's kind), NULL out of memory.
 */
char **wpe_contain_host_argv(const WpeContainView *v, char *const *program)
{
 ContainVec a = { NULL, 0, 0 };

 if (!v->helper || !v->helper[0] || contain_argv_helper(&a, v) || contain_argv_command(&a, program)) {
  wpe_contain_env_free(a.v);
  return NULL;
 }
 return a.v;
}

/**
 * contain_net_uses_pasta - Is @net a network pasta makes (the open one or the endpoint)?
 * @net: WPE_CONTAIN_NET_*.
 */
static int contain_net_uses_pasta(int net)
{
 return net == WPE_CONTAIN_NET_OPEN || net == WPE_CONTAIN_NET_ENDPOINT;
}

/* What a refused table or its script can fail with.  The first is memory; the others
   are a start that does not happen, each with its own sentence (contain_plan_refuse_net). */
#define CONTAIN_TABLE_OK      0
#define CONTAIN_TABLE_MEMORY  (-1)
#define CONTAIN_TABLE_FULL    (-2)    /* more prefixes than the table holds */
#define CONTAIN_TABLE_LINK    (-3)    /* a network of the machine is the range the sandbox's own link uses */
#define CONTAIN_TABLE_UNREAD  (-4)    /* the system would not say what the machine's network is */

/* What a refused prefix is, for the words that name it to the user. */
#define CONTAIN_REFUSED_MACHINE  0    /* an address of this machine */
#define CONTAIN_REFUSED_NETWORK  1    /* a network around it: on-link or routed */
#define CONTAIN_REFUSED_RESERVED 2    /* a range nobody may reach, whatever this machine is */

/* The range pasta gives the sandbox for its own link (flags above): never refused, or nothing could leave. */
static const unsigned char contain_link_addr[] = { 192, 0, 2, 0 };
#define CONTAIN_LINK_PLEN 24

/** One refused prefix and what it is. */
typedef struct {
 WpeNetPrefix prefix;
 int cls;                    /* CONTAIN_REFUSED_* */
} ContainRefused;

/** The table: every prefix the open network refuses, on the heap and never more than CONTAIN_TABLE_MAX. */
typedef struct {
 ContainRefused *v;
 size_t n;
} ContainTable;

/** contain_table_begin - Make room for a full table.  Return: 0, or CONTAIN_TABLE_MEMORY. */
static int contain_table_begin(ContainTable *t)
{
 t->n = 0;
 t->v = malloc(CONTAIN_TABLE_MAX * sizeof *t->v);
 return t->v ? CONTAIN_TABLE_OK : CONTAIN_TABLE_MEMORY;
}

/** contain_table_free - Free the table. */
static void contain_table_free(ContainTable *t)
{
 free(t->v);
 t->v = NULL;
 t->n = 0;
}

/** contain_in_link_range - Does @p share an address with the range the sandbox's own link uses? */
static int contain_in_link_range(const WpeNetPrefix *p)
{
 WpeNetPrefix link;

 memset(&link, 0, sizeof link);
 link.family = AF_INET;
 memcpy(link.addr, contain_link_addr, sizeof contain_link_addr);
 link.plen = CONTAIN_LINK_PLEN;
 return wpe_net_prefix_overlaps(&link, p);
}

/** contain_table_drop_covered - Remove the prefixes @wide already refuses, keeping the order of the rest. */
static void contain_table_drop_covered(ContainTable *t, const WpeNetPrefix *wide)
{
 size_t i, kept = 0;

 for (i = 0; i < t->n; i++)
  if (!wpe_net_prefix_covers(wide, &t->v[i].prefix))
   t->v[kept++] = t->v[i];
 t->n = kept;
}

/**
 * contain_table_add - Put one prefix in the table, once.
 * @t: the table; @p: the prefix; @cls: CONTAIN_REFUSED_*.
 *
 * A prefix that a wider one already in the table refuses (a container network inside 172.16/12,
 * a link-local /128 inside fe80::/10, the same prefix twice) takes no slot and no script line, so
 * a machine with hundreds of such networks still starts.  A prefix that is wider than some already
 * there takes their places.
 * Return: CONTAIN_TABLE_OK, CONTAIN_TABLE_LINK for a prefix inside the sandbox's own link,
 * CONTAIN_TABLE_FULL when there is no room for one more.
 */
static int contain_table_add(ContainTable *t, const WpeNetPrefix *p, int cls)
{
 size_t i;

 if (contain_in_link_range(p))
  return CONTAIN_TABLE_LINK;
 for (i = 0; i < t->n; i++)
  if (wpe_net_prefix_covers(&t->v[i].prefix, p))
   return CONTAIN_TABLE_OK;
 contain_table_drop_covered(t, p);
 if (t->n >= CONTAIN_TABLE_MAX)
  return CONTAIN_TABLE_FULL;
 t->v[t->n].prefix = *p;
 t->v[t->n].cls = cls;
 t->n++;
 return CONTAIN_TABLE_OK;
}

/** contain_prefix_is_wide - Is @p so short that it is half of a default route (OpenVPN's 0.0.0.0/1 and 128.0.0.0/1), not a network? */
static int contain_prefix_is_wide(const WpeNetPrefix *p)
{
 return p->plen < (p->family == AF_INET ? CONTAIN_WIDE_PLEN_V4 : CONTAIN_WIDE_PLEN_V6);
}

/**
 * contain_table_add_list - Put a list of the machine's prefixes in the table.
 * @t: the table; @l: the list; @cls: their class; @with_ipv6: take the IPv6 ones;
 * @skip_wide: leave out the prefixes contain_prefix_is_wide names.
 * Return: CONTAIN_TABLE_OK or the failure of contain_table_add.
 */
static int contain_table_add_list(ContainTable *t, const WpeNetList *l, int cls, int with_ipv6, int skip_wide)
{
 size_t i;
 int rc;

 for (i = 0; i < l->n; i++) {
  if (l->v[i].family == AF_INET6 && !with_ipv6)
   continue;
  if (skip_wide && contain_prefix_is_wide(&l->v[i]))
   continue;
  rc = contain_table_add(t, &l->v[i], cls);
  if (rc != CONTAIN_TABLE_OK)
   return rc;
 }
 return CONTAIN_TABLE_OK;
}

/**
 * contain_table_add_machine - The machine's own addresses, the networks they sit on and every other
 * route of its main table.
 * @t: the table; @f: what the machine is; @with_ipv6: take the IPv6 ones.
 *
 * What the user gets: a service bound to every address of the machine, a printer on the home
 * network, a company network a VPN routes to a tunnel whose own address is one host: none of them
 * is reachable from a hosted program, whether the network uses public or private addresses.
 */
static int contain_table_add_machine(ContainTable *t, const WpeNetFacts *f, int with_ipv6)
{
 int rc = contain_table_add_list(t, &f->addrs, CONTAIN_REFUSED_MACHINE, with_ipv6, 0);

 if (rc == CONTAIN_TABLE_OK)
  rc = contain_table_add_list(t, &f->nets, CONTAIN_REFUSED_NETWORK, with_ipv6, 1);
 if (rc == CONTAIN_TABLE_OK)
  rc = contain_table_add_list(t, &f->routes, CONTAIN_REFUSED_NETWORK, with_ipv6, 1);
 return rc;
}

/**
 * contain_table_add_fixed - The ranges that are refused whatever the machine is.
 * @t: the table; @with_ipv6: the IPv6 ranges too.
 */
static int contain_table_add_fixed(ContainTable *t, int with_ipv6)
{
 WpeNetPrefix p;
 size_t i;
 int rc;

 for (i = 0; contain_refused_v4[i]; i++) {
  if (wpe_net_prefix_parse(&p, contain_refused_v4[i]) != 0)
   return CONTAIN_TABLE_UNREAD;
  rc = contain_table_add(t, &p, CONTAIN_REFUSED_RESERVED);
  if (rc != CONTAIN_TABLE_OK)
   return rc;
 }
 for (i = 0; with_ipv6 && contain_refused_v6[i]; i++) {
  if (wpe_net_prefix_parse(&p, contain_refused_v6[i]) != 0)
   return CONTAIN_TABLE_UNREAD;
  rc = contain_table_add(t, &p, CONTAIN_REFUSED_RESERVED);
  if (rc != CONTAIN_TABLE_OK)
   return rc;
 }
 return CONTAIN_TABLE_OK;
}

/**
 * contain_table_add_nat64 - For every IPv4 prefix of the table, the same prefix behind the NAT64 translator.
 * @t: the table.
 *
 * A network with a translator reaches an IPv4 address through 64:ff9b::<address>; refused only
 * by its IPv4 form, the local network would be one prefix away.  The twins are made from the
 * IPv4 table, so the two cannot differ.
 */
static int contain_table_add_nat64(ContainTable *t)
{
 unsigned char base[WPE_NET_ADDR_BYTES];
 WpeNetPrefix twin;
 ContainRefused v4[CONTAIN_TABLE_MAX];     /* the IPv4 entries as they were: adding a twin may move the table's */
 size_t i, count = 0;
 int rc;

 if (inet_pton(AF_INET6, contain_nat64_prefix, base) != 1)
  return CONTAIN_TABLE_UNREAD;
 for (i = 0; i < t->n; i++)
  if (t->v[i].prefix.family == AF_INET)
   v4[count++] = t->v[i];
 for (i = 0; i < count; i++) {
  memset(&twin, 0, sizeof twin);
  twin.family = AF_INET6;
  memcpy(twin.addr, base, sizeof base);
  memcpy(twin.addr + CONTAIN_NAT64_V4_AT, v4[i].prefix.addr, sizeof(struct in_addr));
  twin.plen = CONTAIN_NAT64_BASE_BITS + v4[i].prefix.plen;
  rc = contain_table_add(t, &twin, v4[i].cls);
  if (rc != CONTAIN_TABLE_OK)
   return rc;
 }
 return CONTAIN_TABLE_OK;
}

/**
 * contain_refused_table - Every prefix a hosted program's open network must not reach.
 * @t: receives the table (begin it first, free it after); @f: what the machine is; @with_ipv6:
 * the sandbox has IPv6, so both families are listed.
 *
 * The one place the refused set is made, for the assistant's tool commands and the hosted programs
 * alike: the machine's own addresses, the networks they sit on, every route of the main table that
 * is not the default one, and the fixed ranges.  What does not fit is a failure and never a shorter
 * table, because a prefix left out is a network left reachable.
 * Return: CONTAIN_TABLE_OK or a failure.
 */
static int contain_refused_table(ContainTable *t, const WpeNetFacts *f, int with_ipv6)
{
 int rc = contain_table_add_fixed(t, with_ipv6);

 if (rc == CONTAIN_TABLE_OK)
  rc = contain_table_add_machine(t, f, with_ipv6);
 if (rc == CONTAIN_TABLE_OK && with_ipv6)
  rc = contain_table_add_nat64(t);
 return rc;
}

/**
 * contain_script_add_refused - One route line for each prefix of the table, each failing the start.
 * @text: the heap text being built; @t: the table.
 *
 * What the user gets: a program that connects to a refused address is told "Permission denied" at
 * once, the kernel's answer at the route lookup, with no wait and nothing sent.  A line that cannot
 * be applied ends the start (`|| exit 1`), so a network is never left half refused.
 * Return: CONTAIN_TABLE_OK, or CONTAIN_TABLE_UNREAD for a prefix that cannot be written (a prefix is
 * never left out of the script in silence).
 */
static int contain_script_add_refused(WpeFmtText *text, const ContainTable *t)
{
 char prefix[CONTAIN_PREFIX_TEXT];
 size_t i;

 for (i = 0; i < t->n; i++) {
  if (wpe_net_prefix_text(&t->v[i].prefix, prefix, sizeof prefix) != 0)
   return CONTAIN_TABLE_UNREAD;
  if (t->v[i].prefix.family == AF_INET6)
   wpe_fmt_add(text, " \"$IP\" -6 route replace prohibit %s || exit 1;", prefix);
  else
   wpe_fmt_add(text, " \"$IP\" route replace prohibit %s || exit 1;", prefix);
 }
 return CONTAIN_TABLE_OK;
}

/**
 * contain_route_script - The shell text that makes the open network reach the outside world
 * only, run inside pasta's namespace before bwrap.
 * @v: the view (its ip program, its network, its facts); @t: the table; @script: receives the text
 * on the heap (free it).
 *
 * The listed network (the endpoint) also refuses its default route, so the one way out is the
 * port the editor forwards.
 * Return: CONTAIN_TABLE_OK, CONTAIN_TABLE_MEMORY, or CONTAIN_TABLE_FULL for a script past its bound.
 */
static int contain_route_script(const WpeContainView *v, const ContainTable *t, char **script)
{
 WpeFmtText text;
 size_t len = 0;
 int rc;

 wpe_fmt_begin_heap(&text);
 wpe_fmt_add(&text, "IP='%s';", v->ip ? v->ip : CONTAIN_IP_NAME);
 rc = contain_script_add_refused(&text, t);
 if (rc != CONTAIN_TABLE_OK) {
  free(wpe_fmt_end_heap(&text, &len));
  return rc;
 }
 if (v->net == WPE_CONTAIN_NET_ENDPOINT) {
  wpe_fmt_add(&text, " \"$IP\" route replace prohibit %s || exit 1;", CONTAIN_ROUTE_DEFAULT);
  if (v->net_ipv6)
   wpe_fmt_add(&text, " \"$IP\" -6 route replace prohibit %s || exit 1;", CONTAIN_ROUTE_DEFAULT);
 }
 wpe_fmt_add(&text, " exec \"$@\"");
 *script = wpe_fmt_end_heap(&text, &len);
 if (!*script)
  return CONTAIN_TABLE_MEMORY;
 if (len > CONTAIN_SCRIPT_MAX) {
  free(*script);
  *script = NULL;
  return CONTAIN_TABLE_FULL;
 }
 return CONTAIN_TABLE_OK;
}

/** contain_facts_failure - The table failure for the errno wpe_net_facts_read left. */
static int contain_facts_failure(int err)
{
 if (err == ENOMEM)
  return CONTAIN_TABLE_MEMORY;
 if (err == E2BIG)
  return CONTAIN_TABLE_FULL;
 return CONTAIN_TABLE_UNREAD;
}

/**
 * contain_make_script - The route script of a view: the machine's facts, the table, the text.
 * @v: the view; @script: receives the text on the heap (free it).
 *
 * The facts are the view's own when it carries them (a test), else read from the machine now.
 * Return: CONTAIN_TABLE_OK or a failure; nothing is allocated for a failure.
 */
static int contain_make_script(const WpeContainView *v, char **script)
{
 WpeNetFacts own;
 const WpeNetFacts *facts = v->net_facts;
 ContainTable table;
 int rc;

 memset(&own, 0, sizeof own);
 if (!facts) {
  if (wpe_net_facts_read(&own, v->net_ipv6) != 0)
   return contain_facts_failure(errno);
  facts = &own;
 }
 rc = contain_table_begin(&table);
 if (rc == CONTAIN_TABLE_OK) {
  rc = contain_refused_table(&table, facts, v->net_ipv6);
  if (rc == CONTAIN_TABLE_OK)
   rc = contain_route_script(v, &table, script);
 }
 contain_table_free(&table);
 wpe_net_facts_free(&own);
 return rc;
}

/** contain_table_errno - The errno a failed table leaves on the vector that was to hold it. */
static int contain_table_errno(int rc)
{
 switch (rc) {
 case CONTAIN_TABLE_FULL:
  return E2BIG;
 case CONTAIN_TABLE_LINK:
  return EADDRINUSE;
 case CONTAIN_TABLE_UNREAD:
  return EIO;
 default:
  return ENOMEM;
 }
}

/**
 * contain_argv_pasta_port - The forwarded port of a pasta network: the proxy's for an endpoint, none otherwise.
 * @a: the vector; @v: the view.
 * Return: 0, or -1 out of memory or for an endpoint with no port.
 */
static int contain_argv_pasta_port(ContainVec *a, const WpeContainView *v)
{
 char port[CONTAIN_PORT_TEXT];

 if (v->net != WPE_CONTAIN_NET_ENDPOINT)
  return contain_vec_add2(a, CONTAIN_PASTA_OUT_PORTS, CONTAIN_PASTA_NO_PORT);
 if (v->forward_port < 1 || v->forward_port > CONTAIN_PORT_MAX ||
     WPE_FMT_WHOLE(port, "%d", v->forward_port) != WPE_FMT_OK)
  return -1;
 return contain_vec_add2(a, CONTAIN_PASTA_OUT_PORTS, port);
}

/**
 * contain_argv_dns_options - What pasta is told about names: nothing of the system's resolver ever,
 * and with the open network one forwarded address.
 * @a: the vector; @v: the view.  Return: 0, or -1 out of memory.
 *
 * `--dns none` comes first and stays in every form: it stops pasta reading and complaining about the
 * system's resolver file, and the forward options after it are what forward (after them it would
 * switch the forward off).  The forward is to the one address the resolver file inside names, from the
 * host's first IPv4 resolver, ports 53 and 853 only.  An endpoint's network has no names: its proxy
 * resolves for it.
 */
static int contain_argv_dns_options(ContainVec *a, const WpeContainView *v)
{
 if (contain_vec_add2(a, CONTAIN_DNS_OPT_NONE, CONTAIN_PASTA_NO_PORT))
  return -1;
 if (v->net != WPE_CONTAIN_NET_OPEN || v->dns.mode != WPE_CONTAIN_DNS_FORWARD)
  return 0;
 return contain_vec_add2(a, CONTAIN_DNS_OPT_FORWARD, CONTAIN_DNS_ADDR) ||
        contain_vec_add2(a, CONTAIN_DNS_OPT_HOST, v->dns.host);
}

/**
 * contain_argv_pasta_words - pasta, its options, its forwarded port and the shell that
 * runs @script and then the rest.
 * @a: the vector; @v: the view; @script: the route script.
 * Return: 0, or -1 out of memory or for an endpoint with no port.
 */
static int contain_argv_pasta_words(ContainVec *a, const WpeContainView *v, const char *script)
{
 int i;

 if (contain_vec_add(a, v->pasta))
  return -1;
 for (i = 0; contain_pasta_flags[i]; i++)
  if (contain_vec_add(a, contain_pasta_flags[i]))
   return -1;
 if (contain_argv_dns_options(a, v) || contain_argv_pasta_port(a, v))
  return -1;
 if (contain_vec_add(a, CONTAIN_BW_END) || contain_vec_add(a, CONTAIN_SHELL) ||
     contain_vec_add(a, "-c") || contain_vec_add(a, script) || contain_vec_add(a, "sh"))
  return -1;
 return 0;
}

/**
 * contain_argv_pasta - What goes before bwrap when the network is open:
 * pasta, its options, and the shell that refuses the routes and then runs
 * the rest.
 * @a: the vector; @v: the view.
 * Return: CONTAIN_TABLE_OK, CONTAIN_TABLE_MEMORY, or the failure of the table (the start does not
 * happen, and the user is told why).
 */
static int contain_argv_pasta(ContainVec *a, const WpeContainView *v)
{
 char *script = NULL;
 int rc = contain_make_script(v, &script);

 if (rc != CONTAIN_TABLE_OK)
  return rc;
 if (contain_argv_pasta_words(a, v, script) != 0)
  rc = CONTAIN_TABLE_MEMORY;
 free(script);
 return rc;
}

/* The folders an engine's view empties: where the user's sockets and the system's live, and the temporary
   folders, whose sockets (an X server's, a program's own) are as reachable as any other. */
static const char *const contain_host_private[] = { "/run", "/tmp", "/var/tmp", NULL };

/**
 * contain_argv_host_files - The host's own files as they are, read-only, with the places an engine writes
 * bound writable over them, a minimal /dev and a /proc of the sandbox's own.
 * @a: the vector; @v: the view (its roots and writable places).
 * Return: 0, or -1 out of memory.
 *
 * What an engine gets until it has a view of its own: its login, its settings and the programs it
 * runs are where they were, so it works as before; what changes is the network, the processes it can
 * see (the sandbox's /proc shows only its own) and that nothing outside the user's home and the
 * workspace can be written.  /run (and /var/run with it), /tmp and /var/tmp are empty folders of its
 * own, so the sockets that live there (the session bus, the user's systemd, the X server) are not
 * reachable, and the runtime folder is hidden wherever it is, after every bind.
 */
static int contain_argv_host_files(ContainVec *a, const WpeContainView *v)
{
 size_t i;

 if (contain_vec_add3(a, CONTAIN_BW_RO, "/", "/") || contain_vec_add2(a, CONTAIN_BW_DEV, "/dev") ||
     contain_vec_add2(a, CONTAIN_BW_PROC, "/proc"))
  return -1;
 for (i = 0; contain_host_private[i]; i++)
  if (contain_vec_add2(a, CONTAIN_BW_TMPFS, contain_host_private[i]))
   return -1;
 if (v->home[0] && contain_vec_add2(a, CONTAIN_BW_TMPFS, v->home))
  return -1;
 if (contain_argv_binds(a, v) || contain_argv_dns_bind(a, v) || contain_argv_masks(a, v))
  return -1;
 return contain_argv_names(a, v);
}

/** contain_argv_git_front - The real git at its own place in /run, and the front over the file `git` leads to and
 *  over the one git's own children find. */
static int contain_argv_git_front(ContainVec *a, const WpeContainView *v)
{
 if (!v->git_over[0])
  return 0;
 if (contain_vec_add3(a, CONTAIN_BW_RO, v->git_over, WPE_GITFRONT_REAL) ||
     contain_vec_add3(a, CONTAIN_BW_RO, v->git_front, v->git_over))
  return -1;
 if (v->git_inner[0] && contain_vec_add3(a, CONTAIN_BW_RO, v->git_front, v->git_inner))
  return -1;
 return v->git_door[0] ? contain_vec_add3(a, CONTAIN_BW_RO, v->git_door, WPE_GITDOOR_PATH) : 0;
}

/** contain_argv_files - What the command is shown of the files: the host's own, or the system, the places and the masks. */

static int contain_argv_files(ContainVec *a, const WpeContainView *v)
{
 if (v->host_files)
  return contain_argv_host_files(a, v) || contain_argv_git_front(a, v);
 return contain_argv_system(a, v) || contain_argv_places(a, v) || contain_argv_git_front(a, v);
}

/**
 * wpe_contain_ns_argv - The vector that runs @program inside @v.
 * @v: what the sandbox shows; @program: the command, NULL-terminated, its
 * first word an absolute path.
 *
 * The order is what the masks need (the design's one bind order): the system,
 * a private /tmp, /var/tmp and /run, an empty home, the workspace, the granted
 * folders, the read-write and read-only places, the sockets, and last every
 * mask, so a workspace that is the home folder or a grant that holds ~/.ssh
 * still hides what the table hides.  With the network open, or the endpoint (one
 * forwarded port to the editor's proxy), the vector starts with pasta and its
 * route script; with it off, bwrap's own network namespace leaves only
 * loopback.  A view of the host's own files (an engine, the user's own command)
 * has the system read-only, an empty home, its places over them and the masks last.
 * Return: the NULL-terminated vector of malloc'd strings (contain_env_free's
 * kind), NULL on failure with errno ENOMEM (out of memory), E2BIG (the machine
 * has more networks than the refused table holds), EADDRINUSE (a network of the
 * machine is the range of the sandbox's own link) or EIO (the machine would not
 * say what its network is).  A refused table never gives a shorter vector.
 */
char **wpe_contain_ns_argv(const WpeContainView *v, char *const *program)
{
 ContainVec a = { NULL, 0, 0 };
 int failure = CONTAIN_TABLE_MEMORY;

 if (contain_net_uses_pasta(v->net)) {
  failure = contain_argv_pasta(&a, v);
  if (failure != CONTAIN_TABLE_OK)
   goto fail;
  failure = CONTAIN_TABLE_MEMORY;
 }
 if (contain_vec_add(&a, v->bwrap) || contain_argv_flags(&a, v) ||
     contain_argv_files(&a, v) || contain_argv_program(&a, v, program))
  goto fail;
 return a.v;
fail:
 wpe_contain_env_free(a.v);
 errno = contain_table_errno(failure);
 return NULL;
}

/* ---- what the system can give ------------------------------------------------ */

/* The only places the wrappers are looked for: never PATH, never the
   workspace, so a program a repository planted cannot stand in for bwrap. */
static const char *const contain_wrapper_dirs[] = { "/usr/bin", "/bin", "/usr/sbin", "/sbin", NULL };
#define CONTAIN_BWRAP_NAME  "bwrap"
#define CONTAIN_PASTA_NAME  "pasta"
#define CONTAIN_SELF_EXE    "/proc/self/exe"
#define CONTAIN_TRUE_PROGRAM "/usr/bin/true"
#define CONTAIN_PROBE_MS    8000L      /* a namespace that takes longer than this is not one */
#define CONTAIN_PROBE_OUT   512
#define CONTAIN_PROBE_NOTHING "-"       /* what the probe prints for a list with nothing in it */
#define CONTAIN_PROBE_ARGV_MAX 8      /* the helper, --probe, a cap and its number, two seam flags, the end */
#define CONTAIN_SYSCTL_ROOM 16

/* The package a missing wrapper is named by. */
/* They say what is missing and never what to install: only Linux can have these tools, and the lines that
   name a package (the probe's hints, the note for a hosted program) are the ones that know the system. */
#define CONTAIN_WHY_NO_BWRAP "bubblewrap was not found"
#define CONTAIN_WHY_NO_PASTA "passt (pasta) was not found: the network can only be off"
#define CONTAIN_WHY_NO_IP    "ip was not found: the network can only be off"
#define CONTAIN_WHY_PASTA_FAILS "passt (pasta) cannot make a network here: the network can only be off"
#define CONTAIN_WHY_FORCED   "forced off by XWPE_AI_CONTAIN_FORCE"
#define CONTAIN_WHY_NO_BWRAP_FORCED "no namespaces (forced by XWPE_AI_CONTAIN_FORCE): the helper's own restrictions alone"
#define CONTAIN_FORCE_WORD_MAX 32
#define CONTAIN_WHY_USERNS   "the system refused a user namespace"

/** contain_wrapper_find - Find a wrapper in the fixed folders.
 * @name: "bwrap", "pasta" or "ip"; @out, @n: receive its real path.
 * Return: 1 when it is there and runnable. */
static int contain_wrapper_find(const char *name, char *out, size_t n)
{
 char cand[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int i;

 for (i = 0; contain_wrapper_dirs[i]; i++) {
  if (wpe_path_join(cand, sizeof cand, contain_wrapper_dirs[i], name) != 0)
   continue;
  if (!contain_is_runnable(cand) || !realpath(cand, real))
   continue;
  return wpe_path_copy(out, n, real) == 0;
 }
 return 0;
}

static char contain_self[WPE_PATH_SIZE];            /* the editor's own program by the name it was started by, or "" when it is not known */

/**
 * contain_own_program - Where the editor's own program is, links followed.
 * @self: receives the path.
 *
 * Linux, FreeBSD and NetBSD name it below /proc.  macOS and OpenBSD have no such name: there it is the
 * program found at the start (wpe_contain_self_note).
 * Return: 1 with @self filled, 0 when it is not known.
 */
static int contain_own_program(char self[WPE_PATH_SIZE])
{
 const int unnamed = wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_NO_SELF_EXE) != 0;

 if (!unnamed && realpath(CONTAIN_SELF_EXE, self))
  return 1;
 return contain_self[0] && realpath(contain_self, self) != NULL;
}

/** contain_exe_dir_helper - The helper that sits beside the editor's own program
 * (a build tree, or an installation that keeps them together). */
static int contain_exe_dir_helper(char *out, size_t n)
{
 char self[WPE_PATH_SIZE], *slash;

 if (!contain_own_program(self))
  return 0;
 slash = strrchr(self, '/');
 if (!slash)
  return 0;
 *slash = '\0';
 return wpe_path_join(out, n, self, WPE_CONTAIN_HELPER_NAME) == 0 && contain_is_runnable(out);
}

#ifndef WPE_CONTAIN_HELPER_DIR
#define WPE_CONTAIN_HELPER_DIR "/usr/libexec/xwpe"
#endif

/** contain_helper_seam - The helper a test names instead of the one found: 1 when it is there and runs. */
static int contain_helper_seam(char *out, size_t n)
{
 const char *path = getenv(WPE_CONTAIN_ENV_HELPER);
 char real[WPE_PATH_SIZE];

 if (!wpe_test_seams_on() || !path || !path[0] || !realpath(path, real) || !contain_is_runnable(real))
  return 0;
 contain_path_set(out, n, real);
 return out[0] != '\0';
}

/** contain_helper_find - Where xwpe-contain is: the installed folder first,
 * then beside the editor.  The first one that exists and runs is the one. */
static int contain_helper_find(char *out, size_t n)
{
 char cand[WPE_PATH_SIZE];

 if (contain_helper_seam(out, n))
  return 1;
 if (wpe_path_join(cand, sizeof cand, WPE_CONTAIN_HELPER_DIR, WPE_CONTAIN_HELPER_NAME) == 0 &&
     contain_is_runnable(cand))
  return wpe_path_copy(out, n, cand) == 0;
 return contain_exe_dir_helper(out, n);
}

/* ---- the helper this session runs ------------------------------------------------------------
   A helper that lies where a program running as the user can write it is a checker a command can
   replace: in the step without bubblewrap the helper is not bound at all, so a command whose
   workspace holds it can rename a file of its own over it and the next start runs with no wall.
   Such a helper is copied once per session into the editor's private folder of this run, which no
   view shows (contain_check_run_hidden refuses one that would), and every start of the session runs
   that copy.  A helper in a folder the system owns is used where it lies. */

#define CONTAIN_HELPER_COPY_MODE  0700
/* A helper past this is not the editor's own: the read owner refuses it whole, so a file a program
   planted at the helper's name cannot fill the editor's folder of this run with its copy. */
#define CONTAIN_HELPER_COPY_MOST  ((size_t)32 << 20)

/* What taking the session's copy of a helper came to. */
#define CONTAIN_HELPER_COPIED  0
#define CONTAIN_HELPER_NO_ROOM 1     /* the editor has no private folder of this run: nowhere to copy to */
#define CONTAIN_HELPER_REFUSED 2     /* a copy could not be made, or cannot be run */

/* Why a start is refused for a helper whose copy cannot be run, and the whole sentence: the helper as
   it was found, and the copy. */
#define CONTAIN_WHY_HELPER_COPY "the helper lies where a command can write it and its copy cannot be run"
#define CONTAIN_SAY_HELPER_COPY_FMT \
 "[AI] not started: the sandbox's helper %s lies in a folder a command can write, and the copy this " \
 "session would run (%s) cannot be run. Install the editor where its helper's folder is the system's."

static char contain_helper_copy[WPE_PATH_SIZE];   /* the copy this session runs, "" until it is made */

/**
 * contain_helper_copy_runs - Can the session's copy at @path be run?
 *
 * The seam answers no whatever the file is, for the row of a room that cannot run one (mounted
 * noexec): a copy that cannot be run refuses the start instead of sending it back to the file a
 * command can write.
 */
static int contain_helper_copy_runs(const char *path)
{
 if (contain_force_is(WPE_CONTAIN_FORCE_HELPER_NOEXEC))
  return 0;
 return contain_is_runnable(path);
}

/**
 * contain_helper_copy_path - Where the session's copy of the helper lies.
 * @out, @n: receive it.  Return: CONTAIN_HELPER_COPIED, or CONTAIN_HELPER_NO_ROOM when the editor has
 * no private folder of this run, CONTAIN_HELPER_REFUSED when the path does not fit.
 *
 * The folder is asked of its owner and judged there, so a folder that is not the user's own is no
 * room for a helper.
 */
static int contain_helper_copy_path(char *out, size_t n)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 char room[WPE_PATH_SIZE];

 if (wpe_own_dir(WPE_OWN_RUN, NULL, WPE_OWN_LOOK, &d, &o) != 0 || !realpath(d.path, room))
  return CONTAIN_HELPER_NO_ROOM;
 if (wpe_path_join(out, n, room, WPE_CONTAIN_HELPER_NAME) != 0)
  return CONTAIN_HELPER_REFUSED;
 return CONTAIN_HELPER_COPIED;
}

/**
 * contain_helper_copy_folder - Open the folder that holds the helper, following no link.
 * @found: the helper as it was found; @real: a buffer that receives its place, links followed; @leaf:
 * receives the helper's own name, a part of @real.
 * Return: a close-on-exec descriptor of the folder, or -1 with errno.
 *
 * What the user gets: the place is resolved once and its folder is opened with no link followed, so a
 * link put on the way since then leads to no other folder.  The owner of that walk serves every system; the pin has
 * O_PATH to stand on and is Linux's alone, and with it no helper was ever copied on macOS, NetBSD and
 * OpenBSD: nothing ended an assistant's command there when the editor was killed.
 */
static int contain_helper_copy_folder(const char *found, char real[WPE_PATH_SIZE], const char **leaf)
{
 int by_link;

 if (!realpath(found, real))
  return -1;
 return wpe_seen_place_folder(real, leaf, &by_link);
}

static char contain_helper_stop[WPE_CONTAIN_STEP_MAX];     /* the step the last copy stopped at, for the trace, or "" */

/** contain_helper_copy_stopped - No copy: keep the step it stopped at and the system's reason, and refuse the start. */
static int contain_helper_copy_stopped(const char *step, int err)
{
 WPE_FMT_SHOWN(contain_helper_stop, "%s, errno %d", step, err);
 return CONTAIN_HELPER_REFUSED;
}

/** contain_helper_copy_refused - A copy that is no help: take it away again, and refuse the start. */
static int contain_helper_copy_refused(const char *step, int err)
{
 wpe_write_own_remove(WPE_OWN_RUN, NULL, WPE_CONTAIN_HELPER_NAME);
 return contain_helper_copy_stopped(step, err);
}

/**
 * contain_helper_copy_take - Make the copy of @found this session runs.
 * @found: the helper as it was found; @out, @n: receive the copy's path, also when it is refused, so the
 * sentence can name it.
 * Return: CONTAIN_HELPER_COPIED, CONTAIN_HELPER_NO_ROOM or CONTAIN_HELPER_REFUSED.
 *
 * Every step is an owner's.  The read owner judges what the name holds before a byte is read, so a
 * link, a pipe nobody writes to, a device that never ends or a file past the bound is refused and not
 * waited on.  The write owner makes the file of the editor's own with O_EXCL and O_NOFOLLOW and hands
 * back the file it made, and the owner of the file operations gives that very file the execute bit a
 * helper needs.  A copy that cannot be run is taken away again: the next start of a session tries once
 * more.
 */
static int contain_helper_copy_take(const char *found, char *out, size_t n)
{
 WpeFileOpOutcome mode_out;
 WpeWriteOutcome write_out;
 WpeReadOutcome read_out;
 const WpeSeen *shown;
 WpeReadAsk ask;
 char real[WPE_PATH_SIZE];
 const char *leaf = NULL;
 char *bytes;
 size_t len = 0;
 int dirfd, rc;

 contain_helper_stop[0] = '\0';
 rc = contain_helper_copy_path(out, n);
 if (rc != CONTAIN_HELPER_COPIED)
  return rc;
 dirfd = contain_helper_copy_folder(found, real, &leaf);
 if (dirfd < 0)
  return contain_helper_copy_stopped("its folder", errno);
 ask = WPE_READ_ASK_AT(WPE_READ_ASK_FOLDER_BOUNDED("the sandbox helper", CONTAIN_HELPER_COPY_MOST), dirfd);
 bytes = wpe_read_text(leaf, &ask, &len, &read_out);
 close(dirfd);
 if (!bytes)
  return contain_helper_copy_stopped("read", read_out.err);
 rc = wpe_write_own_bytes(WPE_OWN_RUN, NULL, WPE_CONTAIN_HELPER_NAME, bytes, len, &write_out);
 free(bytes);
 if (rc != 0)
  return contain_helper_copy_stopped("write", write_out.err);
 shown = &write_out.written;
 if (wpe_fileop_chmod_shown(out, shown, NULL, CONTAIN_HELPER_COPY_MODE, &mode_out) != 0)
  return contain_helper_copy_refused("mode", mode_out.err);
 if (!contain_helper_copy_runs(out))
  return contain_helper_copy_refused("run", errno);
 return CONTAIN_HELPER_COPIED;
}

/**
 * contain_helper_copy_again - The copy this session already made, for every later start.
 * @found: the helper as it was found; @out, @n: receive the copy's path; @why, @whyn: receive the
 * sentence when the copy no longer runs (NULL for none).
 * Return: 0 with @out filled, or -1 with the sentence in @why.
 *
 * What the user gets: the helper is copied once, at the first start, before any command of the
 * session ran.  A copy that went away later is not made again from the file it came from, which
 * every command since could write: the start is refused with the sentence instead.
 */
static int contain_helper_copy_again(const char *found, char *out, size_t n, char *why, size_t whyn)
{
 if (contain_helper_copy_runs(contain_helper_copy)) {
  contain_path_set(out, n, contain_helper_copy);
  return 0;
 }
 if (why)
  wpe_fmt_shown(why, whyn, CONTAIN_SAY_HELPER_COPY_FMT, found, contain_helper_copy);
 return -1;
}

/**
 * wpe_contain_helper_run_in - The helper this session runs, for one found at @found.
 * @found: the helper as it was found on disk; @folder_is_the_users: whether the folder that holds it is
 * one a program running as the user could write (we_pin.h judges it in a real run); @out, @n: receive
 * the path to run; @why, @whyn: receive the sentence of a helper that cannot be run (NULL for none).
 * Return: 0 with @out filled, or -1 with the sentence in @why.
 *
 * What the user gets: a helper in a folder the system owns (/usr/libexec/xwpe) is used where it lies.
 * One in a folder a command can write (an editor run from its build tree, with that tree as the
 * workspace) is copied once per session into the editor's own folder of this run and every start of the
 * session runs that copy, so a command that replaces the file it found changes nothing of the session
 * that is running, and a `make` in between leaves the editor and its helper with one protocol.  A copy
 * that cannot be run refuses every start with a sentence: the file a command can write is never run
 * instead.  An editor with no private folder of this run has nowhere to copy to and runs the helper
 * where it found it; the editor itself never starts without one.
 */
int wpe_contain_helper_run_in(const char *found, int folder_is_the_users, char *out, size_t n,
                              char *why, size_t whyn)
{
 char path[WPE_PATH_SIZE];
 int rc;

 if (out && n)
  out[0] = '\0';
 if (!folder_is_the_users) {
  contain_path_set(out, n, found);
  return 0;
 }
 if (contain_helper_copy[0])
  return contain_helper_copy_again(found, out, n, why, whyn);
 rc = contain_helper_copy_take(found, path, sizeof path);
 if (rc == CONTAIN_HELPER_NO_ROOM) {
  contain_path_set(out, n, found);
  return 0;
 }
 if (rc != CONTAIN_HELPER_COPIED) {
  if (why)
   wpe_fmt_shown(why, whyn, CONTAIN_SAY_HELPER_COPY_FMT, found, path);
  return -1;
 }
 contain_path_set(contain_helper_copy, sizeof contain_helper_copy, path);
 contain_path_set(out, n, path);
 return 0;
}

/**
 * wpe_contain_helper_copy_reset - Take the session's copy of the helper away, as a new session starts
 * with none (the tests: a row that is the first start of a session).
 */
void wpe_contain_helper_copy_reset(void)
{
 if (contain_helper_copy[0])
  wpe_write_own_remove(WPE_OWN_RUN, NULL, WPE_CONTAIN_HELPER_NAME);
 contain_helper_copy[0] = '\0';
}

/**
 * contain_helper_folder_is_the_users - Could a program running as the user write the folder of @found?
 * @found: the helper as it was found.  Return: 1 when it could (so the helper is copied for this
 * session), 0 when the folder is the system's.
 *
 * The folder is opened the way the pin opens a place, so a link above it that a program could have
 * planted counts as the user's: the safe side, which copies.
 */
static int contain_helper_folder_is_the_users(const char *found)
{
 char dir[WPE_PATH_SIZE], *slash;
 int dirfd, users;

 if (wpe_path_copy(dir, sizeof dir, found) != 0)
  return 1;
 slash = strrchr(dir, '/');
 if (!slash || slash == dir)
  return 1;
 *slash = '\0';
 dirfd = wpe_pin_open(dir);
 if (dirfd < 0)
  return 1;
 users = wpe_pin_folder_is_the_users(dirfd);
 close(dirfd);
 return users;
}

/**
 * contain_helper_run - The helper this session runs, for one found at @found.
 * @found: the helper as contain_helper_find saw it; @out, @n: receive the path to run; @why, @whyn:
 * receive the sentence of a helper whose copy cannot be run.
 * Return: 0 with @out filled, or -1 with the sentence in @why.
 */
static int contain_helper_run(const char *found, char *out, size_t n, char *why, size_t whyn)
{
 return wpe_contain_helper_run_in(found, contain_helper_folder_is_the_users(found), out, n, why, whyn);
}

/* What a cached answer was made from: the wrapper as a look found it (the
   editor's one judge of "is this the file seen earlier", we_seen.c), so a
   wrapper replaced or changed on disk is asked again. */
typedef struct {
 char path[WPE_PATH_SIZE];
 WpeSeen seen;
} ContainFileId;

/** contain_id_take - Look at @path and keep what was found.  Return: 1 when there is a file. */
static int contain_id_take(ContainFileId *id, const char *path)
{
 memset(id, 0, sizeof *id);
 if (!path[0] || wpe_seen_look_name(path, 1, &id->seen) != 0)
  return 0;
 contain_path_set(id->path, sizeof id->path, path);
 return 1;
}

/** contain_id_current - Is the file at the kept path still the one seen?  A name never taken is. */
static int contain_id_current(const ContainFileId *id)
{
 WpeSeen now;

 if (!id->path[0])
  return 1;
 if (wpe_seen_look_name(id->path, 1, &now) != 0)
  return 0;
 return wpe_seen_judge(&id->seen, &now) == WPE_SEEN_SAME;
}

static WpeContainSystem contain_sys;
static ContainFileId contain_sys_ids[3];     /* bwrap, pasta, the helper */
static int contain_sys_valid;
static const WpeContainLane *contain_lane;   /* the lane whose command is being made (its places, its masks, its reading), or NULL */
static unsigned contain_system_reads;        /* times the system was read for a profile (a test counts them) */

/** wpe_contain_system_forget - Ask the system again at the next command (the tests). */
void wpe_contain_system_forget(void)
{
 contain_sys_valid = 0;
}

/** contain_sysctl_text - The first word of a /proc/sys file, or "". */
static void contain_sysctl_text(const char *path, char *out, size_t n)
{
 FILE *fp = fopen(path, "r");

 out[0] = '\0';
 if (!fp)
  return;
 if (fgets(out, (int)n, fp))
  out[strcspn(out, "\n")] = '\0';
 fclose(fp);
}

/**
 * contain_userns_note - The sentence that says why a user namespace was refused.
 * @out, @n: receive it.
 *
 * Names the switch the system administrator set, when one of the usual ones is
 * set, so the user can read what to change instead of "operation not permitted".
 */
static void contain_userns_note(char *out, size_t n)
{
 char v[CONTAIN_SYSCTL_ROOM];

 contain_sysctl_text("/proc/sys/kernel/unprivileged_userns_clone", v, sizeof v);
 if (strcmp(v, "0") == 0) {
  wpe_fmt_shown(out, n, "%s: kernel.unprivileged_userns_clone is 0", CONTAIN_WHY_USERNS);
  return;
 }
 contain_sysctl_text("/proc/sys/kernel/apparmor_restrict_unprivileged_userns", v, sizeof v);
 if (strcmp(v, "1") == 0) {
  wpe_fmt_shown(out, n, "%s: kernel.apparmor_restrict_unprivileged_userns is 1", CONTAIN_WHY_USERNS);
  return;
 }
 contain_sysctl_text("/proc/sys/user/max_user_namespaces", v, sizeof v);
 if (strcmp(v, "0") == 0) {
  wpe_fmt_shown(out, n, "%s: user.max_user_namespaces is 0", CONTAIN_WHY_USERNS);
  return;
 }
 wpe_fmt_shown(out, n, "%s", CONTAIN_WHY_USERNS);
}

/* What the probe's network is made from: no machine at all, only the fixed ranges.  The probe asks
   whether pasta and ip work here, not what this machine's network is, so a machine with a long
   route table is not mistaken for one without a sandbox. */
static const WpeNetFacts contain_probe_facts;

/** contain_list_add_all - Add every path of @from (NULL for none) to @to, each once.  Return: 0, or -1 out of memory. */
static int contain_list_add_all(WpeContainList *to, const WpeContainList *from)
{
 size_t i;

 for (i = 0; from && i < from->n; i++)
  if (wpe_contain_list_add(to, from->v[i]))
   return -1;
 return 0;
}

/** contain_probe_view - The smallest view a probe runs in: the system folders and nothing else. */
static int contain_probe_view(WpeContainView *v, const char *bwrap, const char *pasta,
                              const char *ip, int forward)
{
 memset(v, 0, sizeof *v);
 v->bwrap = bwrap;
 v->pasta = pasta;
 v->ip = ip;
 v->net_facts = &contain_probe_facts;
 v->net = pasta ? WPE_CONTAIN_NET_OPEN : WPE_CONTAIN_NET_OFF;
 v->streams = WPE_CONTAIN_STREAMS_OUT;      /* all the probe's output is the sandbox's own words: the trace has them */
 if (pasta)
  contain_dns_probe(&v->dns, forward);        /* the probe asks nothing by name, and binds what a start binds */
 return contain_view_system(v);
}

/**
 * contain_probe_layers - Give the probe's view the caches of @from (NULL for none) and their layers.
 *
 * With layers the program is the sandbox's first process.  Otherwise bubblewrap answers as soon as the program
 * ended, while its own first process and with it the layers are still there, and a start right after that is
 * refused as busy.
 */
static int contain_probe_layers(WpeContainView *v, const WpeContainView *from)
{
 if (!from)
  return 0;
 v->as_pid1 = 1;
 return contain_list_add_all(&v->caches, &from->caches) || contain_list_add_all(&v->cache_uppers, &from->cache_uppers) ||
        contain_list_add_all(&v->cache_works, &from->cache_works) ? -1 : 0;
}

/** contain_probe_words - The words of a probe's start (contain_probe_run), or NULL. */
static char **contain_probe_words(const char *bwrap, const char *pasta, const char *ip, int forward,
                                  const WpeContainView *layered)
{
 char *program[2] = { (char *)CONTAIN_TRUE_PROGRAM, NULL };
 WpeContainView v;
 char **argv = NULL;

 if (contain_probe_view(&v, bwrap, pasta, ip, forward) == 0 && contain_probe_layers(&v, layered) == 0)
  argv = wpe_contain_ns_argv(&v, program);
 wpe_contain_view_free(&v);
 return argv;
}

/** wpe_contain_layer_try_words - See we_contain.h. */
char **wpe_contain_layer_try_words(const WpeContainView *v)
{
 return contain_probe_words(v->bwrap, NULL, NULL, 0, v);
}

/**
 * contain_probe_run - Run the true program inside a sandbox as the editor would
 * start the real one, and say whether it started.
 * @bwrap, @pasta: the wrappers (pasta NULL for a network of loopback only);
 * @ip: the program pasta's script runs, or NULL; @forward: pasta is also given the options that forward
 * names (a pasta that does not know them fails here, and the network is then given with addresses only);
 * @layered: a view whose caches get their layers, with the uppers it names, or NULL for none.
 * Return: 1 when the sandbox ran the program and it ended well.
 */
static int contain_probe_run(const char *bwrap, const char *pasta, const char *ip, int forward,
                             const WpeContainView *layered)
{
 WpeChildContain c;
 char *const env[] = { (char *)"PATH=/usr/bin:/bin", NULL };
 char out[CONTAIN_PROBE_OUT];
 char **argv;
 int status = 0, ran, ok;

 argv = contain_probe_words(bwrap, pasta, ip, forward, layered);
 if (!argv)
  return 0;
 memset(&c, 0, sizeof c);
 c.name = wpe_contain_probe.name;
 c.prog = pasta ? pasta : bwrap;
 c.envp = env;
 c.argv = argv;
 c.core_zero = 1;
 c.words_apart = 1;     /* the probe's argv has the shell form: what pasta and bwrap say goes to the trace */
 ran = wpe_child_probe_contained(&c, argv, out, sizeof out, CONTAIN_PROBE_MS, &status,
                                 "the sandbox probe");
 ok = wpe_capture_succeeded(ran, status);
 wpe_contain_env_free(argv);
 return ok;
}

/**
 * contain_probe_pasta - Say whether pasta gives a network, and whether it also forwards names.
 * @s: the system, its wrappers found.
 *
 * The forward options are tried first; a pasta that refuses them (an older package) is tried again
 * without, and then gives the network with addresses only, never a refusal of every command.
 */
static void contain_probe_pasta(WpeContainSystem *s)
{
 if (!contain_force_is(WPE_CONTAIN_FORCE_OLD_PASTA))     /* the seam stands for a pasta that refuses them */
  s->pasta = contain_probe_run(s->bwrap, s->pasta_path, s->ip_path, 1, NULL);
 s->pasta_forward = s->pasta;
 if (!s->pasta)
  s->pasta = contain_probe_run(s->bwrap, s->pasta_path, s->ip_path, 0, NULL);
 if (!s->pasta)
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_PASTA_FAILS);
}

/** contain_probe_word - Copy the word after @key in the helper's probe line into @buf ("" when absent). */
static void contain_probe_word(const char *out, const char *key, char *buf, size_t n)
{
 const char *at = strstr(out, key);
 size_t len = 0;

 buf[0] = '\0';
 if (!at)
  return;
 at += strlen(key);
 while (at[len] && at[len] != ' ' && at[len] != '\n')
  len++;
 if (len + 1 > n)
  return;
 memcpy(buf, at, len);
 buf[len] = '\0';
}

/**
 * contain_system_has_lock_calls - Has this system the calls the helper restricts a command with?
 *
 * They are Linux's.  A Linux whose kernel has them switched off still has them: there the helper is
 * asked, and a command it cannot hold is refused.
 */
static int contain_system_has_lock_calls(void)
{
#if WPE_HAS_LOCK_SYSCALLS
 return wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_NO_LOCK_CALLS) == 0;
#else
 return 0;
#endif
}

/**
 * contain_lock_probe - Ask the helper itself what it restricts on this system.
 * @s: the system, whose helper is set; receives lock, lock_abi and lock_seccomp.
 *
 * Asked of the real helper, run as the editor runs it, so the Landlock version
 * and the filter the report names are what the helper will do for a command,
 * not what a header or a version number promises.
 *
 * macOS and the BSDs have no such calls: the helper there is only what ends a command with the editor.
 * It restricts nothing, so `lock` stays 0 and the user's command runs as it does with no helper.
 */
static void contain_lock_probe(WpeContainSystem *s)
{
 char capword[CONTAIN_LOCK_CAP_MAX];
 char *argv[CONTAIN_PROBE_ARGV_MAX] = { s->helper, (char *)WPE_LOCK_OPT_PROBE, NULL };
 char *const env[] = { (char *)"PATH=/usr/bin:/bin", NULL };
 char out[CONTAIN_PROBE_OUT];
 char held[WPE_HOLDS_TEXT_MAX];
 WpeChildContain c;
 int status = 0, ran, n = 2, cap = contain_force_abi();

 s->lock = 0;
 s->lock_held = 0;
 s->lock_seccomp[0] = s->lock_landlock[0] = s->lock_net[0] = s->lock_ipc[0] = '\0';
 if (!contain_system_has_lock_calls())
  return;
 if (cap > 0 && WPE_FMT_WHOLE(capword, "%d", cap) == WPE_FMT_OK) {
  argv[n++] = (char *)WPE_LOCK_OPT_ABI_MAX;
  argv[n++] = capword;
 }
 if (contain_force_is(WPE_CONTAIN_FORCE_NO_LANDLOCK))
  argv[n++] = (char *)WPE_LOCK_OPT_NO_LANDLOCK;
 if (contain_force_is(WPE_CONTAIN_FORCE_NO_FILTER))
  argv[n++] = (char *)WPE_LOCK_OPT_NO_FILTER;
 argv[n] = NULL;
 memset(&c, 0, sizeof c);
 c.name = wpe_contain_probe.name;
 c.prog = s->helper;
 c.envp = env;
 c.argv = argv;
 c.core_zero = 1;
 ran = wpe_child_probe_contained(&c, argv, out, sizeof out, CONTAIN_PROBE_MS, &status,
                                 "the helper probe");
 if (!wpe_capture_succeeded(ran, status))
  return;
 s->lock = 1;
 contain_probe_word(out, WPE_CONTAIN_PROBE_LANDLOCK, s->lock_landlock, sizeof s->lock_landlock);
 contain_probe_word(out, WPE_CONTAIN_PROBE_SECCOMP, s->lock_seccomp, sizeof s->lock_seccomp);
 contain_probe_word(out, WPE_CONTAIN_PROBE_HELD, held, sizeof held);
 contain_probe_word(out, WPE_CONTAIN_PROBE_NET, s->lock_net, sizeof s->lock_net);
 contain_probe_word(out, WPE_CONTAIN_PROBE_IPC, s->lock_ipc, sizeof s->lock_ipc);
 contain_probe_word(out, WPE_CONTAIN_PROBE_LACKS, s->lock_lacks, sizeof s->lock_lacks);
 contain_probe_word(out, WPE_CONTAIN_PROBE_LACKS_NS, s->lock_lacks_ns, sizeof s->lock_lacks_ns);
 if (strcmp(s->lock_lacks, CONTAIN_PROBE_NOTHING) == 0)
  s->lock_lacks[0] = '\0';
 if (strcmp(s->lock_lacks_ns, CONTAIN_PROBE_NOTHING) == 0)
  s->lock_lacks_ns[0] = '\0';
 s->lock_held = wpe_contain_holds_parse(held);
 s->lock_probe_key = contain_probe_key();
}

/**
 * contain_system_probe - Ask the system what it can give, for real.
 * @s: receives the answer.
 *
 * bwrap is looked for in the fixed system folders and run once with the view
 * every real command gets; that is the only proof that the user namespace the
 * sandbox needs can be made here (a kernel setting, an AppArmor rule or a
 * container can refuse it whatever is installed).  pasta is asked the same
 * way, only when bwrap works.
 */
static void contain_system_probe(WpeContainSystem *s)
{
 char found[WPE_PATH_SIZE];
 int have_ip;

 memset(s, 0, sizeof *s);
 if (contain_helper_find(found, sizeof found)) {
  contain_path_set(s->helper_found, sizeof s->helper_found, found);
  if (contain_helper_run(found, s->helper, sizeof s->helper,
                         s->helper_refusal, sizeof s->helper_refusal) != 0) {
   s->helper[0] = '\0';       /* no helper this session can run: a view that wants one is refused */
   WPE_FMT_SHOWN(s->helper_stop, "%s", contain_helper_stop);
  } else {
   if (strcmp(s->helper, found) == 0)
    s->helper_found[0] = '\0';    /* the session runs the helper where it lies: there is no copy of it */
   s->supervised = 1;
   contain_lock_probe(s);
  }
 }
 if (!contain_wrapper_find(CONTAIN_BWRAP_NAME, s->bwrap, sizeof s->bwrap)) {
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_NO_BWRAP);
  return;
 }
 s->namespaces = contain_probe_run(s->bwrap, NULL, NULL, 0, NULL);
 if (!s->namespaces) {
  contain_userns_note(s->why, sizeof s->why);
  return;
 }
 wpe_contain_list_free(&contain_layers_asked);      /* another bubblewrap may answer otherwise */
 have_ip = contain_wrapper_find(CONTAIN_IP_NAME, s->ip_path, sizeof s->ip_path);
 if (!contain_wrapper_find(CONTAIN_PASTA_NAME, s->pasta_path, sizeof s->pasta_path))
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_NO_PASTA);
 else if (!have_ip)
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_NO_IP);
 else
  contain_probe_pasta(s);
}

/**
 * contain_force_word - The seam's word that starts with @prefix.
 * @prefix: a word, or the start of one ("abi=").  Return: the text after the
 * prefix, in @buf, and 1; or 0 when no comma-separated word begins that way.
 */
static int contain_force_word(const char *prefix, char *buf, size_t n)
{
 const char *e = getenv(WPE_CONTAIN_ENV_FORCE);
 size_t len = strlen(prefix);

 while (e && *e) {
  size_t word = strcspn(e, ",");

  if (word >= len && strncmp(e, prefix, len) == 0 && word - len + 1 <= n) {
   memcpy(buf, e + len, word - len);
   buf[word - len] = '\0';
   return 1;
  }
  e += word;
  if (*e == ',')
   e++;
 }
 return 0;
}

/** contain_force_is - Does the test seam say @word (one of its comma-separated words, whole)? */
static int contain_force_is(const char *word)
{
 char rest[CONTAIN_FORCE_WORD_MAX];

 return contain_force_word(word, rest, sizeof rest) && rest[0] == '\0';
}

/** contain_force_abi - The version the seam caps Landlock at ("abi=5"), 0 for no cap. */
static int contain_force_abi(void)
{
 char rest[CONTAIN_FORCE_WORD_MAX];

 if (!contain_force_word(WPE_CONTAIN_FORCE_ABI, rest, sizeof rest))
  return 0;
 return (int)strtol(rest, NULL, 10);
}

/** contain_force_start_abi - The version the seam caps a start alone at ("start-abi=5"), 0 for no cap. */
static int contain_force_start_abi(void)
{
 char rest[CONTAIN_FORCE_WORD_MAX];

 if (!contain_force_word(WPE_CONTAIN_FORCE_START_ABI, rest, sizeof rest))
  return 0;
 return (int)strtol(rest, NULL, 10);
}

#define CONTAIN_PROBE_KEY_NO_LANDLOCK 100000    /* the seam's flags, above any version number */
#define CONTAIN_PROBE_KEY_NO_FILTER   200000

/**
 * contain_probe_key - What the seam asks of the helper's probe, as one number.
 *
 * The helper's answer is kept for the session; a test that changes the seam's
 * words (a version cap, no Landlock, no filter) gets a new measurement, never
 * the answer measured under the old ones.
 */
static int contain_probe_key(void)
{
 int key = contain_force_abi();

 if (contain_force_is(WPE_CONTAIN_FORCE_NO_LANDLOCK))
  key += CONTAIN_PROBE_KEY_NO_LANDLOCK;
 if (contain_force_is(WPE_CONTAIN_FORCE_NO_FILTER))
  key += CONTAIN_PROBE_KEY_NO_FILTER;
 return key;
}

/**
 * contain_system_current - Is the kept answer still the system's?
 * Return: 1 when none of the wrappers changed on disk since it was made.
 */
static int contain_system_current(void)
{
 int i;

 if (!contain_sys_valid)
  return 0;
 for (i = 0; i < 3; i++)
  if (!contain_id_current(&contain_sys_ids[i]))
   return 0;
 return 1;
}

/** contain_system_keep - Remember the answer and what it was made from. */
static void contain_system_keep(void)
{
 contain_id_take(&contain_sys_ids[0], contain_sys.bwrap);
 contain_id_take(&contain_sys_ids[1], contain_sys.pasta_path);
 contain_id_take(&contain_sys_ids[2], contain_sys.helper);
 contain_sys_valid = 1;
}

/**
 * contain_system_force - Make an answer smaller, as XWPE_AI_CONTAIN_FORCE asks.
 * @s: the system's answer, changed in place.
 *
 * The one place the test seam lowers what the system gives.
 */
static void contain_system_force(WpeContainSystem *s)
{
 if (contain_force_is(WPE_CONTAIN_FORCE_NONE)) {
  s->namespaces = 0;
  s->pasta = 0;
  s->lock = 0;
  s->lock_held = 0;
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_FORCED);
 }
 if (contain_force_is(WPE_CONTAIN_FORCE_NO_BWRAP)) {
  s->namespaces = 0;
  s->pasta = 0;
  s->bwrap[0] = '\0';                 /* a system with no bubblewrap has none to find, and passt is never looked for */
  s->pasta_path[0] = '\0';
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_NO_BWRAP_FORCED);
 }
 s->lock_abi_cap = contain_force_abi();
 s->lock_start_cap = contain_force_start_abi();
 s->lock_no_landlock = contain_force_is(WPE_CONTAIN_FORCE_NO_LANDLOCK);
 s->lock_no_filter = contain_force_is(WPE_CONTAIN_FORCE_NO_FILTER);
 if (contain_force_is(WPE_CONTAIN_FORCE_NO_PASTA) && s->pasta) {
  s->pasta = 0;                       /* the seam stands for a pasta that is there and fails */
  WPE_FMT_SHOWN(s->why, "%s", CONTAIN_WHY_PASTA_FAILS);
 }
 if (contain_force_is(WPE_CONTAIN_FORCE_NAIVE_PID1)) {
  s->supervised = 0;
  s->naive_pid1 = 1;
 }
}

/* ---- the probe that runs beside the editor ------------------------------------
   Asking what the system can hold starts bubblewrap, pasta, the helper and a
   dozen smaller programs one after the other: under load that is seconds in
   which a dialog that wants only to show the answer would not open.  A
   screen that can show "checking" starts the probe here instead: the editor
   itself is started again in its probe mode (a short run that makes the same
   probe and writes the answer as one line), through the owner of children, and
   the loop takes the line when it comes.  A fresh process, not a copy of the
   editor: the copy of a graphical editor holds locks of its font thread that
   nothing would release.  At most one runs; a second ask joins it.  A command
   that needs the answer before it came waits for it here.  Where the system
   ends a child with its parent (Linux, FreeBSD) a probe out when the editor is
   killed ends with it; on macOS, NetBSD and OpenBSD the owner's ladder ends it
   when the editor ends normally, and after a kill it ends by itself, each step
   it takes being bounded already. */

#define CONTAIN_PROBE_WAIT_MS 60000        /* the most a command waits for the probe that runs (each step is bounded already) */
#define CONTAIN_PROBE_WHAT    "the sandbox probe"
#define CONTAIN_PROBE_MARK    "WPE-PROBE "/* the line of the probe's answer: the mark, the answer as hex, a line end */
#define CONTAIN_HEX_DIGITS    "0123456789abcdef"
#define CONTAIN_NIBBLE_BITS   4
#define CONTAIN_NIBBLE_MASK   0x0f
#define CONTAIN_BYTE_HEX      2            /* hex digits of one byte */
#define CONTAIN_PROBE_OUT_MAX (sizeof(WpeContainSystem) * CONTAIN_BYTE_HEX + 256)   /* the line, with room for words before it */

static int contain_probing;                         /* a probe runs beside the editor */
static WpeContainProbeStart contain_probe_start;    /* how the editor starts its own probe mode (its start plan is the editor's, not ours) */

/**
 * wpe_contain_probe_start_set - Say how the probe beside the editor is started.
 * @fn: starts the command @argv, keeps at most @max bytes of its output and calls the function it is given
 * once from the loop when the command ended; 0 on success.
 *
 * The editor's start plan judges every program it starts; the owner of the containment is linked into
 * programs that have none, so the editor says how at its start.
 */
void wpe_contain_probe_start_set(WpeContainProbeStart fn)
{
 contain_probe_start = fn;
}
static void (*contain_async_done)(void *);          /* told once when the answer is kept */
static void *contain_async_data;

/**
 * contain_probe_hold - The test seam that holds the probe until a row lets it go.
 *
 * The probe's own process waits on the fifo named by "probe-hold=<path>" in
 * XWPE_AI_CONTAIN_FORCE (the test seam's one hold) before it starts, so a row
 * sees the screen while the answer is not there and then lets it come.
 */
static void contain_probe_hold(void)
{
 char path[WPE_PATH_SIZE];

 if (!wpe_test_seams_on() || !contain_force_word(WPE_CONTAIN_FORCE_PROBE_HOLD, path, sizeof path))
  return;
 (void) wpe_test_hold_on_fifo(path, -1, NULL);   /* the test's one hold on a fifo: a byte lets the probe go */
}

/** contain_hex_value - The value of one hex digit, or -1. */
static int contain_hex_value(int c)
{
 const char *at = c ? strchr(CONTAIN_HEX_DIGITS, c) : NULL;

 return at ? (int)(at - CONTAIN_HEX_DIGITS) : -1;
}

/**
 * contain_probe_answer - Read the probe's line in @out into @s.
 * @out: what the probe's run wrote; @s: receives the answer.
 * Return: 1 when the whole answer was there, 0 when it was not (the run was ended, or wrote something else).
 */
static int contain_probe_answer(const char *out, WpeContainSystem *s)
{
 const char *line = strstr(out, CONTAIN_PROBE_MARK);
 unsigned char *dst = (unsigned char *)s;
 size_t i;
 int hi;
 int lo;

 if (!line)
  return 0;
 line += strlen(CONTAIN_PROBE_MARK);
 for (i = 0; i < sizeof *s; i++) {
  hi = contain_hex_value((unsigned char)line[i * CONTAIN_BYTE_HEX]);
  lo = hi < 0 ? -1 : contain_hex_value((unsigned char)line[i * CONTAIN_BYTE_HEX + 1]);
  if (lo < 0)
   return 0;
  dst[i] = (unsigned char)((hi << CONTAIN_NIBBLE_BITS) | lo);
 }
 return 1;
}

/**
 * contain_async_arrived - The owner: the probe's run ended.  Keep its answer when whole, and tell the asker.
 * @status: its wait status; @out, @len: what it wrote.
 *
 * A probe that ended without its whole answer (killed, no memory) leaves nothing
 * kept: the next ask makes it in the editor itself, as before.
 */
static void contain_async_arrived(void *data, int status, const char *out, size_t len)
{
 void (*done)(void *) = contain_async_done;
 void *done_data = contain_async_data;
 WpeContainSystem answer;

 (void)data;
 (void)status;
 (void)len;
 if (contain_probe_answer(out, &answer)) {
  contain_sys = answer;
  contain_system_keep();
 }
 contain_probing = 0;
 contain_async_done = NULL;
 contain_async_data = NULL;
 wpe_child_trace_note("containment probe ended");
 if (done)
  done(done_data);
}

/** contain_async_finished - Has the probe ended (the wait's question)? */
static int contain_async_finished(void)
{
 return !contain_probing;
}

/** contain_self_set - Keep the program at @path by its whole path, which holds when the editor changes its folder. */
static void contain_self_set(const char *path)
{
 char folder[WPE_PATH_SIZE], whole[WPE_PATH_SIZE];

 if (path[0] != '/' && getcwd(folder, sizeof folder) && wpe_path_join(whole, sizeof whole, folder, path) == 0)
  contain_path_set(contain_self, sizeof contain_self, whole);
 else
  contain_path_set(contain_self, sizeof contain_self, path);
}

/**
 * wpe_contain_self_note - Learn the editor's own program, to start it again in its probe mode
 * and to find the helper beside it where the system does not name it.
 * @argv0: the name the editor was started by.
 *
 * With a folder in the name that is the program; with none the program is looked for along PATH,
 * as the system found it.  Not known (a name that is nowhere): no probe runs beside the editor,
 * and what asks for the answer makes it in the editor itself.
 */
void wpe_contain_self_note(const char *argv0)
{
 const char *path = getenv("PATH");
 char candidate[WPE_PATH_SIZE];
 size_t word;

 contain_self[0] = '\0';
 if (!argv0 || !*argv0)
  return;
 if (strchr(argv0, '/')) {
  if (access(argv0, X_OK) == 0)
   contain_self_set(argv0);
  return;
 }
 while (path && *path) {
  word = strcspn(path, ":");
  if (word && word + strlen(argv0) + 2 <= sizeof candidate) {
   WPE_FMT_SHOWN(candidate, "%.*s/%s", (int)word, path, argv0);
   if (access(candidate, X_OK) == 0) {
    contain_self_set(candidate);
    return;
   }
  }
  path += word;
  if (*path == ':')
   path++;
 }
}

/**
 * wpe_contain_probe_main - The editor started in its probe mode: make the probe, write the answer, end.
 * Return: the exit status of the run.
 *
 * The answer is one line, the mark and the bytes of the answer as hex, so what the programs of the
 * probe say on the way cannot be taken for it.
 */
int wpe_contain_probe_main(void)
{
 WpeContainSystem s;
 const unsigned char *src = (const unsigned char *)&s;
 size_t i;

 contain_probe_hold();
 contain_system_probe(&s);
 fputs(CONTAIN_PROBE_MARK, stdout);
 for (i = 0; i < sizeof s; i++) {
  fputc(CONTAIN_HEX_DIGITS[src[i] >> CONTAIN_NIBBLE_BITS], stdout);
  fputc(CONTAIN_HEX_DIGITS[src[i] & CONTAIN_NIBBLE_MASK], stdout);
 }
 fputc('\n', stdout);
 return fflush(stdout) == 0 ? 0 : 1;
}

/**
 * wpe_contain_system_ready - Is the kept answer there, and still the system's?
 *
 * What the user gets: a screen that must not wait for the sandbox's probe
 * asks this first and shows "checking the sandbox..." when it is not.
 */
int wpe_contain_system_ready(void)
{
 return !contain_probing && contain_system_current();
}

/**
 * wpe_contain_system_begin - Start the probe beside the editor, or join the one that runs.
 * @done: called once, from the loop, when the answer is kept (NULL for none); @data: its argument.
 * Return: 1 when a probe runs and @done will be called, 0 when the answer is
 * there already (@done is not called) or no probe could be started (the next
 * wpe_contain_system makes it in the editor).
 */
int wpe_contain_system_begin(void (*done)(void *), void *data)
{
 char *const argv[] = { contain_self, (char *)WPE_CONTAIN_PROBE_ARG, NULL };
 int started;

 if (wpe_contain_system_ready())
  return 0;
 if (contain_probing) {
  contain_async_done = done;            /* two opens in a row: one probe, the later asker told */
  contain_async_data = data;
  return 1;
 }
 if (!contain_self[0])
  return 0;                             /* no program to start again: the asker makes it in the editor */
 if (!contain_probe_start)
  return 0;                             /* nothing to start it with (the helper's own build) */
 contain_async_done = done;
 contain_async_data = data;
 started = contain_probe_start(argv, CONTAIN_PROBE_OUT_MAX, contain_async_arrived, NULL);
 if (started != 0) {
  contain_async_done = NULL;
  contain_async_data = NULL;
  return 0;
 }
 contain_probing = 1;
 wpe_child_trace_note("containment probe started");
 return 1;
}

/** contain_system_probed - Make the kept answer the system's current one. */
static void contain_system_probed(void)
{
 if (contain_probing) {
  /* it is waited for: a command goes on with the answer, the loop serving meanwhile */
  (void) wpe_fd_wait_for(contain_async_finished, CONTAIN_PROBE_WAIT_MS, "the sandbox probe");
 }
 if (!contain_system_current()) {
  contain_system_probe(&contain_sys);
  contain_system_keep();
 }
}

/**
 * wpe_contain_system - What this system can give the assistant's commands.
 * @s: receives it.
 *
 * Probed at the first assistant command of the session and kept; asked again
 * when bwrap, pasta or the helper changed on disk.  XWPE_AI_CONTAIN_FORCE
 * (tests only) makes the answer smaller than the system's.
 */
void wpe_contain_system(WpeContainSystem *s)
{
 contain_system_probed();
 if (contain_sys.supervised && contain_sys.lock_probe_key != contain_probe_key())
  contain_lock_probe(&contain_sys);
 *s = contain_sys;
 contain_system_force(s);
}

#define CONTAIN_NO_KEEPER_TRACE "contain keeper: no helper, so this command is not ended if the editor is killed"
#define CONTAIN_NO_KEEPER_WHY_FMT "contain keeper: the helper found is '%s', its copy stopped at '%s', the editor's program is '%s'"

/** contain_no_keeper_trace - Say in the trace that a command has no keeper, and what the look for its helper came to. */
static void contain_no_keeper_trace(void)
{
 char why[WPE_CONTAIN_NOTE_MAX];

 wpe_child_trace_note(CONTAIN_NO_KEEPER_TRACE);
 WPE_FMT_SHOWN(why, CONTAIN_NO_KEEPER_WHY_FMT, contain_sys.helper_found, contain_sys.helper_stop, contain_self);
 wpe_child_trace_note(why);
}

/**
 * contain_start_policy - What the profile says becomes of an assistant's
 * command: how far a signal reaches, what it leaves running, and the helper
 * that stays beside it and ends it if the editor is killed.
 * @spec: the start, its plan made, so the system has been asked and the helper
 * found; @p: the profile.
 *
 * The helper is the one this session runs, also where no sandbox can be made.
 * With none the command runs as it did and one trace line says so.
 */
static void contain_start_policy(WpeChildSpec *spec, const WpeContainProfile *p)
{
 spec->rest = p->rest;
 spec->reach = p->reach;
 spec->keeper = NULL;
 if (spec->rest != WPE_CHILD_REST_WITH_LEADER && spec->rest != WPE_CHILD_REST_WITH_EDITOR)
  return;
 if (contain_sys.helper[0])
  spec->keeper = contain_sys.helper;
 else
  contain_no_keeper_trace();
}

/**
 * contain_system_for - What this system gives the profile @p.
 * @p: the profile; @s: receives it.
 *
 * Same as wpe_contain_system, except that the test seam never lowers what a hosted program (a profile
 * with the host view) is given outside a test run: a variable left in an environment cannot take away
 * the empty home of a program that holds a login, as Off in the environment cannot (contain_mode_of).
 */
static void contain_system_for(const WpeContainProfile *p, WpeContainSystem *s)
{
 if (contain_lane && contain_lane->reading_valid) {
  *s = contain_lane->reading;             /* a lane's report and start hold the command by the reading its check took */
  return;
 }
 contain_system_reads++;
 if (p && p->view == WPE_CONTAIN_VIEW_HOST && !wpe_test_seams_on()) {
  contain_system_probed();
  *s = contain_sys;
  return;
 }
 wpe_contain_system(s);
}

/** wpe_contain_test_system_reads - How many times the owner read what the system gives (the unit tests count them). */
unsigned wpe_contain_test_system_reads(void)
{
 return contain_system_reads;
}

/* ---- what each profile is shown ------------------------------------------------ */

/* The folders under the user's home that toolchains live in: shown read-only
   when they are there, so an empty home does not mean a compiler, an
   interpreter or a module cache that cannot be found. */
static const char *const contain_toolchain_homes[] = {
 ".cargo", ".rustup", ".sdkman", ".nvm", ".local/bin", ".local/share/pipx", ".local/share/uv/tools",
 ".local/share/uv/python", ".pyenv", "go",
 ".local/lib",            /* the modules of the tools in ~/.local/bin (pip --user) */
 ".asdf", ".volta", ".bun", ".nodenv", ".local/share/mise", ".local/share/pnpm",
 NULL
};

/* The folders under the user's home where the build tools keep what they downloaded, and nothing else: their
   settings and logins lie beside these and are never listed here.  A command of the assistant gets each one
   with a private layer over it (contain_caches_make), a hosted engine gets it read-only. */
typedef struct {
 const char *tool;        /* as the pane names it */
 const char *folder;      /* below the home */
 int own_programs;        /* the user's own formatter and git's filters read it too, read-only */
} ContainToolCache;

static const ContainToolCache contain_tool_caches[] = {
 { "Gradle",   ".gradle/caches", 0 },
 { "Gradle",   ".gradle/wrapper", 0 },
 { "npm",      ".npm/_cacache", 0 },
 { "coursier", ".cache/coursier", 0 },
 { "sbt",      ".sbt/boot", 0 },
 { "Ivy",      ".ivy2/cache", 0 },
 { "Ivy",      ".ivy2/local", 0 },
 { "Maven",    ".m2/repository", 1 },      /* ~/.m2 itself keeps the settings and stays hidden */
 { NULL, NULL, 0 }
};

/* The variables a tool must be told, because it looks below XDG_CACHE_HOME, which is elsewhere in a sandbox. */
typedef struct {
 const char *env;
 const char *folder;      /* below the home; the variable is given when the tool's cache is shown */
} ContainToolCacheEnv;

static const ContainToolCacheEnv contain_tool_cache_env[] = {
 { "COURSIER_CACHE",         ".cache/coursier/v1" },
 { "COURSIER_ARCHIVE_CACHE", ".cache/coursier/arc" },
 { NULL, NULL }
};

/* The files under the home a toolchain reads to choose its version: shown read-only beside the folders. */
static const char *const contain_toolchain_files[] = { ".tool-versions", NULL };

/* Hidden in every sandbox whatever is bound over them: the places a home
   keeps credentials in.  Relative to the home. */
static const char *const contain_mask_home[] = {
 ".ssh", ".gnupg", ".aws", ".kube", ".docker", ".netrc", ".git-credentials",
 ".password-store", ".local/share/keyrings", ".mozilla", ".npmrc", ".pypirc",
 ".cargo/credentials", ".cargo/credentials.toml", ".qwen", ".codex",
 ".azure", ".vault-token", ".terraform.d", "snap/firefox",
 ".bash_history", ".zsh_history", ".python_history", ".local/share/fish/fish_history",
 ".psql_history", ".mysql_history", ".node_repl_history",
 ".pgpass", ".my.cnf", ".mylogin.cnf", ".Xauthority", ".gem/credentials", ".m2/settings.xml", ".m2/settings-security.xml",
 ".gradle/gradle.properties", ".gradle/init.gradle", ".gradle/init.gradle.kts", ".gradle/init.d",
 ".gradle/caches/cc-keystore",         /* the key of what Gradle keeps encrypted in a project (contain_install_secrets has the rest) */
 ".ivy2/.credentials", ".ivy2/ivysettings.xml", ".sbt/.credentials", ".sbt/credentials", ".sbt/sonatype_credentials",
 ".sbt/1.0/credentials.sbt", ".npm/_logs", ".local/share/scalacli/secrets", ".xwperc",
 ".thunderbird", ".claws-mail", ".local/share/evolution", ".mail", "Mail", "Maildir", ".msmtprc", ".mbsyncrc", ".fetchmailrc",
 ".offlineimaprc",
 ".cache/huggingface/token", ".cache/huggingface/stored_tokens", ".huggingface", ".composer/auth.json", ".pip", ".yarnrc.yml",
 ".s3cfg", ".boto", ".oci", ".terraformrc", ".databrickscfg", ".gemini", ".bundle/config", ".nuget/NuGet",
 ".local/share/uv/credentials", ".Renviron",
 ".wastebasket",          /* what the user removed, and what a revert took away: it can come from any folder */
 NULL
};
/* The same, relative to the configuration folder. */
static const char *const contain_mask_config[] = {
 "gh", "chromium", "google-chrome", "glab-cli", "gcloud", "BraveSoftware", "vivaldi", "rclone", "op", "hub", "Bitwarden",
 "Bitwarden CLI", "keepassxc", "evolution", "msmtp", "containers/auth.json", "git/credentials",
 "coursier/credentials.properties", "composer/auth.json", "pypoetry/auth.toml", "pip", "github-copilot", "hcloud", "doctl",
 "sops", "helm/registry", NULL
};
#define CONTAIN_MASK_CLAUDE_PREFIX ".claude"   /* ~/.claude, ~/.claude.json and what is kept beside them */
#define CONTAIN_GNUPG_NAME ".gnupg"
#define CONTAIN_RUNTIME_ENV "XDG_RUNTIME_DIR"
#define CONTAIN_GITCONFIG_NAME ".gitconfig"
#define CONTAIN_SSH_SOCK_ENV "SSH_AUTH_SOCK"
#define CONTAIN_GNUPG_RUN_DIR "gnupg"          /* below the runtime folder: gpg-agent's sockets */

/** contain_exists - Is there anything at @path (a link counts)? */
static int contain_exists(const char *path)
{
 struct stat st;

 return lstat(path, &st) == 0;
}

/** contain_is_folder - Is @path a folder (a link to one counts)? */
static int contain_is_folder(const char *path)
{
 struct stat st;

 return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/** contain_list_add_existing - Add @path when something is there to bind. */
static int contain_list_add_existing(WpeContainList *l, const char *path)
{
 char real[WPE_PATH_SIZE];

 if (!path[0] || !contain_exists(path))
  return 0;
 if (realpath(path, real) && strlen(real) < WPE_PATH_SIZE)
  return wpe_contain_list_add(l, real);
 return wpe_contain_list_add(l, path);
}

/** contain_under_any - Does @path lie at or inside one folder of @l? */
static int contain_under_any(const WpeContainList *l, const char *path)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (contain_inside(path, l->v[i]))
   return 1;
 return 0;
}

/** contain_any_under - Does one folder of @l lie at or inside @path? */
static int contain_any_under(const WpeContainList *l, const char *path)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (contain_inside(l->v[i], path))
   return 1;
 return 0;
}

/** contain_bound_under - Is @path inside anything the view binds? */
static int contain_bound_under(const WpeContainView *v, const char *path)
{
 return contain_under_any(&v->roots, path) || contain_under_any(&v->grants, path) ||
        contain_under_any(&v->rw, path) || contain_under_any(&v->ro, path) ||
        contain_under_any(&v->caches, path) ||
        contain_under_any(&v->swap_src, path);       /* a swapped folder is shown too, at its target */
}

/** contain_bound_holds - Does the view bind something inside @path (a mask there would hide it)? */
static int contain_bound_holds(const WpeContainView *v, const char *path)
{
 return contain_any_under(&v->roots, path) || contain_any_under(&v->grants, path) ||
        contain_any_under(&v->rw, path) || contain_any_under(&v->ro, path) ||
        contain_any_under(&v->swap_src, path);
}

/**
 * contain_mask_add - Hide @path, when hiding it changes what the command sees.
 * @v: the view; @path: a credential place.
 *
 * A path nothing bound contains is not there already (the home is empty), and
 * a path that holds a bound folder is one the user chose to work in: neither
 * is masked.  A folder is hidden by an empty one, a file by an empty file.
 */
static int contain_mask_add(WpeContainView *v, const char *path)
{
 char real[WPE_PATH_SIZE];
 struct stat st;

 if (!path[0] || lstat(path, &st) != 0)
  return 0;
 if (!realpath(path, real))
  contain_path_set(real, sizeof real, path);
 if (!contain_bound_under(v, real) || contain_bound_holds(v, real) || strcmp(real, v->engine_dir) == 0)
  return 0;                       /* the engine's own folder is its login: what of it is held, its view says */
 if (S_ISDIR(st.st_mode) || (S_ISLNK(st.st_mode) && contain_is_folder(path)))
  return wpe_contain_list_add(&v->mask_dirs, real);
 return wpe_contain_list_add(&v->mask_files, real);
}

/** contain_join_add - Hide @home/@rel. */
static int contain_mask_home_entry(WpeContainView *v, const char *base, const char *rel)
{
 char path[WPE_PATH_SIZE];

 if (wpe_path_join(path, sizeof path, base, rel) != 0)
  return 0;
 return contain_mask_add(v, path);
}

/** contain_mask_by_name - Is this entry of a home a credential place by its name: ~/.claude*, or a password database? */
static int contain_mask_by_name(const char *name)
{
 const char *end = strrchr(name, '.');

 return strncmp(name, CONTAIN_MASK_CLAUDE_PREFIX, strlen(CONTAIN_MASK_CLAUDE_PREFIX)) == 0 ||
        (end && (strcmp(end, ".kdbx") == 0 || strcmp(end, ".kdb") == 0));
}

/** contain_mask_claude - Hide every ~/.claude* the home holds (the login, the settings, the history) and each password database. */
static int contain_mask_claude(WpeContainView *v, const char *home)
{
 struct dirent *e;
 DIR *d = opendir(home);
 int rc = 0;

 if (!d)
  return 0;
 while (rc == 0 && (e = readdir(d)) != NULL)
  if (contain_mask_by_name(e->d_name))
   rc = contain_mask_home_entry(v, home, e->d_name);
 closedir(d);
 return rc;
}

/**
 * contain_config_home - The folder the user's configuration lives in, from the
 * one resolver of the editor's places (never spelled here).
 * @out, @n: receive it.
 * Return: 1 when the editor has a configuration folder.
 */
static int contain_config_home(char *out, size_t n)
{
 char own[WPE_PATH_SIZE], *slash;

 if (wpe_config_dir(own, sizeof own) != 0)
  return 0;
 slash = strrchr(own, '/');
 if (!slash || slash == own)
  return 0;
 *slash = '\0';
 return wpe_path_copy(out, n, own) == 0;
}

/** contain_config_default - The home's own .config, when XDG_CONFIG_HOME names another folder.  Return: 1 then. */
static int contain_config_default(const char *home, char *out, size_t n)
{
 char cfg[WPE_PATH_SIZE];

 return home[0] && wpe_config_base_below(home, out, n) == 0 &&
        (!contain_config_home(cfg, sizeof cfg) || strcmp(cfg, out) != 0);
}

/** contain_mask_config_below - Hide the credential places below the configuration folder @cfg. */
static int contain_mask_config_below(WpeContainView *v, const char *cfg)
{
 int i;

 for (i = 0; contain_mask_config[i]; i++)
  if (contain_mask_home_entry(v, cfg, contain_mask_config[i]))
   return -1;
 return 0;
}

/**
 * The logins a version manager keeps inside one of its installs: every folder of @installs, below
 * the home, holds the file @leaf.
 */
static const struct {
 const char *installs, *leaf;
} contain_install_secrets[] = {
 { ".asdf/installs/rust", "credentials.toml" }, { ".asdf/installs/rust", "credentials" },
 { ".asdf/installs/nodejs", "etc/npmrc" },
 { ".local/share/mise/installs/node", "etc/npmrc" }, { ".local/share/mise/installs/nodejs", "etc/npmrc" },
 { ".nodenv/versions", "etc/npmrc" }, { ".volta/tools/image/node", "etc/npmrc" },
 { ".nvm/versions/node", "etc/npmrc" }, { ".local/share/pnpm/nodejs", "etc/npmrc" },
 { ".pyenv/versions", "pip.conf" }, { ".local/share/mise/installs/python", "pip.conf" },
 { ".asdf/installs/python", "pip.conf" }, { ".local/share/uv/python", "pip.conf" },
 { ".volta/tools/image/npm", "etc/npmrc" }, { ".volta/tools/image/npm", "npmrc" },
 { ".local/share/pnpm/global", ".npmrc" }, { ".sdkman/candidates/maven", "conf/settings.xml" },
 { ".gradle/caches", "cc-keystore" },          /* one for each version of Gradle */
 { ".sbt", "credentials.sbt" }, { ".sbt", "plugins/credentials.sbt" }, { ".sbt", "sonatype.sbt" }
};
#define CONTAIN_PYENV_INSTALLS  ".pyenv/versions"
#define CONTAIN_PYENV_ENVS      "envs"       /* a virtualenv of pyenv lies below the version it was made from */
#define CONTAIN_INSTALL_SECRETS (sizeof contain_install_secrets / sizeof contain_install_secrets[0])

/** contain_mask_in_installs - Hide the file @leaf of every folder in @installs. */
static int contain_mask_in_installs(WpeContainView *v, const char *installs, const char *leaf)
{
 char one[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 struct dirent *e;
 DIR *d = opendir(installs);
 int rc = 0;

 while (d && rc == 0 && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 &&
      wpe_path_join(one, sizeof one, installs, e->d_name) == 0 &&
      wpe_path_join(file, sizeof file, one, leaf) == 0)
   rc = contain_mask_add(v, file);
 if (d)
  closedir(d);
 return rc;
}

/** contain_mask_virtualenvs - Hide the file @leaf of every virtualenv pyenv keeps below a version in @installs. */
static int contain_mask_virtualenvs(WpeContainView *v, const char *installs, const char *leaf)
{
 char one[WPE_PATH_SIZE], envs[WPE_PATH_SIZE];
 struct dirent *e;
 DIR *d = opendir(installs);
 int rc = 0;

 while (d && rc == 0 && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 &&
      wpe_path_join(one, sizeof one, installs, e->d_name) == 0 &&
      wpe_path_join(envs, sizeof envs, one, CONTAIN_PYENV_ENVS) == 0)
   rc = contain_mask_in_installs(v, envs, leaf);
 if (d)
  closedir(d);
 return rc;
}

/** contain_mask_install_secrets - Hide every login kept inside an install under @home. */
static int contain_mask_install_secrets(WpeContainView *v, const char *home)
{
 char dir[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; home[0] && i < CONTAIN_INSTALL_SECRETS; i++)
  if (wpe_path_join(dir, sizeof dir, home, contain_install_secrets[i].installs) == 0 &&
      contain_mask_in_installs(v, dir, contain_install_secrets[i].leaf))
   return -1;
 if (home[0] && wpe_path_join(dir, sizeof dir, home, CONTAIN_PYENV_INSTALLS) == 0)
  return contain_mask_virtualenvs(v, dir, "pip.conf");
 return 0;
}

/**
 * contain_masks_make - Fill in the masks: the credential places the home and
 * the configuration folder hold, the editor's own folders, and the runtime folder.
 * @v: the view, its places already bound; @p: the profile (a gpg-signing
 * commit shows ~/.gnupg instead of hiding it).
 * Return: 0, or -1 out of memory.
 */
static int contain_masks_make(WpeContainView *v, const WpeContainProfile *p)
{
 char own[WPE_PATH_SIZE], cfg[WPE_PATH_SIZE];
 const char *run = getenv(CONTAIN_RUNTIME_ENV);
 int i;

 if (contain_mask_install_secrets(v, v->home))
  return -1;
 if (contain_config_default(v->home, cfg, sizeof cfg) && contain_mask_config_below(v, cfg))
  return -1;
 if (v->home[0]) {
  for (i = 0; contain_mask_home[i]; i++) {
   if (p->signing == WPE_CONTAIN_SIGN_GPG && strcmp(contain_mask_home[i], CONTAIN_GNUPG_NAME) == 0)
    continue;
   if (contain_mask_home_entry(v, v->home, contain_mask_home[i]))
    return -1;
  }
  if (contain_mask_claude(v, v->home))
   return -1;
 }
 if (contain_config_home(cfg, sizeof cfg) && contain_mask_config_below(v, cfg))
  return -1;
 if (wpe_config_dir(own, sizeof own) == 0 && contain_mask_add(v, own))
  return -1;
 if (contain_state[0] && contain_mask_add(v, contain_state))
  return -1;
 if (contain_layer_mask(v))                  /* every editor's downloads */
  return -1;
 if (wpe_home_state_dir(own, sizeof own) == 0 && contain_mask_add(v, own))
  return -1;
 if (run && run[0] == '/' && contain_mask_add(v, run))
  return -1;
 return 0;
}

/**
 * contain_root_add - Show a workspace folder, once, at its real path.
 * @path: the folder as the editor knows it.
 *
 * The name a link gives the folder is made after every bind, by
 * contain_link_name: a place bound under two names shows through the second
 * what the mask hid at the first.
 * Return: 0, or -1 out of memory.
 */
static int contain_root_add(WpeContainView *v, const char *path)
{
 return contain_list_add_existing(&v->roots, path) ? -1 : 0;
}

/** contain_bound_any - Is @path at or under any place the view binds? */
static int contain_bound_any(const WpeContainView *v, const char *path)
{
 return contain_bound_under(v, path) || contain_under_any(&v->system, path);
}

/**
 * contain_link_name - Make a name the editor uses for a folder reach the
 * folder bound at its real path.
 * @v: the view, every place bound; @name: the folder as the editor names it
 * (a link, or the path of one).
 *
 * The editor's commands say `cd <folder>` with the name the user opened it
 * by.  Where the name's own folder is not shown, a link is made there
 * (--symlink, after the masks); where it is inside a place shown, the link on
 * disk serves; never a second mount of the same folder.
 * Return: 0, or -1 out of memory.
 */
static int contain_link_name(WpeContainView *v, const char *name)
{
 char real[WPE_PATH_SIZE];
 struct stat st;

 if (!name || name[0] != '/' || lstat(name, &st) != 0 || !S_ISLNK(st.st_mode) || !realpath(name, real))
  return 0;
 if (!contain_bound_any(v, real) && strcmp(real, v->home) != 0)
  return 0;
 return contain_link_lay(v, name, real);
}

/**
 * contain_link_lay - Lay the link @name -> @real, unless the folder @name is in is shown and holds it already.
 * Return: 0, or -1 out of memory.
 */
static int contain_link_lay(WpeContainView *v, const char *name, const char *real)
{
 char parent[WPE_PATH_SIZE], *slash;

 contain_path_set(parent, sizeof parent, name);
 slash = strrchr(parent, '/');
 if (!slash || slash == parent)
  return 0;
 *slash = '\0';
 if (contain_bound_any(v, parent))
  return 0;
 return contain_name_lay_link(v, name, real) < 0 ? -1 : 0;
}

/**
 * contain_link_way - Make a shown file open by its name, whichever part of the name below the home is a link.
 * @v: the view, every place bound; @name: the file as git names it.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: git reads his settings in the sandbox when a folder of them is a link, ~/.config kept with
 * his dotfiles.  Each link on the way gets a link of its own, at the place the way has reached by then.
 */
static int contain_link_way(WpeContainView *v, const char *name)
{
 char at[WPE_PATH_SIZE], next[WPE_PATH_SIZE], end[WPE_PATH_SIZE], *slash;
 const char *home = v->home_name[0] && contain_inside(name, v->home_name) ? v->home_name : v->home;
 const char *p;
 struct stat st;
 size_t n;

 if (!home[0] || !contain_inside(name, home))
  return contain_link_name(v, name);
 if (!realpath(name, end) || !contain_bound_any(v, end))
  return 0;
 contain_path_set(at, sizeof at, v->home);
 for (p = name + strlen(home); *p; p += n) {
  p += strspn(p, "/");
  n = strcspn(p, "/");
  if (n == 0 || (n == 1 && p[0] == '.'))
   continue;
  if (n == 2 && p[0] == '.' && p[1] == '.') {
   slash = strrchr(at, '/');
   if (slash && slash != at)
    *slash = '\0';
   continue;
  }
  if (WPE_FMT_WHOLE(next, "%s/%.*s", at, (int) n, p) != WPE_FMT_OK || lstat(next, &st) != 0)
   return 0;
  if (!S_ISLNK(st.st_mode)) {
   contain_path_set(at, sizeof at, next);
   continue;
  }
  if (!realpath(next, at))
   return 0;
  if (contain_link_lay(v, next, at) != 0)
   return -1;
 }
 return 0;
}

/** contain_links_make - The names the editor knows its workspace by, as links after the masks. */
static int contain_links_make(WpeContainView *v, const WpeChildSpec *spec)
{
 char here[WPE_PATH_SIZE];
 const char *start = contain_workspace_of(spec, here, sizeof here);

 if (start && contain_link_name(v, start))
  return -1;
 if (contain_root[0] && contain_link_name(v, contain_root))
  return -1;
 return v->home_name[0] ? contain_link_name(v, v->home_name) : 0;
}

/** contain_roots_make - The workspace: where the editor was started, and the checkpoint's folder. */
static int contain_roots_make(WpeContainView *v, const WpeChildSpec *spec)
{
 char here[WPE_PATH_SIZE];
 const char *start = contain_workspace_of(spec, here, sizeof here);

 if (start && contain_root_add(v, start))
  return -1;
 if (contain_root[0] && contain_root_add(v, contain_root))
  return -1;
 if (start)
  contain_path_set(v->chdir, sizeof v->chdir, start);
 contain_roots_gate(v);
 return 0;
}

/* The ways a user chooses a folder to read, as the refusal names them. */
#define CONTAIN_KEY_READ  "AIContainRead"
#define CONTAIN_KEY_GRANT "Read access"

/**
 * contain_read_folder_add - Show a folder the user chose to read, or remember why it may not be shown.
 * @v: the view; @list: where the folder goes (read-only places or grants); @path: the folder as chosen;
 * @key: how it was chosen, for the refusal.  Return: 0, or -1 out of memory.
 *
 * What the user gets: the home, listed to read, is shown read-only with every credential place masked,
 * whatever the workspace.  A folder that is "/" or holds the home and other homes is never shown; the
 * start is refused with the key, the folder and the reason, not with a bare failure.
 */
static int contain_read_folder_add(WpeContainView *v, WpeContainList *list, const char *path, const char *key)
{
 char real[WPE_PATH_SIZE];
 const char *why;

 if (!path[0] || !realpath(path, real))
  return 0;
 why = contain_place_why_not(v, real, 1);
 if (why) {
  contain_host_refuse(v, real, why, key);
  return 0;
 }
 if (contain_credential_listed_note(v, real))
  return -1;
 return contain_list_add_existing(list, real) ? -1 : 0;
}

/** contain_grants_make - The folders the user granted for reading, shown read-only. */
static int contain_grants_make(WpeContainView *v)
{
 char **dirs = NULL;
 int n, i, rc = 0;

 if (!contain_grants_fn)
  return 0;
 n = contain_grants_fn(&dirs);
 for (i = 0; i < n && rc == 0; i++)
  if (!contain_under_any(&v->roots, dirs[i]))
   rc = contain_read_folder_add(v, &v->grants, dirs[i], CONTAIN_KEY_GRANT);
 for (i = 0; i < n; i++)
  free(dirs[i]);
 free(dirs);
 return rc;
}

/* ---- class D: a place the editor derives and shows read-only ---------------- */

/** contain_components - How many folders deep @path is ("/" is 0). */
static int contain_components(const char *path)
{
 int n = 0;

 for (; *path; path++)
  if (*path == '/' && path[1] && path[1] != '/')
   n++;
 return n;
}

/** contain_dirname_is - Is the folder holding @a also the folder holding @b? */
static int contain_dirname_is(const char *a, const char *b)
{
 const char *sa = strrchr(a, '/'), *sb = strrchr(b, '/');

 if (!sa || !sb || sa == a || sb == b)
  return 0;
 return (sa - a) == (sb - b) && strncmp(a, b, (size_t)(sa - a)) == 0;
}

/** contain_parent_is - Is @dir the folder that directly holds @path? */
static int contain_parent_is(const char *path, const char *dir)
{
 const char *slash = strrchr(path, '/');
 size_t n = strlen(dir);

 return slash && slash != path && (size_t)(slash - path) == n && strncmp(path, dir, n) == 0;
}

/** contain_is_toolchain_home - Is @path directly below @home and in the toolchain table? */
static int contain_is_toolchain_home(const char *home, const char *path)
{
 char dir[WPE_PATH_SIZE];
 int i;

 for (i = 0; contain_toolchain_homes[i]; i++)
  if (wpe_path_join(dir, sizeof dir, home, contain_toolchain_homes[i]) == 0 && strcmp(dir, path) == 0)
   return 1;
 return 0;
}

/** contain_gate_base_add - Remember an XDG base as named and as it really is (a place that holds either is refused). */
static void contain_gate_base_add(WpeContainView *v, const char *base)
{
 char real[WPE_PATH_SIZE];

 wpe_contain_list_add(&v->gate_bases, base);
 if (realpath(base, real))
  wpe_contain_list_add(&v->gate_bases, real);
}

/**
 * contain_gate_bases_of - Remember the folders where @home keeps the XDG data (the configuration, data, state
 * and cache bases), from their variables (the process's own home) and from their defaults below @home.
 *
 * Those folders hold what the user's programs keep for themselves: a shell's history, an application's
 * tokens, a keyring.  A derived place that holds one shows all of it, whether or not a keyring folder is
 * named.  The bases come from the one resolver of the editor's places.
 */
static void contain_gate_bases_of(WpeContainView *v, const char *home)
{
 char base[WPE_PATH_SIZE];
 int which;

 for (which = 0; which < WPE_XDG_BASES; which++) {
  if (wpe_xdg_base(which, home, 1, base, sizeof base) == 0)
   contain_gate_base_add(v, base);
  if (wpe_xdg_base(which, home, 0, base, sizeof base) == 0)
   contain_gate_base_add(v, base);
 }
}

static unsigned contain_gate_lookups;   /* times a view read the homes and bases for its place gate (a test counts them) */

/**
 * contain_gate_prepare - Read, once for a view, what the place gate compares a place with.
 * @v: the view.
 *
 * What the user gets: a PATH folder with thousands of links does not make the editor resolve the homes, the
 * XDG bases and the configuration home again for each link, which froze it for seconds on every start.
 */
static void contain_gate_prepare(WpeContainView *v)
{
 char pw[WPE_PATH_SIZE], real[WPE_PATH_SIZE], *copy;
 size_t i, n;

 if (v->gate_made)
  return;
 v->gate_made = 1;
 contain_gate_lookups++;
 if (v->home[0])
  wpe_contain_list_add(&v->gate_homes, v->home);
 if (wpe_user_database_home(pw, sizeof pw) == 0 && realpath(pw, real))
  wpe_contain_list_add(&v->gate_homes, real);
 for (i = 0, n = v->gate_homes.n; i < n; i++) {
  copy = strdup(v->gate_homes.v[i]);
  if (copy)
   contain_gate_bases_of(v, copy);
  free(copy);
 }
 if (!contain_config_home(v->gate_config, sizeof v->gate_config))
  v->gate_config[0] = '\0';
}

/** contain_mask_probe_add - Remember the real path of @path when something is there. */
static void contain_mask_probe_add(WpeContainView *v, const char *path)
{
 char real[WPE_PATH_SIZE];

 if (path[0] && realpath(path, real))
  wpe_contain_list_add(&v->mask_probe, real);
}

/** contain_mask_probe_home - Remember the places the masks hide below @home (the table and ~/.claude*). */
static void contain_mask_probe_home(WpeContainView *v, const char *home)
{
 char m[WPE_PATH_SIZE];
 struct dirent *e;
 DIR *d;
 int i;

 for (i = 0; contain_mask_home[i]; i++)
  if (wpe_path_join(m, sizeof m, home, contain_mask_home[i]) == 0)
   contain_mask_probe_add(v, m);
 d = opendir(home);
 while (d && (e = readdir(d)) != NULL)
  if (contain_mask_by_name(e->d_name) && wpe_path_join(m, sizeof m, home, e->d_name) == 0)
   contain_mask_probe_add(v, m);
 if (d)
  closedir(d);
}

/** contain_mask_probe_config - Remember the places the masks hide below the configuration folder @cfg. */
static void contain_mask_probe_config(WpeContainView *v, const char *cfg)
{
 char m[WPE_PATH_SIZE];
 int i;

 for (i = 0; contain_mask_config[i]; i++)
  if (wpe_path_join(m, sizeof m, cfg, contain_mask_config[i]) == 0)
   contain_mask_probe_add(v, m);
}

/**
 * contain_mask_probe_make - Read once the real paths every mask of contain_masks_make hides.
 * @v: the view; @home: its home, or "" (an engine's host view has none).
 *
 * What the user gets: the gate that decides which folders a sandbox may show asks the same list the
 * masks hide, so a folder that is one of your credential places (or lies inside one) is never shown
 * by listing it or by putting it on the PATH.  The two readers differ in one way: the masks take the
 * profile's gpg exception, this list does not.
 */
static void contain_mask_probe_make(WpeContainView *v, const char *home)
{
 char own[WPE_PATH_SIZE], cfg[WPE_PATH_SIZE], m[WPE_PATH_SIZE];

 v->mask_probe_made = 1;
 if (home[0])
  contain_mask_probe_home(v, home);
 if (contain_config_home(cfg, sizeof cfg))
  contain_mask_probe_config(v, cfg);
 if (contain_config_default(home, m, sizeof m))
  contain_mask_probe_config(v, m);
 if (wpe_config_dir(own, sizeof own) == 0)
  contain_mask_probe_add(v, own);
 if (wpe_home_state_dir(own, sizeof own) == 0)
  contain_mask_probe_add(v, own);
 contain_mask_probe_add(v, contain_state);
}

/** contain_mask_is_own - Is the hidden place @masked one the table names inside the folder @own below @home (~/.cargo's login)? */
static int contain_mask_is_own(const char *home, const char *own, const char *masked)
{
 char path[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 size_t len = own ? strlen(own) : 0;
 int i;

 for (i = 0; own && contain_mask_home[i]; i++)
  if (strncmp(contain_mask_home[i], own, len) == 0 && contain_mask_home[i][len] == '/' &&
      wpe_path_join(path, sizeof path, home, contain_mask_home[i]) == 0 && realpath(path, real) && strcmp(real, masked) == 0)
   return 1;
 return 0;
}

/**
 * contain_mask_hit - Does @path hold a place the masks hide, or lie inside one?
 * @own: the folder below @home that led to @path, or NULL.  What is hidden inside that folder by its own
 * name stays hidden in the view, so it does not count.
 */
static int contain_mask_hit(WpeContainView *v, const char *home, const char *path, const char *own)
{
 size_t i;

 if (!v->mask_probe_made)
  contain_mask_probe_make(v, home);
 for (i = 0; i < v->mask_probe.n; i++)
  if (contain_inside(path, v->mask_probe.v[i]) ||
      (contain_inside(v->mask_probe.v[i], path) && !contain_mask_is_own(home, own, v->mask_probe.v[i])))
   return 1;
 return 0;
}

/**
 * contain_place_narrow - Is a place the editor derived narrow enough to show nothing the empty home hides?
 * @v: the view so far; @path: its real path; @path_folder: it is a folder of
 * the user's own PATH (a program folder directly below the home is the user's
 * choice there); @own: the folder below the home that led there (contain_mask_hit), or NULL.
 *
 * Refused: "/" and the first level; a home (the process's and the password
 * file's), a folder above one, another user's home beside it; a folder directly
 * below a home that is not a toolchain home; an XDG base folder or one above
 * it; a place that holds a masked place or lies inside one.
 * Return: 1 when it is.
 */
static int contain_place_narrow(WpeContainView *v, const char *path, int path_folder, const char *own)
{
 size_t i;

 if (contain_components(path) < 2 || contain_name_why_place(v, path))
  return 0;
 contain_gate_prepare(v);
 for (i = 0; i < v->gate_homes.n; i++) {
  const char *home = v->gate_homes.v[i];

  if (contain_inside(home, path) || contain_dirname_is(path, home))
   return 0;
  if (!path_folder && contain_parent_is(path, home) && !contain_is_toolchain_home(home, path))
   return 0;
 }
 for (i = 0; i < v->gate_bases.n; i++)
  if (contain_inside(v->gate_bases.v[i], path))
   return 0;
 if (v->gate_config[0] && contain_inside(v->gate_config, path))
  return 0;
 return !v->home[0] || !contain_mask_hit(v, v->home, path, own);
}

/** contain_above_writable - Does @path hold a folder the command can write, or is it one? */
static int contain_above_writable(const WpeContainView *v, const char *path)
{
 return contain_any_under(&v->roots, path) || contain_any_under(&v->rw, path);
}

/**
 * contain_place_gate - May a place the editor derived (a PATH folder, an
 * install folder, a toolchain home) be shown read-only?
 * @v: the view so far; @path: its real path; @path_folder: see contain_place_narrow.
 *
 * Refused: a place that is not narrow, and one that lies above a writable place.
 * Return: 1 when it may be shown.
 */
static int contain_place_gate(WpeContainView *v, const char *path, int path_folder)
{
 return contain_place_narrow(v, path, path_folder, NULL) && !contain_above_writable(v, path);
}

/**
 * contain_target_shown - Is the place a PATH link leads to already there for the command?
 * @v: the view; @real: the target's real path.
 * Return: 1 when a place the view binds or a system folder shows it (the assistant's view) or, in the
 * host view, when it is not hidden by an emptied folder.  The host view lists no system folders, so
 * the question there is the owner's own.
 *
 * What the user gets: a program on the PATH that is a link into the workspace or into a folder the
 * user listed leaves that folder as the user chose it (writable stays writable), not shown again
 * read-only.
 */
static int contain_target_shown(const WpeContainView *v, const char *real)
{
 if (v->host_files)
  return !contain_view_hides(v, real);
 return contain_bound_any(v, real);
}

static unsigned contain_gate_calls;     /* times the gate judged a PATH link's target folder (a test counts them) */

/**
 * contain_link_gate - Ask the place gate about the folder a PATH link leads to, once per folder.
 * @v: the view; @dir: the folder.  Return: 1 when it may be shown.
 *
 * What the user gets: a PATH folder of thousands of links that lead into a few folders is judged once
 * for each of those folders, so the editor does not stop for seconds on every tool start.  A folder the
 * gate refused is remembered; one it allowed is in the view's places and is skipped before this call.
 */
static int contain_link_gate(WpeContainView *v, const char *dir)
{
 size_t i;

 for (i = 0; i < v->gate_refused.n; i++)
  if (strcmp(v->gate_refused.v[i], dir) == 0)
   return 0;
 contain_gate_calls++;
 if (contain_place_gate(v, dir, 0))
  return 1;
 wpe_contain_list_add(&v->gate_refused, dir);
 return 0;
}

#define CONTAIN_LINK_TREE_BIN "bin"     /* the PATH folder name whose parent is a tool's own install tree */

/**
 * contain_link_tree_is_settings - Is @tree a settings folder itself: an XDG base folder or the
 * configuration home?
 * @v: the view; @tree: a real path.  Return: 1 when it is.
 *
 * What the user gets: ~/.config/bin on the PATH does not make every program's settings a tool's own
 * tree, so its links show no other program's tokens.  A tree inside a settings folder (a tool's own,
 * ~/.config/composer/vendor) is a tree as any other.
 */
static int contain_link_tree_is_settings(WpeContainView *v, const char *tree)
{
 size_t i;

 contain_gate_prepare(v);
 for (i = 0; i < v->gate_bases.n; i++)
  if (strcmp(tree, v->gate_bases.v[i]) == 0)
   return 1;
 return v->gate_config[0] && strcmp(tree, v->gate_config) == 0;
}

/**
 * contain_link_tree - The folder tree a PATH folder's links may lead into.
 * @v: the view; @folder: the PATH folder (real path); @tree: receives the tree.
 * Return: 1 with @tree set, or 0 when the folder has no tree: it is not named bin, its parent is "/"
 * or a first-level folder, a home, a folder above one or another user's home beside it, a place the
 * view hides (/var/tmp, a runtime folder) or one that holds such a place, a settings folder itself
 * (an XDG base folder, the configuration home), a place the masks hide or one that holds such a
 * place, or a place the first reason refuses (a second mount of the home).
 *
 * What the user gets: a tool's own links (npm's bin -> ../lib/node_modules, ghcup's bin -> ../ghc,
 * Homebrew's bin -> ../Cellar) still lead to what they always did, and a link that points anywhere
 * else in the home or the system brings nothing with it.
 */
static int contain_link_tree(WpeContainView *v, const char *folder, char *tree, size_t n)
{
 const char *slash = strrchr(folder, '/');
 size_t i;

 if (!slash || strcmp(slash + 1, CONTAIN_LINK_TREE_BIN) != 0 || (size_t)(slash - folder) + 1 > n)
  return 0;
 memcpy(tree, folder, (size_t)(slash - folder));
 tree[slash - folder] = '\0';
 if (contain_components(tree) < 2 || contain_name_why_place(v, tree))
  return 0;
 contain_gate_prepare(v);
 for (i = 0; i < v->gate_homes.n; i++)
  if (contain_inside(v->gate_homes.v[i], tree) || contain_dirname_is(tree, v->gate_homes.v[i]))
   return 0;     /* a home, a folder above one, or another user's home beside it */
 for (i = 0; i < v->hidden.n; i++)
  if (contain_inside(v->hidden.v[i], tree))
   return 0;     /* a place the view hides, or one that holds it: its links would show what it hides */
 if (contain_link_tree_is_settings(v, tree))
  return 0;
 return !contain_mask_hit(v, v->home, tree, NULL);
}

/**
 * contain_link_crosses - Does the way from @tree down to @real pass a settings folder?
 * @v: the view; @tree: the link's tree; @real: the target, inside the tree.
 * Return: 1 when an XDG base folder or the configuration home holds the target but not the tree.
 * A tree that is itself inside a settings folder (~/.config/composer/vendor) crosses nothing on its
 * way down.
 */
static int contain_link_crosses(WpeContainView *v, const char *tree, const char *real)
{
 size_t i;

 contain_gate_prepare(v);
 for (i = 0; i < v->gate_bases.n; i++)
  if (contain_inside(real, v->gate_bases.v[i]) && !contain_inside(tree, v->gate_bases.v[i]))
   return 1;
 return v->gate_config[0] && contain_inside(real, v->gate_config) && !contain_inside(tree, v->gate_config);
}

/**
 * contain_link_hidden - A PATH link leads into a place the masks hide or a runtime folder (an agent's
 * sockets), or to a folder of its tree the gate does not show whole (the tree itself, through
 * `x -> ..`): not shown, and not offered.
 * @v: the view.  Return: 0.  Counted only: the pane does not suggest listing a credential place.
 * (No line per link in the trace: a PATH folder can hold thousands.)
 */
static int contain_link_hidden(WpeContainView *v)
{
 v->names_dropped++;
 return 0;
}

/**
 * contain_link_unshown - Remember a PATH link whose target the view does not show, for the pane.
 * @v: the view; @link: the link as found in its PATH folder; @real: the target's real path.
 * Return: 0, or -1 out of memory.  The folder that holds the target is what the user would list; the
 * pane names the first ones once per session (wpe_contain_link_note_once).
 */
static int contain_link_unshown(WpeContainView *v, const char *link, const char *real)
{
 char dir[WPE_PATH_SIZE];
 char *slash;

 contain_path_set(dir, sizeof dir, real);
 slash = strrchr(dir, '/');
 if (slash && slash != dir)
  *slash = '\0';
 v->names_dropped++;
 if (contain_list_push(&v->links_unshown, dir) || contain_list_push(&v->links_unshown_from, link))
  return -1;
 return 0;
}

/*
 * The places a PATH folder's links lead to are chosen first and shown after, so that many links into the
 * children of one folder can be shown as that folder once (contain_links_fold).  Each place is one
 * argument group of the sandbox's command line: bubblewrap refuses a line of more than 9000 arguments
 * (MAX_ARGS in its bubblewrap.c, 0.13.1), and the `--args FD` option does not get round it, since the
 * arguments read from the descriptor are added to the same count (total_parsed_argc, checked at each one).
 */
#define CONTAIN_LINKS_MANY   32     /* places under one folder that make it worth showing the folder once */
#define CONTAIN_LINKS_READ_WHAT "folder of packages"   /* the noun of the sentence a refused listing would say */
#define CONTAIN_LINKS_CLIMB  2     /* folders above a link's place looked at for that folder (a package's version, then the store) */

typedef struct {
 char *place;       /* the place the link's program is shown as */
 int   alone;       /* the program alone, with nothing around it: counted as a narrowing */
 int   folded;      /* shown through a folder above it instead */
 int   refused;     /* a folder above it was looked at and refused: no folder further up shows it */
} ContainLinkPick;

typedef struct {
 ContainLinkPick *v;
 size_t n, cap;
} ContainLinkPicks;

/** contain_picks_free - Give back the picks. */
static void contain_picks_free(ContainLinkPicks *k)
{
 size_t i;

 for (i = 0; i < k->n; i++)
  free(k->v[i].place);
 free(k->v);
 memset(k, 0, sizeof *k);
}

/** contain_picks_has - Is @place one of the picks? */
static int contain_picks_has(const ContainLinkPicks *k, const char *place)
{
 size_t i;

 for (i = 0; i < k->n; i++)
  if (strcmp(k->v[i].place, place) == 0)
   return 1;
 return 0;
}

/** contain_picks_cover - Does one of the picks hold @real? */
static int contain_picks_cover(const ContainLinkPicks *k, const char *real)
{
 size_t i;

 for (i = 0; i < k->n; i++)
  if (contain_inside(real, k->v[i].place))
   return 1;
 return 0;
}

/** contain_picks_add - Pick @place unless it is picked already.  Return: 0, or -1 out of memory. */
static int contain_picks_add(ContainLinkPicks *k, const char *place, int alone)
{
 ContainLinkPick *grown;

 if (contain_picks_has(k, place))
  return 0;
 if (k->n == k->cap) {
  grown = realloc(k->v, (k->cap ? k->cap * 2 : 64) * sizeof *k->v);
  if (!grown)
   return -1;
  k->v = grown;
  k->cap = k->cap ? k->cap * 2 : 64;
 }
 k->v[k->n].place = strdup(place);
 if (!k->v[k->n].place)
  return -1;
 k->v[k->n].alone = alone;
 k->v[k->n].folded = 0;
 k->v[k->n].refused = 0;
 k->n++;
 return 0;
}

/**
 * contain_link_usable - May @cand be shown for a link: it lies inside the link's @tree, and was picked
 * already or the gate allows it (judged once for each folder).
 */
static int contain_link_usable(WpeContainView *v, const ContainLinkPicks *k, const char *tree, const char *cand)
{
 if (!cand[0] || !contain_inside(cand, tree))
  return 0;
 return contain_picks_has(k, cand) || contain_link_gate(v, cand);
}

/**
 * contain_link_target_add - Show what a link on the PATH leads to, only inside the link's own tree.
 * @v: the view; @link: the link; @folder: the PATH folder it is in.
 *
 * A link is content of its folder, not a place the user listed: a target the view shows already is
 * left as it is (a workspace stays writable, a listed home stays read-only with its masks); a target
 * outside the link's tree (contain_link_tree), or reached through a settings folder or a hidden place
 * on the way, is not shown and the pane names its folder once.  Inside the tree three candidates, the
 * first the gate allows is shown read-only: the folder above the target's bin (an environment of its
 * own), the target's folder, the target program alone.  The last goes through the gate too, so a link
 * to the tree itself or to a folder the gate refuses (`~/.local/bin/x -> ..`) shows nothing.
 * Return: 0, or -1 out of memory.
 */
static int contain_link_target_add(WpeContainView *v, ContainLinkPicks *k, const char *link, const char *folder)
{
 char real[WPE_PATH_SIZE], tree[WPE_PATH_SIZE], dir[WPE_PATH_SIZE], up[WPE_PATH_SIZE], *slash, *base;

 if (!realpath(link, real) || contain_inside(real, folder) || contain_target_shown(v, real) ||
     contain_under_any(&v->ro, real) || contain_picks_cover(k, real))
  return 0;
 if (contain_mask_hit(v, v->home, real, NULL) || contain_runtime_touches(real))
  return contain_link_hidden(v);
 if (!contain_link_tree(v, folder, tree, sizeof tree) || !contain_inside(real, tree) ||
     contain_link_crosses(v, tree, real))
  return contain_link_unshown(v, link, real);
 contain_path_set(dir, sizeof dir, real);
 slash = strrchr(dir, '/');
 if (!slash || slash == dir)
  return 0;
 *slash = '\0';
 base = strrchr(dir, '/');
 up[0] = '\0';
 if (base && base != dir && strcmp(base + 1, CONTAIN_LINK_TREE_BIN) == 0) {
  contain_path_set(up, sizeof up, dir);
  *strrchr(up, '/') = '\0';
 }
 if (contain_link_usable(v, k, tree, up))
  return contain_picks_add(k, up, 0);
 if (contain_link_usable(v, k, tree, dir))
  return contain_picks_add(k, dir, 0);
 if (!contain_link_usable(v, k, tree, real))
  return contain_link_hidden(v);
 return contain_picks_add(k, real, 1);
}

/** contain_links_by_place - qsort order of picks: by place, so what lies under one folder is together. */
static int contain_links_by_place(const void *a, const void *b)
{
 return strcmp((*(const ContainLinkPick *const *)a)->place, (*(const ContainLinkPick *const *)b)->place);
}

/**
 * contain_links_up - The folder @levels above @place, when it lies inside @tree and is not @tree itself.
 * Return: 1 with @out set, 0 otherwise.
 */
static int contain_links_up(const char *place, int levels, const char *tree, char *out, size_t n)
{
 char *slash;

 if (wpe_path_copy(out, n, place) != 0)
  return 0;
 while (levels-- > 0) {
  slash = strrchr(out, '/');
  if (!slash || slash == out)
   return 0;
  *slash = '\0';
 }
 return contain_inside(out, tree) && strcmp(out, tree) != 0;
}

/**
 * contain_links_leads_into - Does one of the sorted picks @run[0..n) lie in or is it @folder/@name?
 */
static int contain_links_leads_into(ContainLinkPick *const *run, size_t n, const char *folder, const char *name)
{
 char entry[WPE_PATH_SIZE];
 size_t i;

 if (wpe_path_join(entry, sizeof entry, folder, name) != 0)
  return 0;
 for (i = 0; i < n; i++)
  if (contain_inside(run[i]->place, entry))
   return 1;
 return 0;
}

/**
 * contain_links_hidden_is_private - Is the entry @name of @folder, which begins with a dot, something of the user's own?
 * Return: 0 when a link leads into it or it is an empty file (a marker, as .keep), 1 otherwise.
 */
static int contain_links_hidden_is_private(DIR *d, ContainLinkPick *const *run, size_t n, const char *folder, const char *name)
{
 WpeSeen s;

 if (contain_links_leads_into(run, n, folder, name))
  return 0;
 if (wpe_read_entry_look(d, name, &s) != 0)
  return 1;
 return !(wpe_seen_known(&s) && S_ISREG(wpe_seen_kind(&s)) && wpe_seen_size(&s) == 0);
}

/**
 * contain_links_entries - How many entries a folder has (not "." and "..").
 * @folder: the folder; @run[0..n): the picks under it; @private: set to 1 when it holds an entry whose name begins
 * with a dot that no link leads to and that is no empty file (.env, .ssh: what a package store does not hold), or
 * when it cannot be listed (read through the owner of reads as a folder that is no link: what a folder holds that
 * cannot be seen is not known to be packages).
 * Return: the count.
 */
static size_t contain_links_entries(const char *folder, ContainLinkPick *const *run, size_t n, int *private)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CONTAIN_LINKS_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(folder, &ask, &o);
 struct dirent *e;
 size_t count = 0;

 *private = (d == NULL);
 errno = 0;
 while (d && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  count++;
  if (e->d_name[0] == '.' && contain_links_hidden_is_private(d, run, n, folder, e->d_name))
   *private = 1;
  errno = 0;                 /* a failed look at an entry is not the listing's failure */
 }
 if (d && errno != 0)
  *private = 1;              /* the listing stopped on an error, not at its end: what is left unread is not known */
 if (d)
  closedir(d);
 return count;
}

/**
 * contain_links_children - How many different entries of @parent the sorted picks @run[0..n) lie in or are.
 */
static size_t contain_links_children(ContainLinkPick *const *run, size_t n, const char *parent)
{
 size_t plen = strlen(parent) + 1, i, kids = 0;
 const char *last = NULL;
 size_t lastlen = 0, len;

 for (i = 0; i < n; i++) {
  const char *part = run[i]->place + plen, *end = strchr(part, '/');

  len = end ? (size_t)(end - part) : strlen(part);
  if (!last || len != lastlen || strncmp(part, last, len) != 0)
   kids++;
  last = part;
  lastlen = len;
 }
 return kids;
}

/** contain_links_refused_inside - Does a place a lower level refused to show whole lie inside @parent? */
static int contain_links_refused_inside(const ContainLinkPicks *k, const char *parent)
{
 size_t i;

 for (i = 0; i < k->n; i++)
  if (k->v[i].refused && contain_inside(k->v[i].place, parent))
   return 1;
 return 0;
}

/**
 * contain_links_fold_run - Show @parent once, read-only, in place of the sorted picks @run[0..n) under it.
 * Return: 0, or -1 out of memory.
 *
 * Only a store of packages: the folder lies inside the PATH folder's own tree and is not the tree; many of
 * its entries (CONTAIN_LINKS_MANY) hold a place a link leads to, and they are at least half of what it
 * holds; it holds no entry whose name begins with a dot that no link leads to unless that is an empty
 * file (.env, .ssh: the user's own things); and the place gate allows it, so it is neither a home, nor a
 * folder above one, nor one that holds a place the masks hide.  Otherwise the places stay as they are,
 * each by itself, and no folder above this one shows them whole either: what a level refused is not
 * shown by the level above it, whatever the numbers are there: a folder is not shown whole when a place
 * a lower level refused lies inside it, even if the places of other packages make up its count.
 */
static int contain_links_fold_run(WpeContainView *v, const ContainLinkPicks *k, ContainLinkPick *const *run, size_t n,
                                  const char *parent)
{
 int holds_hidden_of_the_user;
 size_t kids = contain_links_children(run, n, parent), i;
 size_t entries = contain_links_entries(parent, run, n, &holds_hidden_of_the_user);

 if (kids < CONTAIN_LINKS_MANY || kids * 2 < entries || holds_hidden_of_the_user ||
     contain_links_refused_inside(k, parent) || !contain_link_gate(v, parent)) {
  for (i = 0; i < n; i++)
   run[i]->refused = 1;
  return 0;
 }
 if (contain_list_add_existing(&v->ro, parent))
  return -1;
 for (i = 0; i < n; i++)
  run[i]->folded = 1;
 return 0;
}

/**
 * contain_links_fold_level - Fold the picks that lie under the same folder @levels above them.
 * @v: the view; @k: the picks; @tree: the PATH folder's tree; @levels: how far up the folder is.
 * Return: 0, or -1 out of memory.
 */
static int contain_links_fold_level(WpeContainView *v, ContainLinkPicks *k, const char *tree, int levels)
{
 ContainLinkPick **sorted = malloc((k->n ? k->n : 1) * sizeof *sorted);
 char parent[WPE_PATH_SIZE], next[WPE_PATH_SIZE];
 size_t i, m = 0, from, to;
 int rc = 0;

 if (!sorted)
  return -1;
 for (i = 0; i < k->n; i++)
  if (!k->v[i].folded && !k->v[i].refused)
   sorted[m++] = &k->v[i];
 qsort(sorted, m, sizeof *sorted, contain_links_by_place);
 for (from = 0; from < m && rc == 0; from = to) {
  to = from + 1;
  if (!contain_links_up(sorted[from]->place, levels, tree, parent, sizeof parent))
   continue;
  while (to < m && contain_links_up(sorted[to]->place, levels, tree, next, sizeof next) && strcmp(next, parent) == 0)
   to++;
  if (to - from >= CONTAIN_LINKS_MANY)
   rc = contain_links_fold_run(v, k, sorted + from, to - from, parent);
 }
 free(sorted);
 return rc;
}

/**
 * contain_links_apply - Show what is picked: a folder once for the many places under it, each other place by itself.
 * Return: 0, or the list's answer.
 *
 * What the user gets: a PATH folder of links into a store of packages (Homebrew's Cellar) costs one
 * place of the sandbox and not one for each package, so the start stays quick and a command still starts
 * with thousands of packages; and a folder that is no store of packages, or that holds a hidden place,
 * is not shown for it.
 */
static int contain_links_apply(WpeContainView *v, ContainLinkPicks *k, const char *tree)
{
 size_t i;
 int level, rc = 0;

 if (k->n >= CONTAIN_LINKS_MANY && tree[0])
  for (level = 1; level <= CONTAIN_LINKS_CLIMB && rc == 0; level++)
   rc = contain_links_fold_level(v, k, tree, level);
 for (i = 0; i < k->n && rc == 0; i++) {
  if (k->v[i].folded)
   continue;
  rc = contain_list_add_existing(&v->ro, k->v[i].place);
  if (k->v[i].alone)
   v->narrowed++;
 }
 return rc;
}

/** contain_path_links_add - Show what each link of the shown PATH folder @real leads to. */
static int contain_path_links_add(WpeContainView *v, const char *real)
{
 ContainLinkPicks picks;
 char link[WPE_PATH_SIZE], tree[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d = opendir(real);
 int rc = 0;

 memset(&picks, 0, sizeof picks);
 while (d && rc == 0 && (e = readdir(d)) != NULL) {
  if (wpe_path_join(link, sizeof link, real, e->d_name) != 0 ||
      lstat(link, &st) != 0 || !S_ISLNK(st.st_mode))
   continue;
  rc = contain_link_target_add(v, &picks, link, real);
 }
 if (d)
  closedir(d);
 if (rc == 0 && !contain_link_tree(v, real, tree, sizeof tree))
  tree[0] = '\0';
 if (rc == 0)
  rc = contain_links_apply(v, &picks, tree);
 contain_picks_free(&picks);
 return rc;
}

/**
 * contain_fold_name - Write @name with its empty and "." parts left out and each ".." taken with the part before it.
 * @out/@size: receive the folded name, always from "/" when @name is absolute; a ".." above "/" is dropped.
 *
 * What the user gets: a PATH entry spelt //proc, /./proc or /tmp/../proc is judged as the place it names,
 * not as the letters it was typed with.
 */
static void contain_fold_name(char *out, size_t size, const char *name)
{
 char work[WPE_PATH_SIZE], *part, *save = NULL;
 size_t len = 0;
 size_t starts[WPE_PATH_SIZE / 2];
 size_t depth = 0;

 out[0] = '\0';
 if (WPE_FMT_WHOLE(work, "%s", name) != WPE_FMT_OK)
  return;
 for (part = strtok_r(work, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
  if (strcmp(part, ".") == 0)
   continue;
  if (strcmp(part, "..") == 0) {
   if (depth > 0)
    len = starts[--depth];
   out[len] = '\0';
   continue;
  }
  if (len + 1 + strlen(part) + 1 > size || depth >= sizeof starts / sizeof starts[0])
   return;
  starts[depth++] = len;
  out[len++] = '/';
  memcpy(out + len, part, strlen(part) + 1);
  len += strlen(part);
 }
 if (depth == 0 && name[0] == '/') {
  out[0] = '/';
  out[1] = '\0';
 } else if (depth > 0 && len + 1 < size) {
  out[len] = '/';
  out[len + 1] = '\0';
 }
}

/* The one folder of /dev that holds the user's own files (shared memory as a file system). */
#define CONTAIN_SHARED_MEMORY "/dev/shm/"

/**
 * contain_spelling_in_kernel_place - Is @name below a folder the system makes by itself (/proc, /sys, /dev)?
 *
 * No link is laid there: the sandbox mounts those folders itself, and a name below one (a PATH entry like
 * /proc/self/root/usr/bin) is no spelling of a folder the user keeps.  /dev/shm is the exception: it holds real
 * folders and programs of the user's own, which are shown as any other.
 */
static int contain_spelling_in_kernel_place(const char *name)
{
 static const char *const places[] = { "/proc/", "/sys/", "/dev/" };
 char folded[WPE_PATH_SIZE];
 size_t i;

 contain_fold_name(folded, sizeof folded, name);
 if (strncmp(folded, CONTAIN_SHARED_MEMORY, strlen(CONTAIN_SHARED_MEMORY)) == 0)
  return 0;                          /* /dev/shm holds real folders of the user's own: shown as any other */
 for (i = 0; i < sizeof places / sizeof places[0]; i++)
  if (strncmp(folded, places[i], strlen(places[i])) == 0)
   return 1;
 return 0;
}

/* A PATH entry whose name leads somewhere else than the entry does: the refusal names the entry. */
#define CONTAIN_KEY_PATH      "PATH"
#define CONTAIN_WHY_PATH_NAME "leads, by a name already laid in the sandbox, to another folder than it does for you"

/**
 * contain_link_laid_elsewhere - Is @spot already a laid link that leads somewhere other than @real?
 * @v: the view; @spot: the name; @real: where the user's entry leads.
 * Return: 1 for such a link (a real conflict), 0 when nothing is laid there or it leads to @real, or when the
 * name is inside a link or folder laid for it (the name leads there already).
 */
static int contain_link_laid_elsewhere(const WpeContainView *v, const char *spot, const char *real)
{
 size_t i;

 for (i = 0; i < v->links.n && i < v->link_targets.n; i++)
  if (strcmp(v->links.v[i], spot) == 0 && strcmp(v->link_targets.v[i], real) != 0)
   return 1;
 return 0;
}

/**
 * contain_path_spelling_add - Make a PATH folder's name, as the user wrote it, reach the folder shown at its real path.
 * @v: the view, @folder's real folder already shown; @folder: the entry as written; @real: its real path.
 *
 * What the user gets: a PATH entry reached through a link (~/bin to the dotfiles, a home that is a link, /tmp
 * or /var on a Mac) finds its programs in the sandbox, whose PATH keeps the entry as written (a program looks
 * at its own path).  The link is laid exactly where the entry's own folder is not shown; where it is, the link
 * on disk serves.  Only a folder that the real name shows gets a spelling: a link never shows more.
 * Return: 0, or -1 out of memory.
 */
static int contain_path_spelling_add(WpeContainView *v, const char *folder, const char *real)
{
 char parent[WPE_PATH_SIZE], folded[WPE_PATH_SIZE], spot[WPE_PATH_SIZE], *slash;
 size_t len;
 int rc;

 contain_fold_name(folded, sizeof folded, folder);
 len = strlen(folded);
 if (len > 1 && folded[len - 1] == '/')
  folded[len - 1] = '\0';
 if (strcmp(folder, real) == 0 || strcmp(folded, real) == 0)
  return 0;                          /* //bin and /./bin spell the folder itself: nothing to lay */
 if (contain_spelling_in_kernel_place(folder) || contain_name_has_dotdot(folder))
  return 0;                          /* a ".." goes on the PATH by its real path (wpe_contain_path_make) */
 contain_path_set(spot, sizeof spot, folded);        /* //x and /./x name the folder of x: lay the one name */
 contain_path_set(parent, sizeof parent, spot);
 slash = strrchr(parent, '/');
 if (!slash || slash == parent)
  return 0;
 *slash = '\0';
 if (contain_bound_any(v, parent))
  return 0;
 rc = contain_name_lay_link(v, spot, real);
 if (rc > 0 && contain_link_laid_elsewhere(v, spot, real))
  contain_host_refuse(v, folder, CONTAIN_WHY_PATH_NAME, CONTAIN_KEY_PATH);
 return rc < 0 ? -1 : 0;           /* a name already laid for the same place leads there already: go on */
}

/** contain_path_folder_add - Show a PATH folder the gate allows, and what its links lead to. */
static int contain_path_folder_add(WpeContainView *v, const char *folder)
{
 char real[WPE_PATH_SIZE];

 if (!realpath(folder, real) || contain_spelling_in_kernel_place(real) || !contain_place_gate(v, real, 1))
  return 0;                        /* /dev/fd and /proc/self lead into the folders the sandbox mounts itself */
 if (contain_list_add_existing(&v->ro, real))
  return -1;
 if (contain_path_spelling_add(v, folder, real))
  return -1;
 return contain_path_links_add(v, real);
}

/**
 * contain_path_entry_hidden - Would the view hide this PATH folder unless it is shown again?
 * @v: the view; @entry: a folder of the PATH.
 * Return: 1 for every folder of a view that lists its system folders.  The host view does not come
 * here: its PATH entries go through contain_name_ask.
 */
static int contain_path_entry_hidden(const WpeContainView *v, const char *entry)
{
 (void)v;
 (void)entry;
 return 1;
}

/**
 * contain_path_folders_make - Show the folders of the user's PATH that the
 * system folders and the workspace do not already show, read-only.
 * @path_env: the PATH.
 *
 * A folder on the user's PATH is a place the user already runs programs from;
 * a sandbox that hid it would fail to find a compiler or a formatter that the
 * same command finds outside.  What a link in it leads to (a launcher into an
 * environment of its own) is shown too.  Relative entries are not places.
 */
static int contain_path_folders_make(WpeContainView *v, const char *path_env)
{
 char *copy = path_env ? strdup(path_env) : NULL, *entry, *save = NULL;
 int rc = 0;

 for (entry = copy ? strtok_r(copy, ":", &save) : NULL; entry && rc == 0;
      entry = strtok_r(NULL, ":", &save))
  if (entry[0] == '/' && !contain_under_any(&v->system, entry) &&
      !contain_under_any(&v->roots, entry) && contain_path_entry_hidden(v, entry))
   rc = contain_path_folder_add(v, entry);
 free(copy);
 return rc;
}

#define CONTAIN_MISE_SETTINGS  "mise/config.toml"
#define CONTAIN_MISE_WHAT      "mise settings"
#define CONTAIN_MISE_VERSIONS  "[tools]"

/** contain_mise_line_fits - Is @line, leading blanks skipped, one a file of versions alone may hold? */
static int contain_mise_line_fits(const char *line, int *in_tools)
{
 size_t n = strlen(CONTAIN_MISE_VERSIONS);

 if (!*line || *line == '#' || *line == '\n' || *line == '\r')
  return 1;
 if (*line != '[')
  return *in_tools;
 *in_tools = strncmp(line, CONTAIN_MISE_VERSIONS, n) == 0;
 return *in_tools;
}

/**
 * contain_mise_versions_only - Does the file at @path name the versions to use and nothing else?
 *
 * The file may also set variables and tokens, so it is shown only when its one table is [tools].
 */
static int contain_mise_versions_only(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG(CONTAIN_MISE_WHAT);
 WpeReadOutcome o;
 size_t len = 0;
 char *text = wpe_read_text(path, &ask, &len, &o);
 const char *line;
 int in_tools = 0, fits = text && strlen(text) == len;

 for (line = text; fits && line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
  fits = contain_mise_line_fits(line + strspn(line, " \t"), &in_tools);
 free(text);
 return fits;
}

/** contain_mise_show - Show mise the versions the user chose for every folder, when the file holds only them. */
static int contain_mise_show(WpeContainView *v)
{
 char cfg[WPE_PATH_SIZE], path[WPE_PATH_SIZE];

 if (!contain_config_home(cfg, sizeof cfg) || wpe_path_join(path, sizeof path, cfg, CONTAIN_MISE_SETTINGS) != 0 ||
     !contain_mise_versions_only(path))
  return 0;
 return contain_view_show_file(v, path);
}

/**
 * contain_home_folder_find - Where a folder the tables name below the home is.
 * @v: the view; @folder: the table's word; @name, @real: receive its path as named and as it is
 * (WPE_PATH_SIZE each).  Return: 1 when it is a folder.
 */
static int contain_home_folder_find(const WpeContainView *v, const char *folder, char *name, char *real)
{
 return v->home[0] && wpe_path_join(name, WPE_PATH_SIZE, v->home, folder) == 0 && contain_is_folder(name) &&
        realpath(name, real) != NULL;
}

/**
 * contain_home_link_followed - May a folder below the home that is a link be shown where the link leads?
 * @v: the view; @folder: the table's word; @name, @real: from contain_home_folder_find.
 *
 * What the user gets: a cache or a toolchain he moved to another disk behind a link is found there, when
 * the folder it leads to shows nothing the empty home hides.  A link that lies where a command can write
 * (the home is the workspace, or a folder on the way is) may be a command's own, so it is not followed.
 */
static int contain_home_link_followed(WpeContainView *v, const char *folder, const char *name, const char *real)
{
 return strcmp(name, real) == 0 || (!contain_way_is_commands(v, name) && contain_place_narrow(v, real, 0, folder));
}

/** contain_toolchain_home_make - Show one toolchain folder, read-only, and its name when it is a link.  Return: 0, or -1. */
static int contain_toolchain_home_make(WpeContainView *v, const char *folder)
{
 char name[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int moved;

 if (!contain_home_folder_find(v, folder, name, real))
  return 0;
 moved = strcmp(name, real) != 0;
 if (moved && contain_bound_any(v, real))
  return contain_link_lay(v, name, real);
 if (!contain_home_link_followed(v, folder, name, real))
  return 0;
 if (wpe_contain_list_add(&v->ro, real))
  return -1;
 return moved ? contain_link_lay(v, name, real) : 0;
}

/** contain_toolchains_make - Show the toolchains under the home and the PATH's folders, read-only. */
static int contain_toolchains_make(WpeContainView *v, const char *path_env)
{
 char dir[WPE_PATH_SIZE];
 int i, rc = 0;

 for (i = 0; contain_toolchain_homes[i] && rc == 0; i++)
  rc = contain_toolchain_home_make(v, contain_toolchain_homes[i]);
 for (i = 0; v->home[0] && contain_toolchain_files[i] && rc == 0; i++)
  if (wpe_path_join(dir, sizeof dir, v->home, contain_toolchain_files[i]) == 0)
   rc = contain_view_show_file(v, dir);
 if (rc == 0 && v->home[0])
  rc = contain_mise_show(v);
 if (rc == 0)
  rc = contain_path_folders_make(v, path_env);
 return rc;
}

/* ---- the caches of the build tools ---------------------------------------------- */

/* The names bubblewrap gives the folders of a layer in memory, for the length of the mount options. */
#define CONTAIN_TMP_LAYER_UPPER "/tmp-overlay-upper-00"
#define CONTAIN_TMP_LAYER_WORK  "/tmp-overlay-work-00"
#define CONTAIN_TRACE_CACHE_NO_WATCH "contain caches read-only, the way to one cannot be watched: "

static int contain_layers_answer;       /* what contain_layers_work was told about contain_layers_asked */
static unsigned contain_caches_flat;    /* the rows of contain_tool_caches a start showed read-only, for the pane */
static int contain_caches_unwatched;    /* ... because the way to one could not be watched, not for want of layers */
static int contain_caches_said;         /* the note about them was said in this session */

/** contain_list_same - Do @a and @b hold the same paths in the same order? */
static int contain_list_same(const WpeContainList *a, const WpeContainList *b)
{
 size_t i;

 for (i = 0; i < a->n && i < b->n; i++)
  if (strcmp(a->v[i], b->v[i]) != 0)
   return 0;
 return a->n == b->n;
}

/**
 * contain_layers_work - Can this system lay a layer in memory over these folders?
 * @bwrap: the program that would; @folders: the user's caches (at least one).
 *
 * What the user gets: a bubblewrap without overlays, or a kernel that takes none over the file system his
 * home is on, costs him a writable cache and never the command.  The answer is asked with his own folders,
 * once a session for the same ones, because no version number tells it.
 */
static int contain_layers_work(const char *bwrap, const WpeContainList *folders)
{
 WpeContainView asked;
 size_t i;

 if (contain_force_is(WPE_CONTAIN_FORCE_NO_LAYERS))
  return 0;
 for (i = 0; i < folders->n; i++)
  if (!contain_overlay_fits(folders->v[i], CONTAIN_TMP_LAYER_UPPER, CONTAIN_TMP_LAYER_WORK))
   return 0;
 if (contain_force_is(WPE_CONTAIN_FORCE_LAYERS))
  return 1;
 if (contain_list_same(&contain_layers_asked, folders))
  return contain_layers_answer;
 wpe_contain_list_free(&contain_layers_asked);
 memset(&asked, 0, sizeof asked);
 asked.caches = *folders;                  /* only read by the probe */
 contain_layers_answer = contain_probe_run(bwrap, NULL, NULL, 0, &asked);
 if (contain_list_add_all(&contain_layers_asked, folders) != 0)
  wpe_contain_list_free(&contain_layers_asked);      /* not kept: the next start asks again */
 return contain_layers_answer;
}

/**
 * contain_cache_find - Is there a cache at @folder below the home that a command may be shown?
 * @v: the view; @folder: a row's folder; @name, @real: receive its path as named and as it is
 * (WPE_PATH_SIZE each).
 *
 * What the user gets: a moved cache is found as contain_home_link_followed says.  A cache that is or holds
 * the workspace is left as the workspace is.
 */
static int contain_cache_find(WpeContainView *v, const char *folder, char *name, char *real)
{
 return contain_home_folder_find(v, folder, name, real) && contain_home_link_followed(v, folder, name, real) &&
        contain_place_narrow(v, real, 0, folder) && !contain_above_writable(v, real);
}

/**
 * contain_caches_flatten - Show the caches read-only instead, and keep which and why for the pane.
 * @v: the view; @unwatched: a layer could be laid, but the way to a cache could not be watched.
 * Return: 0, or -1 out of memory.
 */
static int contain_caches_flatten(WpeContainView *v, int unwatched)
{
 char name[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int i, rc;

 contain_caches_unwatched = unwatched;
 for (i = 0; contain_tool_caches[i].tool; i++)
  if (contain_cache_find(v, contain_tool_caches[i].folder, name, real) && contain_under_any(&v->caches, real))
   contain_caches_flat |= 1u << i;
 rc = contain_list_add_all(&v->ro, &v->caches);
 wpe_contain_list_free(&v->caches);
 return rc;
}

/**
 * contain_caches_make - Show a command of the assistant the caches of the user's build tools.
 * @v: the view, its workspace and home known.  Return: 0, or -1 out of memory.
 *
 * What the user gets: what builds without network in his terminal builds when the assistant runs it.  The
 * tool takes its locks and writes its index in a layer over the cache, so nothing a command leaves there is
 * run by his own next build.  The layer is the session's where it can be (contain_layer_take), else it goes
 * with the command.  A cache behind a link into the workspace stays writable as
 * the workspace is, and so does one inside a folder a lane was given to write.  Where no layer can be laid
 * the caches are read-only.
 */
static int contain_caches_make(WpeContainView *v)
{
 char name[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int i, moved;

 for (i = 0; contain_tool_caches[i].tool; i++) {
  if (!contain_home_folder_find(v, contain_tool_caches[i].folder, name, real))
   continue;
  moved = strcmp(name, real) != 0;
  if (moved && (contain_under_any(&v->ro, real) || contain_under_any(&v->grants, real))) {
   if (contain_link_lay(v, name, real))      /* he listed where it leads: read-only, as he listed it */
    return -1;
   continue;
  }
  if (!contain_cache_find(v, contain_tool_caches[i].folder, name, real))
   continue;
  if (moved && contain_link_lay(v, name, real))
   return -1;
  if (contain_under_any(&v->rw, real) || (moved && contain_under_any(&v->roots, real)))
   continue;
  if (wpe_contain_list_add(&v->caches, real))
   return -1;
 }
 if (!v->caches.n)
  return 0;
 if (v->lock == WPE_CONTAIN_LOCK_NS && v->helper && v->helper[0] && contain_layers_work(v->bwrap, &v->caches)) {
  contain_layer_take(v);
  return 0;
 }
 return contain_caches_flatten(v, 0);
}

/**
 * contain_build_caches_make - Show a start the caches of the user's build tools, in the form its view gets.
 * @v: the view, its toolchains shown; @p: the profile.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a command of the assistant can write in each cache (contain_caches_make).  His own
 * formatter and git's filters read the ones the table marks for them, and cannot change them.
 */
static int contain_build_caches_make(WpeContainView *v, const WpeContainProfile *p)
{
 int i;

 if (p->view == WPE_CONTAIN_VIEW_TOOL)
  return contain_caches_make(v);
 for (i = 0; contain_tool_caches[i].tool; i++)
  if (contain_tool_caches[i].own_programs && contain_toolchain_home_make(v, contain_tool_caches[i].folder))
   return -1;
 return 0;
}

/** contain_user_reads_make - The folders the user named in AIContainRead, shown read-only. */
static int contain_user_reads_make(WpeContainView *v)
{
 const char *c = contain_names_in_force(WPE_CONTAIN_ENV_READ, contain_read_folders);
 char tok[WPE_PATH_SIZE];
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && tok[0] == '/' && contain_is_folder(tok) &&
      contain_read_folder_add(v, &v->ro, tok, CONTAIN_KEY_READ))
   return -1;
 return 0;
}

/* ---- class G: git inside a place the command may write ------------------------ */

/** contain_git_way_down - Bind over themselves the folders from the writable
 * place down to an entry's parent: a folder that is a mount point cannot be
 * renamed away (EBUSY), so a copy of the entry cannot be planted beside it.
 * @v: the view; @places: the writable places; @path: the entry (a .git folder or file, a bare folder). */
static int contain_git_way_down(WpeContainView *v, const WpeContainList *places, const char *path)
{
 char dir[WPE_PATH_SIZE], *slash;
 size_t i, best = 0, n = 0;

 for (i = 0; i < places->n; i++)
  if (contain_inside(path, places->v[i]) && strlen(places->v[i]) > n) {
   best = i + 1;
   n = strlen(places->v[i]);
  }
 if (!best)
  return 0;
 contain_path_set(dir, sizeof dir, path);
 slash = strrchr(dir, '/');
 while (slash && slash != dir) {
  *slash = '\0';
  if (strlen(dir) <= n)
   break;
  if (wpe_contain_list_add(&v->rw, dir))
   return -1;
  slash = strrchr(dir, '/');
 }
 return 0;
}

/** contain_is_root - Is @dir one of the view's writable places itself (a workspace that is a git folder)? */
static int contain_is_root(const WpeContainView *v, const char *dir)
{
 size_t i;

 for (i = 0; i < v->roots.n; i++)
  if (strcmp(v->roots.v[i], dir) == 0)
   return 1;
 return 0;
}

static int contain_git_deny_unknown(WpeContainView *v, const char *dir);
static int contain_git_hold_name(WpeContainView *v, const char *path);
static int contain_git_hold_in_writable(WpeContainView *v, const char *path, const char *name);

/** The folder of a repository where git keeps one folder for each linked worktree. */
#define CONTAIN_GIT_WORKTREES "worktrees"
#define CONTAIN_WORKTREES_READ_WHAT "folder of worktrees"   /* the noun of the sentence a refused listing would say */

/**
 * contain_git_form -Show one git folder as the view's kind allows.
 * @v: the view; @dir: the git folder; @writable: the command has git work.
 *
 * Read-only form: one read-only bind over the whole folder; nothing inside can
 * change, so nothing needs watching.  Writable form: the folder read-write,
 * with the names git runs things through read-only over themselves.
 */
static int contain_git_form(WpeContainView *v, const char *dir, int writable)
{
 const char *const *names = wpe_git_readonly_names();
 char part[WPE_PATH_SIZE];
 int i, is_root = contain_is_root(v, dir);

 if (!is_root) {
  if (!writable)
   return contain_list_add_existing(&v->ro, dir) ? -1 : 0;
  if (contain_list_add_existing(&v->rw, dir))
   return -1;
  return contain_git_deny_unknown(v, dir);
 }
 if (!writable)
  names = wpe_git_data_names();       /* the workspace itself holds the git data: one bind over it would hold the whole workspace */
 for (i = 0; names[i]; i++) {
  if (wpe_path_join(part, sizeof part, dir, names[i]) != 0)
   continue;
  if (writable ? contain_git_hold_in_writable(v, part, names[i]) : contain_git_hold_name(v, part))
   return -1;
 }
 return 0;
}

/**
 * contain_git_hold_in_writable - Hold one read-only name of a git folder the view shows writable.
 * @v: the view; @path: the name's place; @name: the name.
 *
 * What the user gets: the assistant adds a linked worktree, commits in it and removes it with no question.  The
 * folder of the worktrees is therefore bound writable over itself (a mount point, so it cannot be renamed away)
 * and what is in it at the start is held child by child (contain_git_worktrees_hold).
 */
static int contain_git_hold_in_writable(WpeContainView *v, const char *path, const char *name)
{
 struct stat st;

 if (strcmp(name, CONTAIN_GIT_WORKTREES) == 0 && lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
  return contain_list_add_existing(&v->rw, path);
 return contain_git_hold_name(v, path);
}

/** contain_list_names - Is @path itself, at its real place, listed in @l? */
static int contain_list_names(const WpeContainList *l, const char *path)
{
 char real[WPE_PATH_SIZE];
 size_t i;

 if (!realpath(path, real))
  return 0;
 for (i = 0; i < l->n; i++)
  if (strcmp(l->v[i], real) == 0)
   return 1;
 return 0;
}

/**
 * contain_git_worktrees_hold - Hold read-only each linked worktree's own folder that was there.
 * @v: the view; @common: a repository's shared git folder.  Return: 0, or -1 out of memory.
 *
 * Called once every git folder of the view has its form: the folder of a worktree the session works in (one
 * inside the workspace) is shown writable by then, and is left so.  Nothing is done where the folder of the
 * worktrees was not opened.
 */
static int contain_git_worktrees_hold(WpeContainView *v, const char *common)
{
 char folder[WPE_PATH_SIZE], part[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CONTAIN_WORKTREES_READ_WHAT);
 WpeReadOutcome o;
 struct dirent *e;
 DIR *d;
 int rc = 0;

 if (wpe_path_join(folder, sizeof folder, common, CONTAIN_GIT_WORKTREES) != 0 || !contain_list_names(&v->rw, folder))
  return 0;
 if (!(d = wpe_read_folder(folder, &ask, &o)))
  return -1;       /* a worktree that cannot be listed cannot be held: no command starts over it */
 while (rc == 0 && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
      wpe_path_join(part, sizeof part, folder, e->d_name) != 0 || contain_list_names(&v->rw, part))
   continue;
  if (contain_git_hold_name(v, part))
   rc = -1;
 }
 closedir(d);
 return rc;
}

/**
 * contain_git_hold_name - Show @path read-only, where it leads when it is a link.  One that leads to nothing is
 * left: there is nothing to show, and a mount over it would keep the command from starting.
 */
static int contain_git_hold_name(WpeContainView *v, const char *path)
{
 struct stat st;

 return stat(path, &st) == 0 ? contain_list_add_existing(&v->ro, path) : 0;
}

/** contain_git_name_listed - Is @name one of @names? */
static int contain_git_name_listed(const char *const *names, const char *name)
{
 int i;

 for (i = 0; names[i]; i++)
  if (strcmp(names[i], name) == 0)
   return 1;
 return 0;
}

/**
 * contain_git_deny_unknown - In a git folder shown writable, every name git does not write is shown read-only.
 * @v: the view; @dir: the git folder.
 *
 * Default deny: the names git writes (the table the watch holds new names
 * against) stay writable; config, hooks, description, branches, remotes (a
 * legacy remote git still reads) and any name nobody listed are read-only over
 * themselves, so a place git would take something to run from stays out of
 * reach without naming each one.  A name git runs things through that is a
 * link is held where it leads.  The tables of a repository that keeps its refs
 * in them are history like refs: they stay writable (the assistant's own git
 * work there is refused before it starts).
 */
static int contain_git_deny_unknown(WpeContainView *v, const char *dir)
{
 char part[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d = opendir(dir);
 int rc = 0;

 if (!d)
  return 0;
 while (rc == 0 && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 || strcmp(e->d_name, WPE_GIT_REFTABLE) == 0 ||
      wpe_gitwatch_writes_name(e->d_name))
   continue;
  if (wpe_path_join(part, sizeof part, dir, e->d_name) != 0 || lstat(part, &st) != 0 ||
      (S_ISLNK(st.st_mode) && !contain_git_name_listed(wpe_git_readonly_names(), e->d_name)))
   continue;       /* a link cannot be a bind destination: the watch sets it aside */
  if (contain_git_hold_in_writable(v, part, e->d_name))
   rc = -1;
 }
 closedir(d);
 return rc;
}

/**
 * contain_git_may_show - May the folder @dir the entry @e leads to be shown?  One inside the workspace,
 * yes; one outside it only when that repository itself says the entry's folder is a checkout of it, so a
 * .git file or a commondir that came with a project opens no other repository of the user.  With @held,
 * the writable places of a command that is only kept from planting, a folder outside them is left as it is.
 */
static int contain_git_may_show(const WpeContainView *v, const WpeGitEntry *e, const char *dir,
                                const WpeContainList *held)
{
 if (held)
  return contain_under_any(held, dir);       /* only what the command can already write */
 return contain_under_any(&v->roots, dir) || wpe_git_claims(e->top, e->gitdir, e->common);
}

/* The empty names made for the session being started, which its watch takes away again at its end. */
static WpeContainList contain_git_made;

/**
 * contain_git_names_make - Make, empty, the names git runs things through that @dir has not.
 * @linked: @dir is a linked worktree's own folder, which holds only its config.worktree; @bare: the folder is
 * of the bare shape.
 *
 * What the user gets: a name that is there is held read-only for the command from its start, so it plants
 * nothing there, and nothing has to be taken back afterwards.  Git takes each of them empty as it takes it
 * absent.  In a folder of the bare shape no file is made: it may be a test file the project tracks, where git
 * status shows a new file (an empty folder it does not).
 */
static void contain_git_names_make(const char *dir, int linked, int bare)
{
 char part[WPE_PATH_SIZE];
 int i, fd;

 for (i = 0; !linked && wpe_git_holdable_folders()[i]; i++)
  if (wpe_path_join(part, sizeof part, dir, wpe_git_holdable_folders()[i]) == 0 && mkdir(part, 0777) == 0)
   (void)wpe_contain_list_add(&contain_git_made, part);
 for (i = 0; !bare && wpe_git_holdable_files(linked)[i]; i++)
  if (wpe_path_join(part, sizeof part, dir, wpe_git_holdable_files(linked)[i]) == 0 &&
      (fd = open(part, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666)) >= 0) {
   close(fd);
   (void)wpe_contain_list_add(&contain_git_made, part);
  }
}

/**
 * contain_git_session_names - For an entry a session may write: the names made, and the way down to a
 * shared folder that is not below the entry.
 * @v: the view; @e: the entry; @held: the places the session may write.  Return: 0, or -1 out of memory.
 */
static int contain_git_session_names(WpeContainView *v, const WpeGitEntry *e, const WpeContainList *held)
{
 int linked = strcmp(e->common, e->gitdir) != 0;

 if (contain_git_may_show(v, e, e->gitdir, held))
  contain_git_names_make(e->gitdir, linked, e->kind == WPE_GIT_BARE);
 if (!linked || !contain_git_may_show(v, e, e->common, held))
  return 0;
 contain_git_names_make(e->common, 0, 0);
 return contain_git_way_down(v, held, e->common);
}

/**
 * contain_git_entry - Show one entry of the scan: its way down and its folders.
 *
 * What a config names (an include, a hooks folder, a filter) is not bound or
 * held here: a file of the workspace that git runs is the review's business,
 * marked from git's own answer, and the git folder itself is held by name.
 *
 * @held: NULL, or the places the user's own hosted command may write: then only an entry in them is
 * shown again, its code-running names read-only, so its commits and stashes work and it plants nothing.
 */
static int contain_git_entry(WpeContainView *v, const WpeGitEntry *e, int writable, const WpeContainList *held)
{
 if (e->kind == WPE_GIT_LINK)
  return 0;       /* a link cannot be a bind destination: it is checked after a command */
 if (held && !contain_under_any(held, e->path))
  return 0;
 if (!e->outside && contain_git_way_down(v, held ? held : &v->roots, e->path))
  return -1;
 if (e->kind == WPE_GIT_FILE && contain_list_add_existing(&v->ro, e->path))
  return -1;
 if (held && contain_git_session_names(v, e, held))
  return -1;
 if (contain_git_may_show(v, e, e->gitdir, held) && contain_git_form(v, e->gitdir, writable))
  return -1;
 if (strcmp(e->common, e->gitdir) != 0 && contain_git_may_show(v, e, e->common, held) &&
     contain_git_form(v, e->common, writable))
  return -1;
 return 0;
}

/* The common folders of the repositories a view of this editor held: the door writes the settings of these only. */
static WpeContainList contain_git_held;

/**
 * contain_git_held_keep - Remember the repository @e as one whose settings are held, when it lies in @held,
 * the places the session may write.
 *
 * What the user gets: a .git file of the project that names another repository of his does not make that one
 * the session's, so its settings are never written for it.
 */
static int contain_git_held_keep(const WpeContainView *v, const WpeGitEntry *e, const WpeContainList *held)
{
 if (e->kind == WPE_GIT_LINK || !contain_under_any(held, e->path) || !contain_git_may_show(v, e, e->common, held))
  return 0;
 return wpe_contain_list_add(&contain_git_held, e->common);
}

int wpe_contain_git_holds(const char *common)
{
 size_t i;

 for (i = 0; i < contain_git_held.n; i++)
  if (strcmp(contain_git_held.v[i], common) == 0)
   return 1;
 return 0;
}

/* Where the door to the editor is, "" for none. */
static char contain_git_door[WPE_PATH_SIZE];

void wpe_contain_git_door_set(const char *path)
{
 if (wpe_path_copy(contain_git_door, sizeof contain_git_door, path ? path : "") != 0)
  contain_git_door[0] = '\0';
}

/** contain_git_hold_places - contain_git_entry for every repository @places, all a session may write, hold. */
static int contain_git_hold_places(WpeContainView *v, const WpeContainList *places)
{
 size_t i, k;
 int rc = 0;

 for (i = 0; i < places->n && rc == 0; i++) {
  WpeGitScan s;

  if (wpe_git_scan(places->v[i], &s) != 0)
   return -1;
  for (k = 0; k < s.n && rc == 0; k++)
   rc = contain_git_entry(v, &s.v[k], 1, places) || contain_git_held_keep(v, &s.v[k], places) ? -1 : 0;
  for (k = 0; k < s.n && rc == 0; k++)
   rc = contain_git_worktrees_hold(v, s.v[k].common);
  wpe_git_scan_free(&s);
 }
 return rc;
}

/** contain_git_hold_writable - Hold the repositories of the workspace and of the folders in AIHostWrite. */
static int contain_git_hold_writable(WpeContainView *v)
{
 WpeContainList places;
 size_t i;
 int rc = 0;

 memset(&places, 0, sizeof places);
 wpe_contain_list_free(&contain_git_made);
 for (i = 0; i < v->roots.n && rc == 0; i++)
  rc = wpe_contain_list_add(&places, v->roots.v[i]);
 for (i = 0; i < v->rw.n && rc == 0; i++)
  rc = wpe_contain_list_add(&places, v->rw.v[i]);
 if (rc == 0)
  rc = contain_git_hold_places(v, &places);
 wpe_contain_list_free(&places);
 return rc ? -1 : 0;
}

/** contain_host_write_list - The folders AIHostWrite lists, at their real paths.  0, or -1 out of memory. */
static int contain_host_write_list(WpeContainList *out)
{
 const char *c = contain_names_in_force(WPE_CONTAIN_ENV_HOST_WRITE, contain_host_write_folders);
 char tok[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && realpath(tok, real) && contain_is_folder(real) && wpe_contain_list_add(out, real))
   return -1;
 return 0;
}

/** contain_git_user_config - The user's own git settings, read-only (the identity a commit needs). */
static int contain_git_user_config(WpeContainView *v)
{
 char path[WPE_PATH_SIZE], cfg[WPE_PATH_SIZE];

 if (v->home[0] && wpe_path_join(path, sizeof path, v->home, CONTAIN_GITCONFIG_NAME) == 0 &&
     contain_list_add_existing(&v->ro, path))
  return -1;
 if (contain_config_home(cfg, sizeof cfg) && wpe_path_join(path, sizeof path, cfg, "git") == 0 &&
     contain_list_add_existing(&v->ro, path))
  return -1;
 return 0;
}

/**
 * contain_git_repo_find - The repository a workspace belongs to.
 * @root: the workspace; @top: receives the folder that holds the repository's
 * work tree; @gitdir: its git folder; @common: the shared one.
 * Return: 1 when there is one (the workspace's own, or the one above it).
 */
static int contain_git_repo_find(const char *root, char *top, char *gitdir, char *common, size_t n)
{
 WpeGitScan s;
 size_t i, best = 0, bestlen = 0;
 int found = 0;

 if (wpe_git_scan_own(root, &s) != 0)
  return 0;
 for (i = 0; i < s.n; i++) {
  const WpeGitEntry *e = &s.v[i];

  if (e->kind == WPE_GIT_LINK || e->kind == WPE_GIT_BARE || !e->top[0] || !contain_inside(root, e->top))
   continue;
  if (!found || strlen(e->top) > bestlen) {
   best = i;
   bestlen = strlen(e->top);
   found = 1;
  }
 }
 if (found) {
  contain_path_set(top, n, s.v[best].top);
  contain_path_set(gitdir, n, s.v[best].gitdir);
  contain_path_set(common, n, s.v[best].common);
 }
 wpe_git_scan_free(&s);
 return found;
}

/**
 * contain_git_protect_make - Show every git entry the workspaces hold as the
 * command's kind allows (read-only as a whole, or writable with its code-running
 * names read-only), so a command cannot leave code there that the user's own
 * git runs later.
 * @v: the view; @p: the profile (with_git picks the form).
 */
static int contain_git_protect_make(WpeContainView *v, const WpeContainProfile *p)
{
 size_t i, k;
 int rc = 0;

 if (p->view == WPE_CONTAIN_VIEW_GIT)
  return 0;
 for (i = 0; i < v->roots.n && rc == 0; i++) {
  WpeGitScan s;

  if (wpe_git_scan(v->roots.v[i], &s) != 0)
   return -1;
  for (k = 0; k < s.n && rc == 0; k++)
   rc = contain_git_entry(v, &s.v[k], p->with_git, NULL);
  wpe_git_scan_free(&s);
 }
 return rc;
}

#define CONTAIN_ROOM_LAYERS   "layers"         /* the folder of a room that holds the layers of its overlays */
#define CONTAIN_LAYER_NAME_MAX WPE_NAME_SIZE
#define CONTAIN_OVERLAY_UPPER "upper"
#define CONTAIN_OVERLAY_WORK  "work"

/** contain_overlay_has - Is @dir already shown as an overlay of this view? */
static int contain_overlay_has(const WpeContainView *v, const char *dir)
{
 size_t i;

 for (i = 0; i < v->overlays.n; i++)
  if (strcmp(v->overlays.v[i], dir) == 0)
   return 1;
 return 0;
}

/**
 * contain_overlay_paths - Name the private upper and work folders of the next overlay, making none.
 * @base: receives the layer's folder; @upper, @work: receive their paths; @n: their room.
 * Return: 1 when they are named, 0 when no room was given or a path does not fit.
 *
 * What the user gets: what a hook writes into the private copy lands in
 * `layers/<k>/` of the start's own room, which the hook never sees, and goes
 * with the room when the start is over.  Nothing is made yet, so an overlay
 * that will not be mounted leaves no folder and uses no layer number.
 */
static int contain_overlay_paths(char *base, char *upper, char *work, size_t n)
{
 char layers[WPE_PATH_SIZE], name[CONTAIN_LAYER_NAME_MAX];

 if (!contain_given || !contain_given->path[0] || wpe_path_join(layers, sizeof layers, contain_given->path, CONTAIN_ROOM_LAYERS) != 0 ||
     WPE_FMT_WHOLE(name, "%d", contain_given->layers) != WPE_FMT_OK || wpe_path_join(base, n, layers, name) != 0)
  return 0;
 return wpe_path_join(upper, n, base, CONTAIN_OVERLAY_UPPER) == 0 && wpe_path_join(work, n, base, CONTAIN_OVERLAY_WORK) == 0;
}

/**
 * contain_overlay_layers - Make the folders contain_overlay_paths named, and take the layer number.
 * Return: 1 when they were made, 0 when one refused.
 */
static int contain_overlay_layers(const char *base, const char *upper, const char *work)
{
 contain_given->layers++;
 return mkdir(base, 0700) == 0 && mkdir(upper, 0700) == 0 && mkdir(work, 0700) == 0;
}

#define CONTAIN_OVERLAY_PAGE      4096   /* the kernel takes the mount options of one mount in one page */
#define CONTAIN_OVERLAY_FIT_PAGE    1    /* contain_overlay_make: refuse a layer whose options pass the page */
#define CONTAIN_OVERLAY_ANY_LENGTH  0    /* contain_overlay_make: ask for the layer whatever its length */
/* The options string bubblewrap 0.8 to 0.11 builds is
   `upperdir=/oldroot<U>,workdir=/oldroot<W>,lowerdir=/oldroot<L>,userxattr`: each folder is
   reached through /oldroot and the string ends with the user-xattr flag. */
#define CONTAIN_OVERLAY_OPT_LOWER ",lowerdir=/oldroot"
#define CONTAIN_OVERLAY_OPT_UPPER "upperdir=/oldroot"
#define CONTAIN_OVERLAY_OPT_WORK  ",workdir=/oldroot"
#define CONTAIN_OVERLAY_OPT_TAIL  ",userxattr"
#define CONTAIN_TRACE_OVERLAY_LONG "contain overlay too long, shown read-only: "

/** contain_overlay_escaped_len - The length of @s as the overlay options carry it: a backslash, comma or colon takes a backslash before it. */
static size_t contain_overlay_escaped_len(const char *s)
{
 size_t n = 0;

 for (; *s; s++)
  n += (*s == '\\' || *s == ',' || *s == ':') ? 2 : 1;
 return n;
}

/**
 * contain_overlay_options_len - The length of the options string the sandbox builds for one overlay.
 * @lower, @upper, @work: the three folders, as they are given to the sandbox.
 */
static size_t contain_overlay_options_len(const char *lower, const char *upper, const char *work)
{
 return sizeof CONTAIN_OVERLAY_OPT_UPPER - 1 + contain_overlay_escaped_len(upper) +
        sizeof CONTAIN_OVERLAY_OPT_WORK - 1 + contain_overlay_escaped_len(work) +
        sizeof CONTAIN_OVERLAY_OPT_LOWER - 1 + contain_overlay_escaped_len(lower) +
        sizeof CONTAIN_OVERLAY_OPT_TAIL - 1;
}

/**
 * contain_overlay_fits - Do the mount options of this overlay fit in one page?
 * @lower, @upper, @work: the three folders.
 * Return: 1 when the options string, with its closing byte, fits in one page, 0 when it does not.
 *
 * What the user gets: bubblewrap before 0.12 passes the options in one page.
 * In a workspace so deep that they would not fit, the editor decides
 * beforehand to show the git folder read-only, so the checkpoint and the
 * review still work, instead of the start being refused.
 */
static int contain_overlay_fits(const char *lower, const char *upper, const char *work)
{
 return contain_overlay_options_len(lower, upper, work) < CONTAIN_OVERLAY_PAGE;
}

/** contain_overlay_trace_long - Say in the trace that the folder @dir is too deep for an overlay. */
static void contain_overlay_trace_long(const char *dir)
{
 char line[sizeof CONTAIN_TRACE_OVERLAY_LONG + WPE_PATH_SIZE];

 if (WPE_FMT_SHOWN(line, "%s%s", CONTAIN_TRACE_OVERLAY_LONG, dir) == WPE_FMT_OK)
  wpe_child_trace_note(line);
}

/** wpe_contain_overlay_fits - contain_overlay_fits for the unit test of the page edge. */
int wpe_contain_overlay_fits(const char *lower, const char *upper, const char *work)
{
 return contain_overlay_fits(lower, upper, work);
}

/**
 * contain_overlay_make - Show a git folder as read-only with a private layer over it.
 * @v: the view; @dir: the git folder.
 * Return: 1 when it is shown so, 0 when it cannot be (no scratch folder, a
 * folder that is not there, and with @fit_page a path whose mount options pass
 * the page of bubblewrap before 0.12), -1 out of memory.
 *
 * @fit_page is for the callers that have a read-only form to fall back to (the
 * checkpoint and the review's reads).  The hooks' form has none: it asks for
 * the layer whatever its length, notes in the view that it is long, and a start
 * that bubblewrap then refuses says so (a newer bubblewrap mounts it).
 */
static int contain_overlay_make(WpeContainView *v, const char *dir, int fit_page)
{
 char real[WPE_PATH_SIZE], base[WPE_PATH_SIZE], upper[WPE_PATH_SIZE], work[WPE_PATH_SIZE];
 int fits;

 if (!dir[0] || !contain_is_folder(dir) || !realpath(dir, real))
  return 0;
 if (contain_overlay_has(v, real))
  return 1;
 if (!contain_overlay_paths(base, upper, work, sizeof upper))
  return 0;
 fits = contain_overlay_fits(real, upper, work);
 if (fit_page && !fits) {
  contain_overlay_trace_long(real);
  return 0;
 }
 if (!contain_overlay_layers(base, upper, work))
  return 0;
 if (!fits)
  v->overlay_deep = 1;    /* the hooks' form starts anyway: a newer bubblewrap mounts it, an older one says why it could not; set only for a layer that exists */
 if (wpe_contain_list_add(&v->overlays, real) || wpe_contain_list_add(&v->overlay_uppers, upper) ||
     wpe_contain_list_add(&v->overlay_works, work))
  return -1;
 return 1;
}

/**
 * contain_git_read_show - Show a git folder to a read or checkpoint git.
 * @v: the view; @dir: the git folder.
 *
 * What the user gets: a filter that keeps its data in the git folder (the
 * large-file stores do) works while the checkpoint is taken, and the real
 * folder stays as it was.  With no layer to give (no scratch folder) the
 * folder is shown read-only whole, and a filter that writes there then fails.
 * Return: 0, or -1 out of memory.
 */
static int contain_git_read_show(WpeContainView *v, const char *dir)
{
 int made = contain_overlay_make(v, dir, CONTAIN_OVERLAY_FIT_PAGE);

 if (made < 0)
  return -1;
 if (made > 0)
  return 0;
 return contain_list_add_existing(&v->ro, dir) ? -1 : 0;
}

/**
 * contain_git_hooks_show - Show a git folder to the user's hooks, as a private copy.
 * @v: the view; @dir: the git folder.
 * Return: 0 when it is shown so, or lies inside a workspace root that is (the
 * root's layer holds it); -1 when no layer can be made or out of memory, so
 * the start is refused rather than shown with the real folder writable or
 * not at all.
 *
 * What the user gets: a hook of theirs that writes the index, a ref, a state
 * file or the stash writes into a layer that is dropped with the run, and
 * the real git folder is as it was.
 */
static int contain_git_hooks_show(WpeContainView *v, const char *dir)
{
 size_t i;

 for (i = 0; i < v->roots.n; i++)
  if (contain_inside(dir, v->roots.v[i]))
   return 0;
 return contain_overlay_make(v, dir, CONTAIN_OVERLAY_ANY_LENGTH) > 0 ? 0 : -1;
}

/**
 * contain_git_place - The one place a git folder enters an editor git's view.
 * @v: the view; @p: the profile (its form decides); @gitdir, @common: the repository's folders.
 *
 * What the user gets: the review's reads and the checkpoint see the git folder
 * read-only whole, so no filter or program they run can leave anything in it;
 * the user's own commit sees it writable where git keeps data, with the names
 * git runs things through (config, hooks, info) read-only, and the watch looks
 * at it afterwards.  No form has a writable git folder together with a writable work tree.
 * The questions about the repository itself (where its hooks are, its settings) start no
 * filter, so they are shown it read-only with no layer: the end of a view with a layer waits
 * for everything any program is writing to that disk.
 */
static int contain_git_place(WpeContainView *v, const WpeContainProfile *p, const char *gitdir, const char *common)
{
 if (p->git_form == WPE_CONTAIN_FORM_HOOKS) {
  if (contain_git_hooks_show(v, gitdir))
   return -1;
  return strcmp(common, gitdir) != 0 ? contain_git_hooks_show(v, common) : 0;
 }
 if (p->git_form == WPE_CONTAIN_FORM_COMMIT) {
  if (contain_git_form(v, gitdir, 1))
   return -1;
  if (strcmp(common, gitdir) != 0 && contain_git_form(v, common, 1))
   return -1;
  return contain_git_worktrees_hold(v, common);
 }
 if (p->facts == WPE_CONTAIN_FACTS_REPO)
  return contain_list_add_existing(&v->ro, gitdir) || contain_list_add_existing(&v->ro, common) ? -1 : 0;
 if (contain_git_read_show(v, gitdir))
  return -1;
 return strcmp(common, gitdir) != 0 ? contain_git_read_show(v, common) : 0;
}

/**
 * contain_given_ro_add - Show a store or a held room to the start, read-only.
 * @v: the view; @r: the room.
 * Return: 0, or -1 when it is not one that may be read or out of memory.
 *
 * A store is shown by its `out/` (the objects and the index a checkpoint made); a held
 * room by its `in/` (what only the editor wrote).  A start room is never given to read.
 */
static int contain_given_ro_add(WpeContainView *v, const WpeContainRoom *r)
{
 char part[WPE_PATH_SIZE];
 int rc;

 if (r->kind == WPE_ROOM_START || !r->path[0])
  return -1;
 rc = r->kind == WPE_ROOM_HELD ? wpe_contain_room_in(r, "", part, sizeof part)
                               : wpe_contain_room_out(r, "", part, sizeof part);
 if (rc != 0 || wpe_contain_list_add(&v->rooms_ro, r->path))
  return -1;
 return contain_list_add_existing(&v->ro, part) ? -1 : 0;
}

/**
 * contain_git_room_make - Show a start of the editor's git its room.
 * @v: the view.
 * Return: 0, or -1 when no room was given (the start is then refused) or out of memory.
 *
 * What the user gets: the only folder of the editor's own that a git start can write is
 * the `out/` of its room; its `in/` and every store or held room it was given are
 * read-only.  The room is marked used and forgotten here, so a second start cannot be
 * given the same room by mistake.
 */
static int contain_git_room_make(WpeContainView *v)
{
 char out[WPE_PATH_SIZE], in[WPE_PATH_SIZE];
 size_t i;

 if (!contain_given || !contain_given->path[0] || wpe_contain_room_out(contain_given, "", out, sizeof out) != 0 ||
     wpe_contain_room_in(contain_given, "", in, sizeof in) != 0 ||
     wpe_path_copy(v->room, sizeof v->room, contain_given->path) != 0)
  return -1;
 v->room_used_before = contain_given->used;
 contain_given->used = 1;
 if (contain_list_add_existing(&v->rw, out) || contain_list_add_existing(&v->ro, in))
  return -1;
 for (i = 0; contain_given_ro[i]; i++)
  if (contain_given_ro_add(v, contain_given_ro[i]))
   return -1;
 contain_given = NULL;
 contain_given_ro[0] = NULL;
 return 0;
}

/**
 * contain_hook_caches_show - Show the hooks the caches of the managers the table names.
 * @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: the pre-commit framework finds the tools it installed before, at the paths its
 * environments hold, and what it writes there is dropped with the run.  A cache that is not there, or
 * that the place gate refuses (a home, a folder above one), is not shown.
 */
static int contain_hook_caches_show(WpeContainView *v)
{
 const ContainHookCache *c;
 char host[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 v->hook_caches = 0;
 for (c = contain_hook_caches; c->name; c++) {
  if (!contain_hook_cache_host(c, host, sizeof host) || !contain_is_folder(host) || !realpath(host, real))
   continue;
  if (!contain_place_gate(v, real, 0))
   continue;
  if (contain_overlay_make(v, real, CONTAIN_OVERLAY_ANY_LENGTH) < 0)
   return -1;
  v->hook_caches |= 1u << (c - contain_hook_caches);
 }
 return 0;
}

/* The files of a folder that tell git what to leave out and how to store a file below it. */
static const char *const contain_git_folder_rules[] = { ".gitignore", ".gitattributes", NULL };

/**
 * contain_git_rules_show - Show the rules files of @folder, read-only, those that are there.
 * @v: the view; @folder: a real path.  Return: 0, or -1 out of memory.
 *
 * A link is left out: git follows none for these two names.  A folder behind a mount that does not
 * answer is not looked into.
 */
static int contain_git_rules_show(WpeContainView *v, const char *folder)
{
 char path[WPE_PATH_SIZE];
 struct stat st;
 int i;

 for (i = 0; contain_git_folder_rules[i]; i++)
  if (wpe_path_join(path, sizeof path, folder, contain_git_folder_rules[i]) == 0 && !wpe_read_path_silent(path) &&
      lstat(path, &st) == 0 && S_ISREG(st.st_mode) && contain_view_show_file(v, path))
   return -1;
 return 0;
}

/**
 * contain_git_rules_above - Show the rules git reads between a repository's top and a workspace below it.
 * @v: the view; @top: the folder that holds the work tree; @root: the workspace.  Return: 0, or -1 out of memory.
 *
 * What the user gets: with a folder of a repository opened, what the .gitignore files above it leave
 * out stays out, and the .gitattributes files above it say how a file is stored, as in a terminal.
 * Nothing else of those folders is shown; a workspace that is the top has no folder above it here.
 */
static int contain_git_rules_above(WpeContainView *v, const char *top, const char *root)
{
 char folder[WPE_PATH_SIZE];
 char *slash;

 if (wpe_path_copy(folder, sizeof folder, root))
  return 0;
 while (strcmp(folder, top) != 0 && (slash = strrchr(folder, '/')) != NULL) {
  slash[slash == folder] = '\0';
  if (!contain_inside(folder, top))
   break;
  if (contain_git_rules_show(v, folder))
   return -1;
 }
 return 0;
}

/**
 * contain_git_make - What a git of the checkpoint or the review is shown
 * besides the workspace: the repository's own folders, writable (its index and
 * objects), the room its answers go through, and the user's git settings.
 */
static int contain_git_make(WpeContainView *v, const WpeContainProfile *p)
{
 char top[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; i < v->roots.n; i++) {
  if (contain_list_add_existing(&v->ro, v->roots.v[i]))
   return -1;     /* the work tree is read-only in every form: a filter or a program of the workspace writes nothing there */
  if (p->git_form == WPE_CONTAIN_FORM_HOOKS && contain_overlay_make(v, v->roots.v[i], CONTAIN_OVERLAY_ANY_LENGTH) <= 0)
   return -1;     /* ... but the user's hooks, which write there: a private layer that is dropped, or no start at all */
  if (!contain_git_repo_find(v->roots.v[i], top, gitdir, common, sizeof top))
   continue;
  if (contain_git_place(v, p, gitdir, common) || contain_git_rules_above(v, top, v->roots.v[i]))
   return -1;
 }
 if (p->git_form == WPE_CONTAIN_FORM_HOOKS && contain_hook_caches_show(v))
  return -1;
 if (p->home_read && contain_read_folder_add(v, &v->ro, v->home, CONTAIN_KEY_READ))
  return -1;
 if (contain_git_room_make(v))
  return -1;
 return contain_git_user_config(v);
}

/**
 * contain_hook_program - The name of the program a hook's command runs.
 * @spec: the start (/bin/sh -c "<command>"); @name: receives the program's
 * base name, "" when there is none or it is not a plain name.
 */
static void contain_hook_program(const WpeChildSpec *spec, char *name, size_t n)
{
 const char *cmd = spec && spec->argv && spec->argv[0] && spec->argv[1] && spec->argv[2] ? spec->argv[2] : "";
 size_t len, from = 0, i;

 name[0] = '\0';
 while (cmd[from] == ' ' || cmd[from] == '\t')
  from++;
 len = strcspn(cmd + from, " \t;|&<>()");
 for (i = len; i > 0 && cmd[from + i - 1] != '/'; i--)
  ;
 len -= i;
 if (len == 0 || len >= n || strncmp(cmd + from + i, "..", 2) == 0 || (cmd[from + i] == '.' && len == 1))
  return;
 memcpy(name, cmd + from + i, len);
 name[len] = '\0';
}

/**
 * contain_hook_make - What the formatter hook is shown besides the workspace:
 * the settings a formatter reads.
 * @v: the view; @spec: the start, whose command names the formatter.
 *
 * The configuration folder holds other programs' logins and tokens, so the
 * hook sees only the folder named like its own program and the dotfiles
 * formatters read from the home.  A formatter that keeps its settings
 * elsewhere formats in its default style; AIContainRead shows more.
 */
static int contain_hook_make(WpeContainView *v, const WpeChildSpec *spec)
{
 static const char *const dotfiles[] = { ".clang-format", ".editorconfig", NULL };
 char cfg[WPE_PATH_SIZE], path[WPE_PATH_SIZE], program[WPE_NAME_SIZE];
 struct dirent *e;
 DIR *d;
 int i;

 contain_hook_program(spec, program, sizeof program);
 if (program[0] && contain_config_home(cfg, sizeof cfg) && wpe_path_join(path, sizeof path, cfg, program) == 0 &&
     contain_list_add_existing(&v->ro, path))
  return -1;
 if (!v->home[0])
  return 0;
 for (i = 0; dotfiles[i]; i++)
  if (wpe_path_join(path, sizeof path, v->home, dotfiles[i]) == 0 &&
      contain_list_add_existing(&v->ro, path))
   return -1;
 d = opendir(v->home);
 while (d && (e = readdir(d)) != NULL)
  if (strncmp(e->d_name, ".prettierrc", strlen(".prettierrc")) == 0 &&
      wpe_path_join(path, sizeof path, v->home, e->d_name) == 0 &&
      contain_list_add_existing(&v->ro, path)) {
   closedir(d);
   return -1;
  }
 if (d)
  closedir(d);
 return 0;
}

/**
 * contain_signing_make - The agent a signed commit reaches: the ssh agent's
 * socket, or gpg's folder and the agent's sockets.
 */
static int contain_signing_make(WpeContainView *v, const WpeContainProfile *p)
{
 const char *sock = getenv(CONTAIN_SSH_SOCK_ENV);
 const char *run = getenv(CONTAIN_RUNTIME_ENV);
 char path[WPE_PATH_SIZE];

 if (p->signing == WPE_CONTAIN_SIGN_SSH && sock && sock[0] == '/' &&
     contain_list_add_existing(&v->sockets, sock))
  return -1;
 if (p->signing != WPE_CONTAIN_SIGN_GPG)
  return 0;
 if (v->home[0] && wpe_path_join(path, sizeof path, v->home, CONTAIN_GNUPG_NAME) == 0 &&
     contain_list_add_existing(&v->ro, path))
  return -1;
 if (run && run[0] == '/' && wpe_path_join(path, sizeof path, run, CONTAIN_GNUPG_RUN_DIR) == 0 &&
     contain_list_add_existing(&v->rw, path))
  return -1;
 return 0;
}

/**
 * contain_facts_files_make - Show a git that is asked what the user's git reads
 * the config files the user's git read, read-only.
 * @v: the view; @p: the profile (only a git-facts one is shown them).
 *
 * What the user gets: a hooks folder set in ~/.gitconfig, in a file it includes
 * or in the file GIT_CONFIG_GLOBAL names reaches the review's answer, so the
 * review marks the hook the user's git would run.
 */
static int contain_facts_files_make(WpeContainView *v, const WpeContainProfile *p)
{
 size_t i;

 if (p->facts != WPE_CONTAIN_FACTS_REPO)
  return 0;
 for (i = 0; i < contain_facts_files.n; i++)
  if (contain_list_add_existing(&v->ro, contain_facts_files.v[i]) ||
      contain_link_way(v, contain_facts_files.v[i]))      /* git opens its own files by the name, a link or not */
   return -1;
 return contain_list_add_existing(&v->ro, contain_facts_also) ? -1 : 0;
}

/** contain_profile_places - The places that belong to the profile's own kind. */
static int contain_profile_places(WpeContainView *v, const WpeContainProfile *p, const WpeChildSpec *spec)
{
 if (p->view == WPE_CONTAIN_VIEW_HOOK)
  return contain_hook_make(v, spec);
 if (p->view == WPE_CONTAIN_VIEW_GIT)
  return contain_git_make(v, p) || contain_facts_files_make(v, p) || contain_signing_make(v, p);
 return 0;
}

/**
 * contain_home_resolve - Take the home once, at its real path.
 * @v: the view, its home as the process names it.
 *
 * A home reached through a link is emptied and masked at its real place; the
 * name the process uses for it is made a link to that place after the masks
 * (contain_link_name), so one place has one name in the view.
 */
static void contain_home_resolve(WpeContainView *v)
{
 char real[WPE_PATH_SIZE];

 if (!v->home[0] || !realpath(v->home, real) || strcmp(real, v->home) == 0)
  return;
 contain_path_set(v->home_name, sizeof v->home_name, v->home);
 contain_path_set(v->home, sizeof v->home, real);
}

/**
 * contain_lock_has_places - Is @p a command of the assistant's tools or hook?
 * Return: 1 when the helper restricts its files to the view's places.  The
 * editor's own git (rooms and layers of its own) and the engines (their
 * logins) have views the places list does not describe; the helper still
 * applies its filter and its socket and signal scope to them.
 */
static int contain_lock_has_places(const WpeContainProfile *p)
{
 if (p->git_form != WPE_CONTAIN_FORM_NONE)
  return 0;
 return p->view == WPE_CONTAIN_VIEW_TOOL || p->view == WPE_CONTAIN_VIEW_HOOK;
}

/**
 * contain_view_lock - Say what the helper is to restrict in itself for this view.
 * @v: the view, its helper set; @p: the profile; @sys: what the system gives.
 *
 * Inside namespaces the helper restricts to the places the namespaces show (a
 * second wall behind the first).  With no namespace it is the only wall: it
 * restricts to the same places on the host and refuses the network; which
 * kernel rule or filter does each is the helper's to decide (and to measure),
 * not this function's.
 */
static void contain_view_lock(WpeContainView *v, const WpeContainProfile *p, const WpeContainSystem *sys)
{
 if (!sys->supervised || !sys->lock || !contain_lock_has_places(p))
  return;
 v->lock_abi_cap = sys->lock_start_cap ? sys->lock_start_cap : sys->lock_abi_cap;
 v->lock_no_landlock = sys->lock_no_landlock;
 v->lock_no_filter = sys->lock_no_filter;
 if (!contain_in_landlock(p, sys)) {
  v->lock = WPE_CONTAIN_LOCK_NS;
  return;
 }
 v->lock = WPE_CONTAIN_LOCK_HOST;
 v->lock_net_off = 1;
}

#define CONTAIN_MARKS_MAX 100000          /* the most lines the seam asks (the helper takes no more) */

/**
 * contain_spec_streams - What the command's standard error is made, from what the
 * caller asked of its start.
 * @spec: the start.
 * Return: WPE_CONTAIN_STREAMS_OUT (errors with the output: the one stream a result
 * reads) or _NULL (errors dropped), or _MERGED for a start that asks for a
 * stream of its own, which a sandbox cannot give: its descriptor 2 is the
 * sandbox's own stream.
 */
static int contain_spec_streams(const WpeChildSpec *spec)
{
 if (spec->command_stderr_pipe)
  return WPE_CONTAIN_STREAMS_OWN;
 if (spec->stderr_to_stdout)
  return WPE_CONTAIN_STREAMS_OUT;
 if (spec->stderr_to_null)
  return WPE_CONTAIN_STREAMS_NULL;
 return WPE_CONTAIN_STREAMS_MERGED;
}

/**
 * contain_seam_marks - How many lines of its own the seam makes the helper say.
 * Return: 0 for none (the seam word is absent), 1 for "helper-word", N for
 * "helper-word=N", cut to CONTAIN_MARKS_MAX.
 */
static long contain_seam_marks(void)
{
 char rest[CONTAIN_LOCK_CAP_MAX];
 long n;

 if (!contain_force_word(WPE_CONTAIN_FORCE_HELPER_WORD, rest, sizeof rest))
  return 0;
 if (rest[0] != '=')
  return 1;
 n = strtol(rest + 1, NULL, 10);
 if (n < 0)
  return 0;
 return n > CONTAIN_MARKS_MAX ? CONTAIN_MARKS_MAX : n;
}

/**
 * contain_endpoint_of - What the forwarded port of a profile's endpoint network leads to.
 * @p: the profile.  Return: WPE_CONTAIN_ENDPOINT_PROXY or WPE_CONTAIN_ENDPOINT_OLLAMA.
 *
 * The profile says; the test seam (WPE_CONTAIN_ENV_ENDPOINT, environment only) says "ollama" for
 * every endpoint profile, so the filter is tried by the engines that exist today.
 */
static int contain_endpoint_of(const WpeContainProfile *p)
{
 const char *seam = getenv(WPE_CONTAIN_ENV_ENDPOINT);

 if (p->net != WPE_CONTAIN_NET_ENDPOINT || p->endpoint == WPE_CONTAIN_ENDPOINT_LANE)
  return p->endpoint;
 if (seam && strcmp(seam, WPE_CONTAIN_ENDPOINT_NAME_OLLAMA) == 0)
  return WPE_CONTAIN_ENDPOINT_OLLAMA;
 return p->endpoint;
}

/** contain_endpoint_port - The editor's port the sandbox of @p is forwarded to: the proxy's or the filter's. */
static int contain_endpoint_port(const WpeContainProfile *p)
{
 if (contain_endpoint_of(p) == WPE_CONTAIN_ENDPOINT_LANE)
  return contain_lane ? (int)contain_lane->forward_port : 0;      /* the port the lane named */
 if (contain_endpoint_of(p) == WPE_CONTAIN_ENDPOINT_OLLAMA)
  return wpe_contain_ollama_port();
 return wpe_contain_egress_port(p);
}

/**
 * contain_view_begin - The part of every view that does not depend on what is shown of the files:
 * the wrappers, the network, the helper and the command's standard error.
 * @v: receives the view; @p: the profile; @sys: what the system gives; @spec: the start.
 */
static void contain_view_begin(WpeContainView *v, const WpeContainProfile *p,
                               const WpeContainSystem *sys, const WpeChildSpec *spec)
{
 int pasta;

 char here[WPE_PATH_SIZE];
 const char *start = contain_workspace_of(spec, here, sizeof here);

 memset(v, 0, sizeof *v);
 contain_home_real(v->wide_home, sizeof v->wide_home);
 if (!start || wpe_path_copy(contain_dns_start, sizeof contain_dns_start, start) != 0)
  contain_dns_start[0] = '\0';
 v->net = contain_network_in_force(p, sys, &v->dns);
 pasta = contain_net_uses_pasta(v->net);
 if (v->net == WPE_CONTAIN_NET_ENDPOINT)
  v->forward_port = contain_endpoint_port(p);
 if (v->net == WPE_CONTAIN_NET_USER)
  contain_dns_system_in_run(v->user_resolver, sizeof v->user_resolver);
 v->profile_name = p->name;
 v->bwrap = sys->bwrap;
 v->pasta = pasta ? sys->pasta_path : NULL;
 v->ip = pasta ? sys->ip_path : NULL;
 if (p->view != WPE_CONTAIN_VIEW_HOST) {
  v->helper = sys->supervised ? sys->helper : NULL;
  v->as_pid1 = sys->supervised || sys->naive_pid1;
 } else if (sys->supervised && sys->helper[0]) {
  v->hosted_check = sys->helper;
 }
 if (sys->helper_found[0])
  v->helper_found = sys->helper_found;
 v->streams = contain_spec_streams(spec);
 v->marks = contain_seam_marks();
}

/**
 * contain_runtime_folder - One of the user's runtime folders, as a real path.
 * @which: CONTAIN_RUNTIME_KIND_*; @out, @n: receive it.
 * Return: 1 when that folder exists, else 0.
 *
 * The one place the editor reads them from, for the mask that hides them and for the views that
 * must never show them again.  There are two: the one XDG_RUNTIME_DIR names, and the one the system
 * makes for the user, /run/user/<uid>, which a session that does not set the variable (an ssh
 * login, a service) or sets it elsewhere still has.
 */
#define CONTAIN_RUNTIME_KIND_ENV    0
#define CONTAIN_RUNTIME_KIND_SYSTEM 1
#define CONTAIN_RUNTIME_KINDS       2
static int contain_runtime_folder(int which, char *out, size_t n)
{
 const char *dir = NULL;
 char own[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (which == CONTAIN_RUNTIME_KIND_ENV)
  dir = getenv(CONTAIN_RUNTIME_ENV);
 else if (WPE_FMT_WHOLE(own, "/run/user/%lu", (unsigned long)getuid()) == WPE_FMT_OK)
  dir = own;
 if (!dir || dir[0] != '/' || !contain_is_folder(dir) || !realpath(dir, real))
  return 0;
 return wpe_path_copy(out, n, real) == 0;
}

/**
 * contain_runtime_touches - Is @real a runtime folder, one inside it, or a folder that holds one?
 * @real: a real path.  Return: 1 when showing it would show a runtime folder.
 */
static int contain_runtime_touches(const char *real)
{
 char runtime[WPE_PATH_SIZE];
 int k;

 for (k = 0; k < CONTAIN_RUNTIME_KINDS; k++)
  if (contain_runtime_folder(k, runtime, sizeof runtime) &&
      (contain_inside(real, runtime) || contain_inside(runtime, real)))
   return 1;
 return 0;
}

/**
 * wpe_contain_view_host_runtime - Hide the user's runtime folders (XDG_RUNTIME_DIR and /run/user/<uid>) wherever they are.
 * @v: the view.  Return: 0, or -1 out of memory.
 *
 * The folder holds the session bus and the user's systemd socket; one a program of the engine
 * reached could start anything outside the sandbox.  The one under /run is emptied with /run; a
 * folder anywhere else is hidden last, as a mask, so a bind over it cannot show it again.
 */
int wpe_contain_view_host_runtime(WpeContainView *v)
{
 char real[WPE_PATH_SIZE];
 int k;

 for (k = 0; k < CONTAIN_RUNTIME_KINDS; k++)
  if (contain_runtime_folder(k, real, sizeof real) && wpe_contain_list_add(&v->mask_dirs, real) != 0)
   return -1;
 return 0;
}

/* Why a folder the user listed for the hosted command is refused, besides the place gate's own reasons. */
#define CONTAIN_WHY_PLACE_PRIVATE "is, or holds, a folder the sandbox keeps empty (/tmp, /var/tmp, /run)"
#define CONTAIN_WHY_PLACE_RUNTIME "is, holds or lies inside your runtime folder"

/* The keys that list the hosted command's folders, as the refusal names them. */
#define CONTAIN_KEY_HOST_READ  "AIHostRead"
#define CONTAIN_KEY_HOST_WRITE "AIHostWrite"

/** contain_host_refuse - Remember the first folder the gate refused, and the key that listed it. */
static void contain_host_refuse(WpeContainView *v, const char *real, const char *why, const char *key)
{
 if (v->refused_why)
  return;
 contain_path_set(v->refused_place, sizeof v->refused_place, real);
 v->refused_why = why;
 v->refused_key = key;
 contain_say_reach(v, real, why, key);
}

/* ---- the names of the host view: one owner ----------------------------------------------------
   A view has two layers that never mix.  Places are mounts: a folder is bound once, at its real path,
   after one gate looked at that real path.  Names are not mounts: a name the command uses is a link
   (or an empty folder a ".." climbs) laid after every bind and every mask, so what a name shows is
   exactly what its real path shows, and no name can go around the empty home or a mask.  Every name
   enters through contain_name_ask. */

/* Why a name or a folder is refused, in the words the pane shows after the folder's name. */
#define CONTAIN_WHY_PLACE_ROOT       "is the whole file system"
#define CONTAIN_WHY_PLACE_HOMES      "holds your home and the homes of other users"
#define CONTAIN_WHY_PLACE_LINK       "is a link, and a link cannot be shown"
#define CONTAIN_WHY_PLACE_CREDENTIAL "is, or lies inside, a place your credentials are kept in"
#define CONTAIN_WHY_PLACE_GATE       "is a place the sandbox does not show (a wide folder, or one that holds your settings)"
#define CONTAIN_WHY_PLACE_UNLISTED   "is in your home and is not listed"
#define CONTAIN_WHY_VIEW_CHECK       "has a name that overlaps a place the command may not see"
#define CONTAIN_KEY_VIEW             "the sandbox view"
/* The key the refusal of a workspace names (contain_plan_refuse_place tells it from a listed folder). */
#define CONTAIN_KEY_WORKSPACE        "the workspace"
#define CONTAIN_WHY_CHECK_PLACE      "would show a place the command may not see (the whole file system, your home or a folder above it, or a link)"
#define CONTAIN_WHY_CHECK_ONCE       "would show one folder or file under two names"
#define CONTAIN_WHY_CHECK_MASK       "would hide a place the view does not show"
#define CONTAIN_WHY_CHECK_HIDDEN     "would show a place your credentials are kept in"
#define CONTAIN_WHY_CHECK_OWN        "would show the editor's own state or temporary folder"
#define CONTAIN_WHY_CHECK_GIT        "would give a git folder a form its command may not have"
#define CONTAIN_WHY_CHECK_SOCKET     "would show a socket the command may not use"
#define CONTAIN_NAME_HOPS_MAX        40      /* the kernel's own bound on the links of one path */
#define CONTAIN_TRACE_NAME_DROPPED   "contain name not shown: "

/* What a spot asked of the name layer finds: free, laid already as asked, or not to be laid. */
#define CONTAIN_SPOT_FREE    0
#define CONTAIN_SPOT_HAVE    1
#define CONTAIN_SPOT_REFUSED 2
#define CONTAIN_LAY_REFUSED  1

/** contain_in_emptied - Is @spot strictly inside a folder the host view empties (the emptied home itself is shown)? */
static int contain_in_emptied(const WpeContainView *v, const char *spot)
{
 size_t i;

 if (v->home[0] && strcmp(spot, v->home) == 0)
  return 0;
 for (i = 0; contain_host_private[i]; i++)
  if (strcmp(spot, contain_host_private[i]) != 0 && contain_inside(spot, contain_host_private[i]))
   return 1;
 return v->home[0] && contain_inside(spot, v->home);
}

/**
 * contain_view_hides - Would the command not find the real path @spot unless something shows it?
 * @v: the view; @spot: a real path.
 * Return: 1 when it is hidden.  The host view hides what lies strictly inside an emptied folder and is
 * not inside a bound place; every other view hides what no bound or system place holds.  The one
 * question the names are decided by.
 */
static int contain_view_hides(const WpeContainView *v, const char *spot)
{
 if (!v->host_files)
  return !contain_bound_any(v, spot);
 return contain_in_emptied(v, spot) && !contain_bound_under(v, spot);
}

/** contain_credential_inside - Is @real a place the masks hide (a credential place), or inside one? */
static int contain_credential_inside(WpeContainView *v, const char *real)
{
 size_t i;

 if (!v->mask_probe_made)
  contain_mask_probe_make(v, v->home);
 for (i = 0; i < v->mask_probe.n; i++)
  if (contain_inside(real, v->mask_probe.v[i]))
   return 1;
 return 0;
}

/**
 * contain_credential_listed_note - Remember that the user named a credential place themself.
 * @v: the view; @real: a place of AIContainRead, a grant, or a lane's --ro or --rw, as a real path.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a place where credentials are kept (~/.ssh, ~/.gnupg, ~/.config/gh) that the
 * user lists in the assistant's own place list stays shown, as a peer tool honours an explicit
 * mount, and the pane says so in one line (wpe_contain_credential_note_once).  It is never shown
 * through a wider place: that is refused by contain_check_hidden.  AIHostRead keeps refusing
 * (contain_name_why_not), since there the list feeds a third party's engine.
 */
static int contain_credential_listed_note(WpeContainView *v, const char *real)
{
 if (!contain_credential_inside(v, real))
  return 0;
 return wpe_contain_list_add(&v->credential_listed, real);
}

/** contain_name_holds_emptied - Is @real an emptied folder, or does it hold one? */
static int contain_name_holds_emptied(const char *real)
{
 size_t i;

 for (i = 0; contain_host_private[i]; i++)
  if (contain_inside(contain_host_private[i], real))
   return 1;
 return 0;
}

/* ---- the hidden places and their other paths: one owner ----------------------------------------
   The view hides paths, but what must stay hidden are folders and files, and one folder has as many
   paths as the kernel has mounts of it.  For every place a view hides this owner reads the mount table
   once and lists the other paths at which the same folder or file can be opened.  Three readers use
   that list and nothing else does: the first reason of every place gate (contain_name_why_place), the
   cover step (contain_view_cover) and the check (contain_check_hidden).  A place asked at, inside or
   over an other path is refused with the first path named; an other path the view would show anyway
   is covered like a mask; a table that cannot be read refuses the start. */

#define CONTAIN_WHY_PLACE_SECOND  "is at another mount"
#define CONTAIN_WHY_PLACE_HOLDS   "holds another mount of a place the sandbox hides"
#define CONTAIN_WHY_REACH_UNREAD  "could not tell where else your home can be read"
#define CONTAIN_WHY_CHECK_REACH   "would show a second path to a place the command may not see"
#define CONTAIN_WHY_CHECK_DNS     "would lay a name over the resolver file the command is shown"
#define CONTAIN_YOUR_HOME_WORDS   "your home"
#define CONTAIN_SAY_SECOND_FMT \
 "[AI] not started: %s lists %s, which is %s at another mount. List %s instead."
#define CONTAIN_SAY_SECOND_WORKSPACE_FMT \
 "[AI] not started: the workspace %s is %s at another mount. Open %s and start again."
#define CONTAIN_SAY_HOLDS_FMT \
 "[AI] not started: %s lists %s, which holds another mount of %s (%s)."
#define CONTAIN_SAY_HOLDS_WORKSPACE_FMT \
 "[AI] not started: the workspace %s holds another mount of %s (%s). It is too wide to protect: open a project folder and start again."
#define CONTAIN_WHY_PLACE_UNCOVERED "is another mount of a place the sandbox hides, and hiding it would hide the folder that holds it"
#define CONTAIN_SAY_UNCOVERED_FMT \
 "[AI] not started: %s shows the old %s at another mount, and it can be hidden only with the folder that holds it (%s), which the command needs. Remove that mount and start again."
#define CONTAIN_SAY_UNREAD_FMT \
 "[AI] not started: the editor could not read where this system's file systems are mounted (%s), so it cannot tell where else your home can be read."

/* What the last gate that refused a place found: the first path of a place asked at another mount, or the
   other path a place asked holds.  Read at once by contain_host_refuse, which words the refusal. */
static struct {
 char first[WPE_PATH_SIZE];
 char other[WPE_PATH_SIZE];
 char place[WPE_PATH_SIZE];
} contain_hit;

/** contain_words_for - The name of a hidden place in a sentence: "your home", or its folder. */
static const char *contain_words_for(const WpeContainView *v, const char *place)
{
 if (v->home[0] && strcmp(place, v->home) == 0)
  return CONTAIN_YOUR_HOME_WORDS;
 return place;
}

/** contain_tail_of - What @path adds to the folder @base: "" for the folder itself, else "/more".  NULL when @path is not inside @base. */
static const char *contain_tail_of(const char *base, const char *path)
{
 size_t n = strlen(base);

 if (!contain_inside(path, base))
  return NULL;
 if (n > 1 && base[n - 1] == '/')
  n--;
 if (n == 1)
  n = 0;
 if (n == 0 && (path[0] == '\0' || strcmp(path, "/") == 0))   /* "/" inside "/" is the folder itself */
  return "";
 return path + n;
}

/** contain_path_cat - @base and @tail ("" or "/more") as one path.  Return: 0, or -1 when it does not fit. */
static int contain_path_cat(char *out, size_t n, const char *base, const char *tail)
{
 if (strcmp(base, "/") == 0)
  base = "";
 if (wpe_fmt_whole(out, n, "%s%s", base, tail) != WPE_FMT_OK)
  return -1;
 if (!out[0])
  return wpe_path_copy(out, n, "/");
 return 0;
}

/** contain_hidden_why - Does a place lie at, inside or over another path of a hidden place?
 * @v: the view; @real: the place as a real path.
 * Return: NULL, or CONTAIN_WHY_PLACE_SECOND (it is another path of a hidden place: the first path is
 * remembered) or CONTAIN_WHY_PLACE_HOLDS (it holds one: that path is remembered).
 *
 * What the user gets: a folder named by a second path of the home (a bind of it somewhere else) is
 * refused with the path it is known by, not shown with the credentials the empty home keeps out. */
static const char *contain_hidden_why(const WpeContainView *v, const char *real)
{
 const WpeContainReach *e;
 const char *tail;
 size_t i;

 for (i = 0; i < v->others_n; i++) {
  e = &v->others[i];
  tail = contain_tail_of(e->other, real);
  if (tail) {
   if (contain_path_cat(contain_hit.first, sizeof contain_hit.first, e->first, tail) != 0)
    contain_path_set(contain_hit.first, sizeof contain_hit.first, e->first);
   contain_path_set(contain_hit.place, sizeof contain_hit.place, e->place);
   return CONTAIN_WHY_PLACE_SECOND;
  }
  if (contain_inside(e->other, real)) {
   contain_path_set(contain_hit.other, sizeof contain_hit.other, e->other);
   contain_path_set(contain_hit.place, sizeof contain_hit.place, e->place);
   return CONTAIN_WHY_PLACE_HOLDS;
  }
 }
 return NULL;
}

/**
 * contain_say_reach - Word a refusal that names a second mount, once the gate has said why.
 * @v: the view, its refusal just recorded; @real: the place; @why, @key: as recorded.
 *
 * What the user gets: the pane says which folder is the same as which, and which one to list or open
 * instead, in one line whose end is the next step.
 */
static void contain_say_reach(WpeContainView *v, const char *real, const char *why, const char *key)
{
 int workspace = strcmp(key, CONTAIN_KEY_WORKSPACE) == 0;
 const char *hidden = contain_words_for(v, contain_hit.place);
 int second = strcmp(why, CONTAIN_WHY_PLACE_SECOND) == 0;
 int holds = strcmp(why, CONTAIN_WHY_PLACE_HOLDS) == 0;

 v->refused_say[0] = '\0';
 if (second && workspace)
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_SECOND_WORKSPACE_FMT, real, contain_hit.first, contain_hit.first);
 else if (second)
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_SECOND_FMT, key, real, contain_hit.first, contain_hit.first);
 else if (holds && workspace)
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_HOLDS_WORKSPACE_FMT, real, hidden, contain_hit.other);
 else if (holds)
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_HOLDS_FMT, key, real, hidden, contain_hit.other);
}

/** contain_reach_push - Keep one other path of a hidden place, once.  Return: 0, or -1 out of memory. */
static int contain_reach_push(WpeContainView *v, const char *other, const char *first, const char *place, int by_text)
{
 WpeContainReach *grown;
 WpeContainReach e;
 size_t i;

 for (i = 0; i < v->others_n; i++)
  if (strcmp(v->others[i].other, other) == 0)
   return 0;
 if (v->others_n == v->others_cap) {
  grown = realloc(v->others, (v->others_cap ? v->others_cap * 2 : CONTAIN_LIST_FIRST_ROOM) * sizeof *grown);
  if (!grown)
   return -1;
  v->others = grown;
  v->others_cap = v->others_cap ? v->others_cap * 2 : CONTAIN_LIST_FIRST_ROOM;
 }
 e.other = strdup(other);
 e.first = strdup(first);
 e.place = strdup(place);
 e.by_text = by_text;
 if (!e.other || !e.first || !e.place) {
  free(e.other);
  free(e.first);
  free(e.place);
  return -1;
 }
 v->others[v->others_n++] = e;
 return 0;
}

/** contain_reach_free - Free the other paths of a view. */
static void contain_reach_free(WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->others_n; i++) {
  free(v->others[i].other);
  free(v->others[i].first);
  free(v->others[i].place);
 }
 free(v->others);
 v->others = NULL;
 v->others_n = v->others_cap = 0;
}

/**
 * contain_parent_of - The folder that holds @path.  Return: 0, or -1 for a path at "/" (nothing above it to cover).
 */
static int contain_parent_of(const char *path, char *out, size_t n)
{
 char *slash;

 contain_path_set(out, n, path);
 slash = strrchr(out, '/');
 if (!slash || slash == out)
  return -1;
 *slash = '\0';
 return 0;
}

/**
 * contain_cover_refuse - Refuse the start: a second path whose source was replaced cannot be hidden alone.
 * @v: the view; @e: the other path; @parent: the folder a cover would have to hide ("/" at the top).
 *
 * What the user gets: the workspace or a listed folder beside such a mount is never hidden by surprise
 * (the command would start without it and fail with no word); the pane names the mount to remove.
 */
static void contain_cover_refuse(WpeContainView *v, const WpeContainReach *e, const char *parent)
{
 if (v->refused_why)
  return;
 contain_host_refuse(v, e->other, CONTAIN_WHY_PLACE_UNCOVERED, CONTAIN_KEY_VIEW);
 WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_UNCOVERED_FMT, e->other, e->first, parent);
}

/**
 * contain_cover_add - Hide @e->other, a second path of a hidden place, as a mask hides a credential place.
 * @v: the view; @e: the other path (by_text: its source was removed since).
 * Return: 0, or -1 out of memory.  A path that is not there is skipped.
 *
 * The kernel refuses to mount over a mount whose file or folder was unlinked (ENOENT), so a path whose
 * source was removed is hidden by an empty folder over the one that holds it.  When that folder is "/"
 * or holds a place the view shows (the workspace, a listed folder), hiding it would hide that place too:
 * the start is refused instead (contain_cover_refuse).
 */
static int contain_cover_add(WpeContainView *v, const WpeContainReach *e)
{
 char parent[WPE_PATH_SIZE];
 struct stat st;

 if (lstat(e->other, &st) != 0 || contain_under_any(&v->mask_dirs, e->other))
  return 0;
 if (!e->by_text && S_ISDIR(st.st_mode))
  return wpe_contain_list_add(&v->mask_dirs, e->other);
 if (!e->by_text)
  return wpe_contain_list_add(&v->mask_files, e->other);
 if (contain_parent_of(e->other, parent, sizeof parent) != 0) {
  contain_cover_refuse(v, e, "/");
  return 0;
 }
 if (contain_bound_holds(v, parent)) {
  contain_cover_refuse(v, e, parent);
  return 0;
 }
 return wpe_contain_list_add(&v->mask_dirs, parent);
}

/**
 * contain_cover_reach - Cover every other path the view would show.
 * @v: the view, every place laid.  Return: 0, or -1 out of memory.
 *
 * What the user gets: the home is empty at every path where the same folder is mounted, not only at the
 * one the editor knows it by; a path the view does not show anyway (inside an emptied folder, outside the
 * system folders) needs nothing.
 */
static int contain_cover_reach(WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->others_n; i++)
  if (!contain_view_hides(v, v->others[i].other) && !contain_masked(v, v->others[i].other) &&
      contain_cover_add(v, &v->others[i]))
   return -1;
 return 0;
}

/* One line of the mount table: the fields the owner reads (the options, the optional fields and what
   follows the separator are skipped at any length). */
typedef struct {
 int id;
 char *fs;       /* field 3: major:minor of the file system, compared with field 3 only */
 char *root;     /* field 4: the folder of that file system the mount shows */
 char *point;    /* field 5: where */
} ContainMount;

typedef struct {
 ContainMount *v;
 size_t n, cap;
} ContainMounts;

#define CONTAIN_MOUNT_SEPARATOR " - "
#define CONTAIN_MOUNT_FIELDS    6               /* id, parent, device, root, mount point, options */
#define CONTAIN_MOUNT_ESCAPE_LEN 4              /* \040 */
#define CONTAIN_DELETED_SUFFIX  "//deleted"
#define CONTAIN_MOUNT_ID_KEY    "mnt_id:"

static unsigned contain_mount_reads;            /* times a view read the table (a test counts them) */
static const char *contain_mounts_text;         /* the test seam: the table's text, in place of the system's */
static const char *contain_mounts_file;         /* the test seam: another file read as the table, or NULL */

/** contain_mounts_free - Free a table read by contain_mounts_read. */
static void contain_mounts_free(ContainMounts *t)
{
 size_t i;

 for (i = 0; i < t->n; i++) {
  free(t->v[i].fs);
  free(t->v[i].root);
  free(t->v[i].point);
 }
 free(t->v);
 t->v = NULL;
 t->n = t->cap = 0;
}

/** contain_mount_unescape - Decode the octal escapes (\040 \011 \012 \134) of a mount table field, in place. */
static void contain_mount_unescape(char *s)
{
 char *out = s;

 while (*s) {
  if (s[0] == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] >= '0' && s[2] <= '7' && s[3] >= '0' && s[3] <= '7') {
   *out++ = (char)(((s[1] - '0') << 6) | ((s[2] - '0') << 3) | (s[3] - '0'));
   s += CONTAIN_MOUNT_ESCAPE_LEN;
  } else
   *out++ = *s++;
 }
 *out = '\0';
}

/** contain_mount_field - The next space separated field of @cursor, ended in place.  NULL when there is none. */
static char *contain_mount_field(char **cursor)
{
 char *start = *cursor;
 char *end;

 if (!start || !*start)
  return NULL;
 end = strchr(start, ' ');
 if (end) {
  *end = '\0';
  *cursor = end + 1;
 } else
  *cursor = NULL;
 return start;
}

/**
 * contain_mount_parse - Read one line of the mount table into @m.
 * @line: the line without its newline (changed); @m: receives the fields.
 * Return: 0, -1 for a line without five fields and a separator, or -2 out of memory.
 */
static int contain_mount_parse(char *line, ContainMount *m)
{
 char *cursor = line, *field[CONTAIN_MOUNT_FIELDS];
 char *end;
 long id;
 int k;

 for (k = 0; k < CONTAIN_MOUNT_FIELDS; k++) {
  field[k] = contain_mount_field(&cursor);
  if (!field[k])
   return -1;
 }
 if (!cursor || (strncmp(cursor, "- ", 2) != 0 && !strstr(cursor, CONTAIN_MOUNT_SEPARATOR)))
  return -1;
 id = strtol(field[0], &end, 10);
 if (*end || id < 0)
  return -1;
 contain_mount_unescape(field[3]);
 contain_mount_unescape(field[4]);
 if (strlen(field[3]) >= WPE_PATH_SIZE || strlen(field[4]) >= WPE_PATH_SIZE || field[4][0] != '/')
  return -1;                 /* a root such as net:[4026532875] (a namespace file) is no folder and matches nothing */
 m->id = (int)id;
 m->fs = strdup(field[2]);
 m->root = strdup(field[3]);
 m->point = strdup(field[4]);
 if (!m->fs || !m->root || !m->point) {
  free(m->fs);
  free(m->root);
  free(m->point);
  return -2;
 }
 return 0;
}

/** contain_mounts_push - Keep a parsed line.  Return: 0, or -2 out of memory. */
static int contain_mounts_push(ContainMounts *t, const ContainMount *m)
{
 ContainMount *grown;

 if (t->n == t->cap) {
  grown = realloc(t->v, (t->cap ? t->cap * 2 : CONTAIN_LIST_FIRST_ROOM) * sizeof *grown);
  if (!grown)
   return -2;
  t->v = grown;
  t->cap = t->cap ? t->cap * 2 : CONTAIN_LIST_FIRST_ROOM;
 }
 t->v[t->n++] = *m;
 return 0;
}

/**
 * contain_mounts_line - The next line of the table, from a stream or from a text the tests give.
 * @fp: the stream, or NULL to read @text; @text: where the next line starts (moved past it);
 * @line, @cap: the buffer, as getline takes it (a text's buffer holds the whole text already).
 * Return: the line's length with its newline, or -1 at the end or on a read error.
 */
static ssize_t contain_mounts_line(FILE *fp, const char **text, char **line, size_t *cap)
{
 const char *end;
 size_t len;

 if (fp)
  return getline(line, cap, fp);
 if (!*text || !**text)
  return -1;
 end = strchr(*text, '\n');
 len = end ? (size_t)(end - *text) + 1 : strlen(*text);
 memcpy(*line, *text, len);
 (*line)[len] = '\0';
 *text += len;
 return (ssize_t)len;
}

/**
 * contain_mounts_read - Read the system's mount table, the only reader of it.
 * @text: its text, for the tests, or NULL; @stream: a stream of its text, for the tests, or NULL for
 * the system's own; @t: receives the lines; @why, @n: receive the words when it cannot be read.
 * Return: 0, -1 when it cannot be read or understood, or -2 out of memory.
 *
 * What the user gets: a start never goes on from a table the editor did not understand; there is no
 * bound on the table, a line is read at any length (a container's overlay line carries kilobytes).
 */
static int contain_mounts_read(const char *text, FILE *stream, ContainMounts *t, char *why, size_t n)
{
 FILE *fp = stream;
 char *line = NULL;
 size_t cap = 0, number = 0;
 ssize_t got;
 ContainMount m;
 int rc = 0;

 memset(t, 0, sizeof *t);
 contain_mount_reads++;
 if (!text && !stream)
  text = contain_mounts_text;
 if (text) {
  cap = strlen(text) + 1;
  line = malloc(cap);
  if (!line)
   return -2;
 } else if (!fp && contain_mounts_file)
  fp = fopen(contain_mounts_file, "re");
 else if (!fp)
  fp = fopen("/proc/self/mountinfo", "re");
 if (!text && !fp) {               /* no /proc: nothing tells where else a hidden place is mounted */
  wpe_fmt_shown(why, n, "the table of mounts: %s", strerror(errno));
  return -1;
 }
 while (rc == 0 && (got = contain_mounts_line(text ? NULL : fp, &text, &line, &cap)) >= 0) {
  number++;
  if (got > 0 && line[got - 1] == '\n')
   line[got - 1] = '\0';
  rc = contain_mount_parse(line, &m);
  if (rc == 0)
   rc = contain_mounts_push(t, &m);
  if (rc == -1)
   wpe_fmt_shown(why, n, "line %lu of the table is not a mount", (unsigned long)number);
 }
 if (rc == 0 && fp && ferror(fp)) {
  wpe_fmt_shown(why, n, "the table of mounts: %s", strerror(errno ? errno : EIO));
  rc = -1;
 }
 free(line);
 if (fp && !stream)
  fclose(fp);
 if (rc)
  contain_mounts_free(t);
 return rc;
}

#ifdef O_PATH
/** contain_mount_id_line - The number of the "mnt_id:" line of an open file's description.  Return: 0, or -1 when there is none. */
static int contain_mount_id_line(FILE *fp, int *id)
{
 char line[256];

 while (fgets(line, sizeof line, fp))
  if (strncmp(line, CONTAIN_MOUNT_ID_KEY, strlen(CONTAIN_MOUNT_ID_KEY)) == 0) {
   *id = atoi(line + strlen(CONTAIN_MOUNT_ID_KEY));
   return 0;
  }
 return -1;
}
#endif

/**
 * contain_mount_id_of - The ID of the mount that serves @path, as field 1 of the table gives it.
 * @path: a path (a link at its end is not followed); @id: receives it.  Return: 0, or -1 with errno.
 *
 * The only reader of the number besides the table: the mnt_id line of /proc/self/fdinfo for an
 * O_PATH descriptor of the path (Linux 3.15).  Not a rule by longest prefix, which picks a shadowed
 * mount when a later one covers a shorter prefix.  (statx has the number from Linux 5.8, but the
 * project reads statx in we_seen.c only.)
 */
static int contain_mount_id_of(const char *path, int *id)
{
#ifdef O_PATH
 char name[WPE_PATH_SIZE];
 FILE *fp = NULL;
 int fd, rc;

 fd = open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC);
 if (fd < 0)
  return -1;
 if (WPE_FMT_WHOLE(name, "/proc/self/fdinfo/%d", fd) == WPE_FMT_OK)
  fp = fopen(name, "re");
 rc = fp ? contain_mount_id_line(fp, id) : -1;
 if (fp)
  fclose(fp);
 close(fd);
 if (rc)
  errno = EIO;
 return rc;
#else
 (void)path;
 (void)id;
 errno = ENOSYS;
 return -1;
#endif
}

/** contain_reach_say - Remember why the table could not be used, once. */
static void contain_reach_say(WpeContainView *v, const char *what, const char *place)
{
 if (!v->reach_failed[0])
  WPE_FMT_SHOWN(v->reach_failed, "%s %s", what, place);
}

/** contain_mount_find - The line of the table with mount ID @id, or NULL. */
static const ContainMount *contain_mount_find(const ContainMounts *t, int id)
{
 size_t i;

 for (i = 0; i < t->n; i++)
  if (t->v[i].id == id)
   return &t->v[i];
 return NULL;
}

/**
 * contain_reach_classify - Is a mount another path of the place, and which?
 * @m: a mount of the place's file system; @f: the place's path inside that file system; @place: the place.
 * @other, @first, @n: receive the other path and the path the place is known by; @by_text: 1 when the
 * mount's source was removed since.  Return: 1 for a candidate, 0 for none, -1 when it does not fit.
 *
 * Arithmetic only: the root is subtracted, the mount point added.  A root at or above the place gives
 * its path under the mount point; a root inside the place gives the mount point itself, a part of the
 * place; a root removed since ("//deleted") at or inside the place is covered by its text.
 */
static int contain_reach_classify(const ContainMount *m, const char *f, const char *place,
                                  char *other, char *first, size_t n, int *by_text)
{
 char bare[WPE_PATH_SIZE];
 const char *tail;
 size_t len = strlen(m->root), mark = strlen(CONTAIN_DELETED_SUFFIX);

 *by_text = 0;
 if (len >= mark && strcmp(m->root + len - mark, CONTAIN_DELETED_SUFFIX) == 0) {
  memcpy(bare, m->root, len - mark);
  bare[len - mark] = '\0';
  if (!bare[0])
   contain_path_set(bare, sizeof bare, "/");
  if (!contain_tail_of(f, bare))
   return 0;
  *by_text = 1;
  contain_path_set(first, n, place);
  return wpe_path_copy(other, n, m->point) == 0 ? 1 : -1;
 }
 tail = contain_tail_of(m->root, f);
 if (tail) {
  contain_path_set(first, n, place);
  return contain_path_cat(other, n, m->point, tail) == 0 ? 1 : -1;
 }
 tail = contain_tail_of(f, m->root);
 if (tail) {
  if (contain_path_cat(first, n, place, tail) != 0)
   return -1;
  return wpe_path_copy(other, n, m->point) == 0 ? 1 : -1;
 }
 return 0;
}

/** contain_reach_confirm - Does the mount @id serve the path @other?  Return: 1 yes, 0 no (or not for this user), -1 unknown. */
static int contain_reach_confirm(int id, const char *other)
{
 int got;

 if (contain_mount_id_of(other, &got) == 0)
  return got == id;
 if (errno == ENOENT || errno == ENOTDIR || errno == EACCES || errno == EPERM)
  return 0;
 return -1;
}

/* How contain_reach_scan reads the table. */
#define CONTAIN_REACH_CONFIRM   1       /* ask the system whether each candidate is served by its mount */
#define CONTAIN_REACH_PART      2       /* the place is a mount inside the home: system folders are not other paths of it */

/* The folders the kernel serves, which a program kept in the home may bind again (a chroot). */
static const char *const contain_kernel_folders[] = { "/proc", "/sys", "/dev", NULL };

/**
 * contain_reach_same_path - Is the candidate @other the very path @first it would stand for?
 *
 * What the user gets: a subvolume or a folder mounted at its own place in the home (a btrfs subvolume
 * for ~/Downloads, a bind of a folder onto itself) is the same folder at the same path, not a second
 * path, so a workspace there is not refused with a line that names the folder it is in.
 */
static int contain_reach_same_path(const char *other, const char *first)
{
 return strcmp(other, first) == 0;
}

/** contain_reach_above - Does @path lie strictly above @folder (hold it without being it)? */
static int contain_reach_above(const char *path, const char *folder)
{
 return contain_inside(folder, path) && strcmp(folder, path) != 0;
}

/**
 * contain_reach_holds_system - Does @path hold a folder of the system, or the home?
 * @v: the view, its home set; @path: a candidate other path.  Return: 1 for /, a folder above a system
 * folder (/nix) or a folder above the home (/home), else 0.  A system folder itself (/opt) holds
 * nothing here: contain_reach_system drops it as a candidate, and a disk that holds it is not the system.
 * Text only.
 */
static int contain_reach_holds_system(const WpeContainView *v, const char *path)
{
 size_t i;

 if (contain_reach_above(path, v->home))
  return 1;
 for (i = 0; contain_system_folders[i]; i++)
  if (contain_reach_above(path, contain_system_folders[i]))
   return 1;
 for (i = 0; contain_kernel_folders[i]; i++)
  if (contain_reach_above(path, contain_kernel_folders[i]))
   return 1;
 return 0;
}

/**
 * contain_reach_system - Is @path a folder of the system rather than another path of a folder of the home?
 * @v: the view, its home set; @path: a candidate other path.  Return: 1 when it lies at or inside a system
 * folder (/usr, /etc, the store) or one the kernel serves (/proc, /sys, /dev), or holds one of them or
 * the home (/, /home), else 0.
 *
 * What the user gets: a chroot kept in the home, which binds the system's /usr, /proc and /dev, or / and
 * everything under it, does not hide the system's own folders, nor refuse every start because every
 * folder lies under /.  Where the other path lies decides, never who owns it: a root-owned data disk also
 * mounted under /media is still hidden there.  Text only.
 */
static int contain_reach_system(const WpeContainView *v, const char *path)
{
 size_t i;

 for (i = 0; contain_system_folders[i]; i++)
  if (contain_inside(path, contain_system_folders[i]))
   return 1;
 for (i = 0; contain_kernel_folders[i]; i++)
  if (contain_inside(path, contain_kernel_folders[i]))
   return 1;
 return contain_reach_holds_system(v, path);
}

/**
 * contain_reach_known - Is @first already another path of @other, found by a hidden place's own scan?
 * @v: the view, the hidden places scanned; @other, @first: a candidate of a part of the home.
 * Return: 1 when the pair is already known the other way round, else 0.
 *
 * What the user gets: a folder of the home bound again inside the home (~/a at ~/b), or /tmp bound into
 * a chroot kept in the home, keeps one first path, the one the hidden place's scan names; the two paths
 * never refuse each other, which would leave the user no folder to open.
 */
static int contain_reach_known(const WpeContainView *v, const char *other, const char *first)
{
 char known[WPE_PATH_SIZE];
 const char *tail;
 size_t i;

 for (i = 0; i < v->others_n; i++) {
  tail = contain_tail_of(v->others[i].other, first);
  if (tail && contain_path_cat(known, sizeof known, v->others[i].first, tail) == 0 && strcmp(known, other) == 0)
   return 1;
 }
 return 0;
}

/**
 * contain_reach_scan - Find the other paths of one hidden place in a table already read.
 * @v: the view, which keeps them; @t: the table; @place: the hidden place; @id: the ID of the mount that
 * serves it; @how: CONTAIN_REACH_CONFIRM asks the system whether each candidate is served by its mount
 * (the tests of the arithmetic do not), CONTAIN_REACH_PART drops a candidate that is a system folder
 * (contain_reach_system) or already known the other way round (contain_reach_known).
 * Return: 0, or -1 out of memory; a table that does not fit sets reach_failed.
 */
static int contain_reach_scan(WpeContainView *v, const ContainMounts *t, const char *place, int id, int how)
{
 const ContainMount *own = contain_mount_find(t, id);
 char f[WPE_PATH_SIZE], other[WPE_PATH_SIZE], first[WPE_PATH_SIZE];
 const char *tail;
 size_t i;
 int got, by_text, kept;

 if (!own || !(tail = contain_tail_of(own->point, place)) || contain_path_cat(f, sizeof f, own->root, tail) != 0) {
  contain_reach_say(v, "the mount of", place);
  return 0;
 }
 for (i = 0; i < t->n; i++) {
  if (t->v[i].id == id || strcmp(t->v[i].fs, own->fs) != 0)
   continue;
  got = contain_reach_classify(&t->v[i], f, place, other, first, sizeof other, &by_text);
  if (got < 0)
   contain_reach_say(v, "a path too long for", place);
  if (got <= 0 || contain_reach_same_path(other, first))
   continue;
  if ((how & CONTAIN_REACH_PART) && (contain_reach_system(v, other) || contain_reach_known(v, other, first)))
   continue;
  kept = (how & CONTAIN_REACH_CONFIRM) ? contain_reach_confirm(t->v[i].id, other) : 1;
  if (kept < 0)
   contain_reach_say(v, "the system did not say what serves", other);
  if (kept > 0 && contain_reach_push(v, other, first, place, by_text))
   return -1;
 }
 return 0;
}

/** contain_hidden_place_add - Hide @path (when it is there) at every path that reaches it.  Return: 0, or -1 out of memory. */
static int contain_hidden_place_add(WpeContainView *v, const char *path)
{
 char real[WPE_PATH_SIZE];

 if (!path[0] || !realpath(path, real))
  return 0;
 return wpe_contain_list_add(&v->hidden, real);
}

/**
 * contain_hidden_places - The places a view hides, whatever is listed.
 * @v: the view, its home set.  Return: 0, or -1 out of memory.
 *
 * The home (the view's, and the password file's when it differs), the folders the sandbox keeps empty,
 * the runtime folders, and every credential place of the mask probe list that lies outside the home.  An
 * engine's host view has no home and so none of the first.
 */
static int contain_hidden_places(WpeContainView *v)
{
 char pw[WPE_PATH_SIZE], dir[WPE_PATH_SIZE];
 size_t i;
 int k;

 if (v->home[0] && contain_hidden_place_add(v, v->home))
  return -1;
 if (v->home[0] && wpe_user_database_home(pw, sizeof pw) == 0 && contain_hidden_place_add(v, pw))
  return -1;
 for (i = 0; contain_host_private[i]; i++)
  if (contain_hidden_place_add(v, contain_host_private[i]))
   return -1;
 for (k = 0; k < CONTAIN_RUNTIME_KINDS; k++)
  if (contain_runtime_folder(k, dir, sizeof dir) && wpe_contain_list_add(&v->hidden, dir))
   return -1;
 if (!v->mask_probe_made)
  contain_mask_probe_make(v, v->home);
 for (i = 0; i < v->mask_probe.n; i++)
  if (!v->home[0] || !contain_inside(v->mask_probe.v[i], v->home))
   if (wpe_contain_list_add(&v->hidden, v->mask_probe.v[i]))
    return -1;
 return 0;
}

/** contain_reach_of - Find the other paths of the hidden place @place.  Return: 0, or -1 out of memory. */
static int contain_reach_of(WpeContainView *v, const ContainMounts *t, const char *place)
{
 int id;

 if (contain_mount_id_of(place, &id) != 0) {
  contain_reach_say(v, "no mount ID for", place);
  return 0;
 }
 return contain_reach_scan(v, t, place, id, CONTAIN_REACH_CONFIRM);
}

/** contain_reach_is_part - Is the mount @m a part of the home: inside it, not the home itself, its source still there? */
static int contain_reach_is_part(const WpeContainView *v, const ContainMount *m)
{
 size_t len = strlen(m->root), mark = strlen(CONTAIN_DELETED_SUFFIX);

 if (strcmp(m->point, v->home) == 0 || !contain_inside(m->point, v->home))
  return 0;
 return !(len >= mark && strcmp(m->root + len - mark, CONTAIN_DELETED_SUFFIX) == 0);
}

/**
 * contain_reach_shows_system - Does the part @m of the home show the system or the home again?
 * @v: the view; @t: the table; @m: a part.  Return: 1 when another mount of its file system puts it at
 * a path that holds a system folder or the home (/ bound into a chroot kept in the home), else 0.
 */
static int contain_reach_shows_system(const WpeContainView *v, const ContainMounts *t, const ContainMount *m)
{
 char other[WPE_PATH_SIZE], first[WPE_PATH_SIZE];
 size_t i;
 int by_text;

 for (i = 0; i < t->n; i++) {
  if (t->v[i].id == m->id || strcmp(t->v[i].fs, m->fs) != 0)
   continue;
  if (contain_reach_classify(&t->v[i], m->root, m->point, other, first, sizeof other, &by_text) > 0 &&
      contain_reach_holds_system(v, other))
   return 1;
 }
 return 0;
}

/**
 * contain_reach_in_system_view - Does @point lie at or inside a part of the home that shows the system?
 * @t: the table; @shows: per line, 1 for such a part; @point: a mount point.
 *
 * What the user gets: every mount the system has (/boot/efi, a disk under /mnt) appears again under a
 * chroot of / kept in the home; those copies are the system's mounts seen from the home, not folders of
 * the home, so the system's own paths are not hidden for them.
 */
static int contain_reach_in_system_view(const ContainMounts *t, const unsigned char *shows, const char *point)
{
 size_t i;

 for (i = 0; i < t->n; i++)
  if (shows[i] && contain_inside(point, t->v[i].point))
   return 1;
 return 0;
}

/**
 * contain_reach_parts - Find the other paths of every mount that lies inside the home.
 * @v: the view, its home set; @t: the table; @how: as contain_reach_scan.  Return: 0, or -1 out of memory.
 *
 * A mount inside the home is a part of the home that lives on another file system (a folder bound from an
 * impermanence volume, a credential folder on its own volume, a data disk at ~/data).  The first path is
 * the mount point, and the same folder is read at every other mount of that file system.  A mount whose
 * source was removed since has nothing to compare with and is left to the home's own scan.  A mount that
 * shows the system or the home again (/ or /home bound into a chroot kept in the home), and every mount
 * under it, is the system seen from the home and gives no other paths (contain_reach_in_system_view).
 */
static int contain_reach_parts(WpeContainView *v, const ContainMounts *t, int how)
{
 unsigned char *shows;
 size_t i;
 int rc = 0;

 if (!v->home[0] || !t->n)
  return 0;
 shows = calloc(t->n, 1);
 if (!shows)
  return -1;
 for (i = 0; i < t->n; i++)
  shows[i] = contain_reach_is_part(v, &t->v[i]) && contain_reach_shows_system(v, t, &t->v[i]);
 for (i = 0; i < t->n && rc == 0; i++)
  if (contain_reach_is_part(v, &t->v[i]) && !contain_reach_in_system_view(t, shows, t->v[i].point))
   rc = contain_reach_scan(v, t, t->v[i].point, t->v[i].id, how | CONTAIN_REACH_PART);
 free(shows);
 return rc;
}

/** contain_reach_refuse - Refuse the start because the mount table could not be used (S4). */
static void contain_reach_refuse(WpeContainView *v)
{
 if (v->refused_why)
  return;
 v->refused_why = CONTAIN_WHY_REACH_UNREAD;
 v->refused_key = CONTAIN_KEY_VIEW;
 v->refused_place[0] = '\0';
 WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_UNREAD_FMT, v->reach_failed);
}

/**
 * contain_hidden_make - List, once for the view, every other path of every place the view hides.
 * @v: the view, its home set.  Return: 0, or -1 out of memory.
 *
 * Called by the one function that sets a view's homes, so every view has the list before its first
 * place is asked.  A table that is not there (no /proc), cannot be read or cannot be understood refuses
 * the start: nothing else tells where else a hidden place is mounted.
 */
static int contain_hidden_make(WpeContainView *v)
{
 ContainMounts table;
 char why[sizeof v->reach_failed];
 size_t i;
 int rc;

 if (v->hidden_made)
  return 0;
 v->hidden_made = 1;
 if (contain_hidden_places(v))
  return -1;
 if (!v->hidden.n)
  return 0;
 rc = contain_mounts_read(NULL, NULL, &table, why, sizeof why);
 if (rc == -2)
  return -1;
 if (rc == -1) {
  WPE_FMT_SHOWN(v->reach_failed, "%s", why);
  contain_reach_refuse(v);
  return 0;
 }
 for (i = 0; i < v->hidden.n && table.n && rc == 0; i++)
  rc = contain_reach_of(v, &table, v->hidden.v[i]);
 if (rc == 0 && table.n)
  rc = contain_reach_parts(v, &table, CONTAIN_REACH_CONFIRM);
 contain_mounts_free(&table);
 if (v->reach_failed[0])
  contain_reach_refuse(v);
 return rc;
}

/**
 * contain_view_home - Set the view's home (as the process names it, then at its real place) and list
 * what hides it.  @v: the view.  Return: 0, or -1 out of memory.
 */
static int contain_view_home(WpeContainView *v)
{
 if (wpe_user_home(v->home, sizeof v->home) != 0 || contain_components(v->home) < 1)
  v->home[0] = '\0';
 contain_home_resolve(v);
 return contain_hidden_make(v);
}

/**
 * contain_wide_why - Is a real path "/" or a folder above the home?  The one definition of "too wide".
 * @home: the user's home at its real path, or "" when none is known; @real: a real path.
 * Return: NULL, or the words.  The home itself is not too wide: it is shown with its credential
 * places masked.
 */
static const char *contain_wide_why(const char *home, const char *real)
{
 if (contain_components(real) < 1)
  return CONTAIN_WHY_PLACE_ROOT;
 if (home[0] && strcmp(real, home) != 0 && contain_inside(home, real))
  return CONTAIN_WHY_PLACE_HOMES;
 return NULL;
}

/**
 * contain_name_why_place - The first reason: "/", or a folder that holds the home and other homes.
 * @v: the view; @real: a real path.
 * Return: NULL, or the words.  The home itself is a folder the user may list to read: it is shown
 * read-only with every credential place masked (contain_masks_make), whatever the workspace.  "/" and
 * the folder above the home hold more than the masks cover, so they are never shown.
 */
static const char *contain_name_why_place(const WpeContainView *v, const char *real)
{
 const char *why = contain_wide_why(v->wide_home[0] ? v->wide_home : v->home, real);   /* a view laid by hand has the home only */

 if (why)
  return why;
 return contain_hidden_why(v, real);
}

/**
 * contain_root_why_wide - Is this workspace too wide for the sandbox to protect?
 * @home: the user's home at its real path, or "" when none is known; @path: the workspace folder.
 * Return: NULL when it can be shown writable, else the words that say why not: it is "/" or it
 * holds the home.  The folder is judged at its real path, so a link to "/" is "/".
 *
 * What the user gets: a project folder is protected (the home itself too, with its credential
 * places masked); a folder that is the whole file system or lies above the home is not: showing it
 * writable would show everything the sandbox keeps out of reach, so the run does not start and the
 * user is asked for a project folder.
 */
static const char *contain_root_why_wide(const char *home, const char *path)
{
 char real[WPE_PATH_SIZE];

 if (contain_real(path, real, sizeof real) < 0)
  return NULL;                      /* a folder that does not fit is refused by its own sentence */
 return contain_wide_why(home, real);
}

/** contain_home_real - The user's home at its real path, "" when it has none or is "/". */
static void contain_home_real(char *out, size_t n)
{
 char home[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 out[0] = '\0';
 if (wpe_user_home(home, sizeof home) != 0 || contain_components(home) < 1)
  return;
 if (realpath(home, real))
  contain_path_set(out, n, real);
 else
  contain_path_set(out, n, home);
}

/**
 * contain_roots_gate - Refuse the start when a workspace is too wide to protect.
 * @v: the view, its roots made.
 *
 * The one place the workspace folders go through the place gate, whatever the view (the assistant's
 * tools, the engines and the user's own hosted command): the first root that is "/" or a folder
 * above the home is remembered as the refusal, with the words of contain_root_why_wide.  The home
 * itself passes, with its credential places masked.
 */
static void contain_roots_gate(WpeContainView *v)
{
 char real[WPE_PATH_SIZE];
 const char *why;
 size_t k;

 for (k = 0; k < v->roots.n; k++) {
  if (contain_real(v->roots.v[k], real, sizeof real) < 0)
   continue;                        /* a folder that does not fit is refused by its own sentence */
  why = contain_name_why_place(v, real);
  if (why) {
   contain_host_refuse(v, v->roots.v[k], why, CONTAIN_KEY_WORKSPACE);
   return;
  }
 }
}

/** contain_home_opens - Does what is open of a held home include the place @path? */
static int contain_home_opens(const WpeHomeHold *h, const char *path)
{
 size_t i;

 for (i = 1; i < h->held.n; i++)             /* the first is the top itself */
  if (contain_inside(path, h->held.v[i]))
   return 0;
 return contain_under_any(&h->writable, path);
}

/**
 * contain_home_close - Take back every writable place below a held home that is not open.
 * @v: the view; @h: what is held and what is open.
 *
 * Whoever added it: the folders on the way down to a git repository are writable places of their own in a project,
 * and would open ~/.config for a repository in ~/.config/nvim.  The editor's own state folder stays, it is not the
 * user's.
 */
static void contain_home_close(WpeContainView *v, const WpeHomeHold *h)
{
 size_t i, kept = 0;

 for (i = 0; i < v->rw.n; i++) {
  char *place = v->rw.v[i];

  if (!contain_inside(place, h->held.v[0]) || contain_home_opens(h, place) ||
      (contain_state[0] && contain_inside(place, contain_state)))
   v->rw.v[kept++] = place;
  else
   free(place);
 }
 v->rw.n = kept;
}

/**
 * contain_home_hold - Hold what runs by itself when the workspace is the user's home.
 * @v: the view, its roots and places made; @p: the profile.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a command that works in his home changes his documents and projects, and nothing his next
 * shell, login or desktop starts, there already or not (we_homehold.c says which).  The top of such a workspace is
 * read-only and its ordinary entries are writable places of their own.  A view that shows the workspace read-only
 * already stays as it is, and so does the user's own formatter (the hook's view).
 */
static int contain_home_hold(WpeContainView *v, const WpeContainProfile *p)
{
 WpeHomeHold h;
 size_t i, k;
 int rc = 0;

 if (p->view == WPE_CONTAIN_VIEW_HOOK)
  return 0;
 for (i = 0; i < v->roots.n && rc == 0; i++) {
  if (contain_chain_has(&v->ro, v->roots.v[i]))
   continue;
  if (wpe_home_hold_make(v->roots.v[i], &h) != 0)
   return -1;
  if (h.held.n)
   contain_home_close(v, &h);
  for (k = 0; k < h.held.n && rc == 0; k++)
   rc = wpe_contain_list_add(&v->ro, h.held.v[k]);
  for (k = 0; k < h.writable.n && rc == 0; k++)
   if (!contain_chain_has(&v->ro, h.writable.v[k]))
    rc = wpe_contain_list_add(&v->rw, h.writable.v[k]);
  wpe_home_hold_free(&h);
 }
 return rc;
}

/** wpe_contain_test_root_why_wide - contain_root_why_wide for the unit tests: 1 when the workspace is refused. */
int wpe_contain_test_root_why_wide(const char *home, const char *path)
{
 return contain_root_why_wide(home, path) != NULL;
}

/**
 * contain_name_why_not - The gate of every folder the owner mounts.
 * @v: the view; @real: the folder's real path; @how: how the name reached the owner.
 * Return: NULL when it may be shown, else the words that say why not.
 *
 * What the user gets: a folder listed or named is never one that shows what the empty home or the
 * masks hide: not "/", the home or a folder above it, a credential place or one inside it, the runtime
 * folder, a folder that is or holds an emptied one.  A PATH entry in the home also passes the place
 * gate; a word of the command line in the home must be listed.  A toolchain home stops at the first
 * four reasons: it is a folder the editor chose, and may hold a credentials file that is masked.
 */
static const char *contain_name_why_not(WpeContainView *v, const char *real, WpeContainNameHow how)
{
 const char *why = contain_name_why_place(v, real);
 int in_home = v->home[0] && contain_inside(real, v->home);

 if (why)
  return why;
 if (contain_credential_inside(v, real))
  return CONTAIN_WHY_PLACE_CREDENTIAL;
 if (contain_runtime_touches(real))
  return CONTAIN_WHY_PLACE_RUNTIME;
 if (contain_name_holds_emptied(real))
  return CONTAIN_WHY_PLACE_PRIVATE;
 if (how == WPE_CONTAIN_NAME_PATH && in_home && !contain_place_gate(v, real, 1))
  return CONTAIN_WHY_PLACE_GATE;
 if (how == WPE_CONTAIN_NAME_WORD && in_home)
  return CONTAIN_WHY_PLACE_UNLISTED;
 return NULL;
}

/** contain_name_is_listed - Did the user list the folder (AIHostRead or AIHostWrite)? */
static int contain_name_is_listed(WpeContainNameHow how)
{
 return how == WPE_CONTAIN_NAME_LISTED_RO || how == WPE_CONTAIN_NAME_LISTED_RW;
}

/** contain_name_trace - Say in the trace that a name was not kept, and why. */
static void contain_name_trace(const char *raw, const char *why)
{
 char line[sizeof CONTAIN_TRACE_NAME_DROPPED + WPE_PATH_SIZE + 160];

 if (WPE_FMT_SHOWN(line, "%s%s %s", CONTAIN_TRACE_NAME_DROPPED, raw, why) == WPE_FMT_OK)
  wpe_child_trace_note(line);
}

/**
 * contain_name_refuse - What a refused name does: a listed folder refuses the start with its words;
 * any other name is not shown and is counted and traced.
 */
static void contain_name_refuse(WpeContainView *v, const char *raw, const char *real, WpeContainNameHow how,
                                const char *why, const char *key)
{
 if (contain_name_is_listed(how)) {
  contain_host_refuse(v, real, why, key);
  return;
 }
 v->names_dropped++;
 contain_name_trace(raw, why);
}

/** contain_name_mount - Show @real at its real path: read-write for AIHostWrite, read-only for the rest. */
static int contain_name_mount(WpeContainView *v, const char *real, WpeContainNameHow how)
{
 WpeContainList *list = how == WPE_CONTAIN_NAME_LISTED_RW ? &v->rw : &v->ro;

 return contain_list_add_existing(list, real) ? -1 : 0;
}

/**
 * contain_name_remember - Keep a name the command may use, once, with the real path it leads to.
 * A name that is its own real path needs nothing laid and is not kept.
 */
static int contain_name_remember(WpeContainView *v, const char *raw, const char *real)
{
 size_t i;

 if (strcmp(raw, real) == 0)
  return 0;
 for (i = 0; i < v->names.n; i++)
  if (strcmp(v->names.v[i], raw) == 0)
   return 0;
 if (contain_list_push(&v->names, raw) || contain_list_push(&v->name_reals, real))
  return -1;
 return 0;
}

/**
 * contain_name_gate - Decide and mount one name's folder.
 * Return: 0 when it is mounted, CONTAIN_LAY_REFUSED when the gate said no, -1 out of memory.
 */
static int contain_name_gate(WpeContainView *v, const char *raw, const char *real, WpeContainNameHow how,
                             const char *key)
{
 const char *why = contain_name_why_not(v, real, how);

 if (why) {
  contain_name_refuse(v, raw, real, how, why, key);
  return CONTAIN_LAY_REFUSED;
 }
 if (contain_name_mount(v, real, how))
  return -1;
 if (how == WPE_CONTAIN_NAME_PATH && contain_path_links_add(v, real))
  return -1;
 return 0;
}

/**
 * contain_name_ask - The one door: the command may use the folder @raw.
 * @v: the view; @raw: the name as written; @how: how it reached the owner; @key: the option's name
 * for a refusal (NULL when it was not listed).
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a folder the command names (listed, on its line, on its PATH, the workspace's
 * own name) is found where it was written, and never shows more than its real folder would.  The
 * folder is mounted once, at its real path, when the view hides it and the gate allows it; the name
 * is laid later by contain_names_lay.
 */
static int contain_name_ask(WpeContainView *v, const char *raw, WpeContainNameHow how, const char *key)
{
 char real[WPE_PATH_SIZE];
 int rc;

 if (raw[0] != '/' || !contain_is_folder(raw) || !realpath(raw, real))
  return 0;
 if (how != WPE_CONTAIN_NAME_EDITOR && (contain_name_is_listed(how) || contain_view_hides(v, real))) {
  rc = contain_name_gate(v, raw, real, how, key);
  if (rc)
   return rc < 0 ? -1 : 0;
 }
 return contain_name_remember(v, raw, real);
}

/** One spot a walk wants laid: links (spot, target) and empty folders. */
typedef struct {
 WpeContainList spots, targets, dir_spots;
} ContainLaid;

/** contain_laid_free - Free what a walk collected. */
static void contain_laid_free(ContainLaid *laid)
{
 wpe_contain_list_free(&laid->spots);
 wpe_contain_list_free(&laid->targets);
 wpe_contain_list_free(&laid->dir_spots);
}

/** The state of a walk: what is left of the name, the real folder reached, the links followed. */
typedef struct {
 char rest[WPE_PATH_SIZE];
 size_t pos;
 char at[WPE_PATH_SIZE];
 int hops;
 const char *judged;         /* NULL, or a writable folder whose links the caller judges himself */
} ContainWalk;

/** contain_walk_next - The next component of what is left.  Return: 1 got one, 0 none left, -1 too long. */
static int contain_walk_next(ContainWalk *w, char *comp, size_t n)
{
 const char *p = w->rest + w->pos;
 size_t k;

 p += strspn(p, "/");
 k = strcspn(p, "/");
 if (k == 0) {
  w->pos = strlen(w->rest);
  return 0;
 }
 if (k >= n)
  return -1;
 memcpy(comp, p, k);
 comp[k] = '\0';
 w->pos = (size_t)(p + k - w->rest);
 return 1;
}

/** contain_walk_push - Put a link's own text in front of what is left.  Return: 0, or -1 when it does not fit. */
static int contain_walk_push(ContainWalk *w, const char *text)
{
 char joined[WPE_PATH_SIZE];

 if (WPE_FMT_WHOLE(joined, "%s/%s", text, w->rest + w->pos) != WPE_FMT_OK)
  return -1;
 if (wpe_path_copy(w->rest, sizeof w->rest, joined) != 0)
  return -1;
 w->pos = 0;
 return 0;
}

/** contain_walk_climb - Go to the folder above the one reached. */
static void contain_walk_climb(ContainWalk *w)
{
 char *slash = strrchr(w->at, '/');

 if (slash == w->at)
  w->at[1] = '\0';
 else
  *slash = '\0';
}

/** contain_walk_step_up - Climb one folder.  A folder the view hides is kept as an empty one, so the climb finds it. */
static int contain_walk_step_up(const WpeContainView *v, ContainWalk *w, ContainLaid *laid)
{
 if (contain_view_hides(v, w->at) && wpe_contain_list_add(&laid->dir_spots, w->at))
  return -1;
 contain_walk_climb(w);
 return 0;
}

/** contain_walk_follow_link - A link the view shows: the link on disk serves, so its own text is walked on. */
static int contain_walk_follow_link(ContainWalk *w, const char *spot)
{
 char text[WPE_PATH_SIZE];
 ssize_t k = readlink(spot, text, sizeof text - 1);

 if (k <= 0)
  return 1;
 text[k] = '\0';
 if (text[0] == '/')
  w->at[0] = '/', w->at[1] = '\0';
 return contain_walk_push(w, text) == 0 ? 0 : 1;
}

/** contain_way_writable - Can a command of the view @v write the link at @spot?  Not asked of the folder @judged. */
static int contain_way_writable(const WpeContainView *v, const char *spot, const char *judged)
{
 size_t i;

 if (contain_under_any(&v->roots, spot))
  return 1;
 for (i = 0; i < v->rw.n; i++)
  if (contain_inside(spot, v->rw.v[i]) && !(judged && strcmp(v->rw.v[i], judged) == 0))
   return 1;
 return 0;
}

/** contain_way_step - Go into @comp.  Return: 0, or 1 when it is a link a command can write, or cannot be walked. */
static int contain_way_step(const WpeContainView *v, ContainWalk *w, const char *comp)
{
 char spot[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(spot, sizeof spot, w->at, comp) != 0 || lstat(spot, &st) != 0)
  return 1;
 if (!S_ISLNK(st.st_mode))
  return wpe_path_copy(w->at, sizeof w->at, spot) != 0;
 return ++w->hops > CONTAIN_NAME_HOPS_MAX || contain_way_writable(v, spot, w->judged) ||
        contain_walk_follow_link(w, spot);
}

/**
 * contain_way_is_led - contain_way_is_commands for a caller that judges the links of the folder @judged himself.
 */
static int contain_way_is_led(const WpeContainView *v, const char *name, const char *judged)
{
 ContainWalk w;
 char comp[WPE_PATH_SIZE];
 int got;

 memset(&w, 0, sizeof w);
 if (wpe_path_copy(w.rest, sizeof w.rest, name) != 0)
  return 1;
 w.at[0] = '/';
 w.judged = judged;
 while ((got = contain_walk_next(&w, comp, sizeof comp)) > 0) {
  if (strcmp(comp, "..") == 0)
   contain_walk_climb(&w);
  else if (strcmp(comp, ".") != 0 && contain_way_step(v, &w, comp))
   return 1;
 }
 return got < 0;
}

/**
 * contain_way_is_commands - Is a link on the way @name takes in a folder a command can write?
 * @v: the view, its writable places known; @name: an absolute path.
 * Return: 1 when one is, or when the way cannot be walked.
 *
 * What the user gets: a link the assistant's last command left in the workspace never chooses which other
 * folder the next command is shown, also when his own link leads into the workspace first.
 */
static int contain_way_is_commands(const WpeContainView *v, const char *name)
{
 return contain_way_is_led(v, name, NULL);
}

/** contain_walk_lay_link - A link the view hides: remember a link to its real target, and go on from there. */
static int contain_walk_lay_link(ContainWalk *w, const char *spot, ContainLaid *laid)
{
 char real[WPE_PATH_SIZE];

 if (!realpath(spot, real))
  return 1;
 if (contain_list_push(&laid->spots, spot) || contain_list_push(&laid->targets, real))
  return -1;
 return wpe_path_copy(w->at, sizeof w->at, real) == 0 ? 0 : 1;
}

/**
 * contain_walk_step_in - Go into the component @comp of the folder reached.
 * Return: 0, 1 when the name cannot be walked (nothing there, too many links, too long), -1 out of memory.
 */
static int contain_walk_step_in(const WpeContainView *v, ContainWalk *w, const char *comp, ContainLaid *laid)
{
 char spot[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(spot, sizeof spot, w->at, comp) != 0 || lstat(spot, &st) != 0)
  return 1;
 if (S_ISDIR(st.st_mode))
  return wpe_path_copy(w->at, sizeof w->at, spot) == 0 ? 0 : 1;
 if (!S_ISLNK(st.st_mode) || ++w->hops > CONTAIN_NAME_HOPS_MAX)
  return 1;
 if (contain_view_hides(v, spot))
  return contain_walk_lay_link(w, spot, laid);
 return contain_walk_follow_link(w, spot);
}

/**
 * contain_name_walk - Resolve @raw one component at a time, as the kernel will, and collect what the
 * view must lay for it.
 * @v: the view; @raw: the name as written; @real: where it must end; @laid: receives the spots.
 * Return: 0 when the walk ends at @real, 1 when it does not (the disk changed, or the name cannot be
 * walked), -1 out of memory.
 *
 * A name mirrors the disk: a link where the disk has a link in a spot the view hides, an empty folder
 * where a ".." climbs a hidden one.  A ".." after a link is taken from the link's target, as the
 * kernel does, never lexically.
 */
static int contain_name_walk(const WpeContainView *v, const char *raw, const char *real, ContainLaid *laid)
{
 ContainWalk w;
 char comp[WPE_PATH_SIZE];
 int got, rc = 0;

 memset(&w, 0, sizeof w);
 if (wpe_path_copy(w.rest, sizeof w.rest, raw) != 0)
  return 1;
 w.at[0] = '/';
 while (rc == 0 && (got = contain_walk_next(&w, comp, sizeof comp)) != 0) {
  if (got < 0)
   return 1;
  if (strcmp(comp, ".") == 0)
   continue;
  rc = strcmp(comp, "..") == 0 ? contain_walk_step_up(v, &w, laid) : contain_walk_step_in(v, &w, comp, laid);
 }
 if (rc)
  return rc;
 return strcmp(w.at, real) == 0 ? 0 : 1;
}

/** contain_name_spot_unsafe - Is @spot at or inside a credential place, or does it touch the runtime folder? */
static int contain_name_spot_unsafe(WpeContainView *v, const char *spot)
{
 return contain_credential_inside(v, spot) || contain_runtime_touches(spot);
}

/**
 * contain_name_pair_allowed - Is the link one the engine's view lays itself: the name of its folder
 * to that folder, or its notes file to its own copy?  Asked of the pair, never of one end alone.
 */
static int contain_name_pair_allowed(const WpeContainView *v, const char *spot, const char *target)
{
 if (v->engine_dir[0] && strcmp(target, v->engine_dir) == 0)
  return 1;
 return v->notes_spot[0] && strcmp(spot, v->notes_spot) == 0 && strcmp(target, v->notes_copy) == 0;
}

/** contain_name_link_unsafe - May the link @spot -> @target not be laid? */
static int contain_name_link_unsafe(WpeContainView *v, const char *spot, const char *target)
{
 if (contain_name_pair_allowed(v, spot, target))
  return 0;
 return contain_name_spot_unsafe(v, spot) || contain_name_spot_unsafe(v, target);
}

/** contain_name_spot_clash - Would a link or folder at @spot overlap one already laid?  1 when it would. */
static int contain_name_spot_clash(const WpeContainView *v, const char *spot, int is_link)
{
 size_t i;

 for (i = 0; i < v->links.n; i++) {
  if (strcmp(v->links.v[i], spot) == 0)
   continue;
  if (contain_inside(spot, v->links.v[i]) || (is_link && contain_inside(v->links.v[i], spot)))
   return 1;
 }
 for (i = 0; is_link && i < v->name_dirs.n; i++)
  if (contain_inside(v->name_dirs.v[i], spot))
   return 1;
 return 0;
}

/**
 * contain_name_spot_state - What laying a link (@target not NULL) or an empty folder at @spot finds.
 * Return: CONTAIN_SPOT_FREE, CONTAIN_SPOT_HAVE (laid already as asked) or CONTAIN_SPOT_REFUSED.
 * In the host view a spot or a target inside a credential place, or touching the runtime folder, is
 * refused; the system view's names are the editor's own workspace names and keep their own rules.
 */
static int contain_name_spot_state(WpeContainView *v, const char *spot, const char *target)
{
 int is_link = target != NULL;
 size_t i;

 if (v->host_files && (is_link ? contain_name_link_unsafe(v, spot, target) : contain_name_spot_unsafe(v, spot)))
  return CONTAIN_SPOT_REFUSED;
 if (contain_name_spot_clash(v, spot, is_link))
  return CONTAIN_SPOT_REFUSED;
 for (i = 0; i < v->links.n; i++)
  if (strcmp(v->links.v[i], spot) == 0)
   return is_link && i < v->link_targets.n && strcmp(v->link_targets.v[i], target) == 0 ?
          CONTAIN_SPOT_HAVE : CONTAIN_SPOT_REFUSED;
 for (i = 0; i < v->name_dirs.n; i++)
  if (strcmp(v->name_dirs.v[i], spot) == 0)
   return is_link ? CONTAIN_SPOT_REFUSED : CONTAIN_SPOT_HAVE;
 return CONTAIN_SPOT_FREE;
}

/**
 * contain_name_lay_link - The only writer of a laid link: @spot becomes a link to @target.
 * Return: 0 (laid, or laid already), CONTAIN_LAY_REFUSED, or -1 out of memory.
 */
static int contain_name_lay_link(WpeContainView *v, const char *spot, const char *target)
{
 int state = contain_name_spot_state(v, spot, target);

 if (state == CONTAIN_SPOT_REFUSED)
  return CONTAIN_LAY_REFUSED;
 if (state == CONTAIN_SPOT_HAVE)
  return 0;
 if (contain_list_push(&v->links, spot) || contain_list_push(&v->link_targets, target))
  return -1;
 return 0;
}

/**
 * contain_name_lay_dir - The only writer of a laid empty folder: @spot, so a ".." can climb it.
 * Return: 0 (laid, or laid already), CONTAIN_LAY_REFUSED, or -1 out of memory.
 */
static int contain_name_lay_dir(WpeContainView *v, const char *spot)
{
 int state = contain_name_spot_state(v, spot, NULL);

 if (state == CONTAIN_SPOT_REFUSED)
  return CONTAIN_LAY_REFUSED;
 if (state == CONTAIN_SPOT_HAVE)
  return 0;
 return contain_list_push(&v->name_dirs, spot) ? -1 : 0;
}

/** contain_laid_acceptable - May every spot of one walk be laid?  A name is laid whole or not at all. */
static int contain_laid_acceptable(WpeContainView *v, const ContainLaid *laid)
{
 size_t i;

 for (i = 0; i < laid->dir_spots.n; i++)
  if (contain_name_spot_state(v, laid->dir_spots.v[i], NULL) == CONTAIN_SPOT_REFUSED)
   return 0;
 for (i = 0; i < laid->spots.n; i++)
  if (contain_name_spot_state(v, laid->spots.v[i], laid->targets.v[i]) == CONTAIN_SPOT_REFUSED)
   return 0;
 return 1;
}

/** contain_laid_commit - Lay the spots of one walk.  Return: 0, or -1 out of memory. */
static int contain_laid_commit(WpeContainView *v, const ContainLaid *laid)
{
 size_t i;

 for (i = 0; i < laid->dir_spots.n; i++)
  if (contain_name_lay_dir(v, laid->dir_spots.v[i]) < 0)
   return -1;
 for (i = 0; i < laid->spots.n; i++)
  if (contain_name_lay_link(v, laid->spots.v[i], laid->targets.v[i]) < 0)
   return -1;
 return 0;
}

/**
 * contain_name_lay_one - Walk one remembered name and lay what it needs.
 * A name whose walk does not end at its real path, or whose spots may not be laid, is dropped whole.
 */
static int contain_name_lay_one(WpeContainView *v, const char *raw, const char *real)
{
 ContainLaid laid;
 int rc;

 memset(&laid, 0, sizeof laid);
 rc = contain_name_walk(v, raw, real, &laid);
 if (rc == 0 && contain_laid_acceptable(v, &laid))
  rc = contain_laid_commit(v, &laid) ? -1 : 0;
 else if (rc >= 0) {
  v->names_dropped++;
  contain_name_trace(raw, "its walk does not end where the name leads");
  rc = 0;
 }
 contain_laid_free(&laid);
 return rc;
}

/**
 * contain_names_lay - Once per view, after the last place and the last mask are known: walk every
 * remembered name as the kernel will and fill the links and empty folders of the view.
 * Return: 0, or -1 out of memory.
 */
static int contain_names_lay(WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->names.n && i < v->name_reals.n; i++)
  if (!contain_view_hides(v, v->name_reals.v[i]) && contain_name_lay_one(v, v->names.v[i], v->name_reals.v[i]) < 0)
   return -1;
 return 0;
}

/** contain_check_name_spots - Every laid spot is hidden by the view, outside the credential places, and none lies under a link. */
static int contain_check_name_spots(WpeContainView *v)
{
 size_t i, k;

 for (i = 0; i < v->links.n && i < v->link_targets.n; i++) {
  if (!contain_view_hides(v, v->links.v[i]) || contain_name_link_unsafe(v, v->links.v[i], v->link_targets.v[i]))
   return -1;
  for (k = 0; k < v->links.n; k++)
   if (k != i && contain_inside(v->links.v[k], v->links.v[i]))
    return -1;
 }
 for (i = 0; i < v->name_dirs.n; i++) {
  if (!contain_view_hides(v, v->name_dirs.v[i]) || contain_name_spot_unsafe(v, v->name_dirs.v[i]))
   return -1;
  for (k = 0; k < v->links.n; k++)
   if (contain_inside(v->name_dirs.v[i], v->links.v[k]))
    return -1;
 }
 return 0;
}

/**
 * contain_check_names - The owner's own assertion over the host view once it is made.
 * Return: 0, or -1 when a laid spot is shown by a bound place, lies inside a credential place, or lies
 * under a laid link, or a link leads into a credential place or the runtime folder.
 */
static int contain_check_names(WpeContainView *v)
{
 return contain_check_name_spots(v);
}

/**
 * contain_host_grants_from - Ask the owner for every folder of one colon separated list.
 * @v: the view; @list: the list (NULL for none); @how: LISTED_RO or LISTED_RW; @key: the key's name,
 * for the refusal.  Return: 0, or -1 out of memory.  A word that is not an absolute folder is skipped.
 */
static int contain_host_grants_from(WpeContainView *v, const char *list, WpeContainNameHow how, const char *key)
{
 char tok[WPE_PATH_SIZE];
 const char *c = list;
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && contain_name_ask(v, tok, how, key))
   return -1;
 return 0;
}

/** contain_host_grants_make - The folders the user listed in AIHostRead (read-only) and AIHostWrite (read-write). */
static int contain_host_grants_make(WpeContainView *v)
{
 const char *reads = contain_names_in_force(WPE_CONTAIN_ENV_HOST_READ, contain_host_read_folders);
 const char *writes = contain_names_in_force(WPE_CONTAIN_ENV_HOST_WRITE, contain_host_write_folders);

 if (contain_host_grants_from(v, reads, WPE_CONTAIN_NAME_LISTED_RO, CONTAIN_KEY_HOST_READ))
  return -1;
 return contain_host_grants_from(v, writes, WPE_CONTAIN_NAME_LISTED_RW, CONTAIN_KEY_HOST_WRITE);
}

/**
 * contain_view_workspace_name - Show the workspace at the name the start gives it.
 * @v: the view, its roots made; @spec: the start.  Return: 0, or -1 out of memory.
 *
 * The command starts in the folder the editor names; when that name is a link inside an emptied
 * folder the command would start nowhere, so the name is laid as a link to the workspace.
 */
static int contain_view_workspace_name(WpeContainView *v, const WpeChildSpec *spec)
{
 char here[WPE_PATH_SIZE];
 const char *start = contain_workspace_of(spec, here, sizeof here);

 return start ? contain_name_ask(v, start, WPE_CONTAIN_NAME_EDITOR, NULL) : 0;
}

/* What ends a word of the user's command line when its paths are looked for, and what quotes one. */
#define CONTAIN_COMMAND_WORD_SEPARATORS " \t\r\n\"'`;|&()<>="
#define CONTAIN_COMMAND_QUOTES          "\"'"

/**
 * contain_command_word_next - The next word of a command line, quotes taken off.
 * @cursor: where the line is read; @out, @n: receive the word.
 * Return: CONTAIN_WORD_READ, CONTAIN_WORD_END or CONTAIN_WORD_TOO_LONG (the word is skipped, never cut).
 *
 * A quoted word is one word whatever it holds ("/tmp/my dir/run.py"); in a bare word a backslash
 * keeps the next character in it (/tmp/my\ dir/run.py).
 */
static int contain_command_word_next(const char **cursor, char *out, size_t n)
{
 const char *p = *cursor;
 size_t len = 0;
 char quote = '\0';

 while (*p && strchr(CONTAIN_COMMAND_WORD_SEPARATORS, *p) && !strchr(CONTAIN_COMMAND_QUOTES, *p))
  p++;
 if (!*p) {
  *cursor = p;
  return CONTAIN_WORD_END;
 }
 if (strchr(CONTAIN_COMMAND_QUOTES, *p))
  quote = *p++;
 while (*p && (quote ? *p != quote : !strchr(CONTAIN_COMMAND_WORD_SEPARATORS, *p))) {
  if (!quote && *p == '\\' && p[1])
   p++;
  if (len + 1 < n)
   out[len] = *p;
  len++;
  p++;
 }
 if (quote && *p)
  p++;
 *cursor = p;
 if (len + 1 > n) {
  out[0] = '\0';
  return CONTAIN_WORD_TOO_LONG;
 }
 out[len] = '\0';
 return CONTAIN_WORD_READ;
}

/**
 * contain_view_show_command_path - Show the folder of one absolute path the user's command names.
 * @v: the view; @word: the path, as written; @n: its length.  Return: 0, or -1 out of memory.
 */
static int contain_view_show_command_path(WpeContainView *v, const char *word, size_t n)
{
 char path[WPE_PATH_SIZE], *slash;

 if (n == 0 || n >= sizeof path)
  return 0;
 memcpy(path, word, n);
 path[n] = '\0';
 if (!contain_is_folder(path)) {
  slash = strrchr(path, '/');
  if (slash == path)
   return 0;
  *slash = '\0';
 }
 return contain_name_ask(v, path, WPE_CONTAIN_NAME_WORD, NULL);
}

/**
 * contain_view_show_command_word - Show the folders one word of the command line names.
 * @v: the view; @word: a word, quotes off.  Return: 0, or -1 out of memory.
 *
 * A word such as `A=/tmp/a:/tmp/b` (after its name) names every colon separated folder in it; a
 * folder whose own name holds a colon is tried whole as well.
 */
static int contain_view_show_command_word(WpeContainView *v, const char *word)
{
 const char *c = word;
 size_t n;

 if (word[0] == '/' && strchr(word, ':') && contain_view_show_command_path(v, word, strlen(word)))
  return -1;
 while (*c) {
  n = strcspn(c, ":");
  if (n && c[0] == '/' && contain_view_show_command_path(v, c, n))
   return -1;
  c += n;
  if (*c == ':')
   c++;
 }
 return 0;
}

/* The first file the command line of the latest host view names that exists on the user's side and that the view
   does not show, written as the user wrote it (the home as ~).  Made anew with each host view; "" when none, or
   when it cannot be told. */
static char contain_not_shown[WPE_PATH_SIZE];

/** wpe_contain_not_shown - See we_contain.h. */
const char *wpe_contain_not_shown(void)
{
 return contain_not_shown;
}

/**
 * contain_word_path - Read a word of a command line as a path, by the shell's simple rules, for the sentence only.
 * @v: the view; @word: the word; @out/@n: receive the absolute path, @shown the same as the user wrote it.
 * Return: 1 when the word reads as a path, 0 when not (an option, a bare word, no home to read ~ from).
 *
 * A leading ~/ and $HOME/ (and ${HOME}/) mean the home; a word with a slash that does not start with one is
 * relative to where the command starts.  Nothing else is expanded, and the result is never given to the view.
 */
static int contain_word_path(const WpeContainView *v, const char *word, char *out, size_t n, char *shown, size_t ns)
{
 char user_home[WPE_PATH_SIZE];
 const char *home = v->home;
 const char *rest = NULL;

 if (!home[0] && wpe_user_home(user_home, sizeof user_home) == 0) home = user_home;

 if (!strncmp(word, "~/", 2)) rest = word + 1;
 else if (!strncmp(word, "$HOME/", 6)) rest = word + 5;
 else if (!strncmp(word, "${HOME}/", 8)) rest = word + 7;
 if (rest) {
  if (!home || !home[0] || wpe_path_join(out, n, home, rest + 1) != 0) return 0;
  (void)wpe_fmt_shown(shown, ns, "~%s", rest);
  return 1;
 }
 if (!strchr(word, '/')) return 0;
 if (word[0] == '/') {
  (void)wpe_fmt_shown(shown, ns, "%s", word);
  return strlen(word) < n && wpe_path_join(out, n, "/", word + 1) == 0;
 }
 if (!v->chdir[0] || wpe_path_join(out, n, v->chdir, word) != 0) return 0;
 (void)wpe_fmt_shown(shown, ns, "%s", word);
 return 1;
}

/* Where a command line is read for the sentence of an engine that did not start: which word is the program, and
   whether the next one is its script. */
typedef struct {
 int first;                                 /* the program is the next word (after assignments and exec) */
 int script_wanted;                         /* the program is an interpreter: its script is the next word that is no option */
 int shell;                                 /* that interpreter is a shell: -c gives a whole line */
 int wants_line;                            /* -c was read: the next word or argument is a whole line */
 int stop;                                  /* nothing else of this command can be the program or its script */
} ContainCmdRead;

/* The folder to add to AIHostRead, written whole, and whether the listing would be taken (not the home, not a place
   the credentials are kept in, not a place the gate refuses): else the file must move to a folder of its own. */
static char contain_not_shown_folder[WPE_PATH_SIZE];
static int contain_not_shown_listable;

/** wpe_contain_not_shown_folder - See we_contain.h. */
int wpe_contain_not_shown_folder(char *out, size_t n)
{
 (void)wpe_fmt_shown(out, n, "%s", contain_not_shown_folder);
 return contain_not_shown_listable;
}

/** contain_is_interpreter - Does @word name a program that takes a script as its first argument? */
static int contain_is_interpreter(const char *word, int *shell)
{
 static const char *const shells[] = { "sh", "bash", "dash", "zsh", "ksh", NULL };
 static const char *const others[] = { "python", "node", "perl", "ruby", "php", "lua", "tclsh", "Rscript", NULL };
 const char *base = strrchr(word, '/');
 size_t i;

 base = base ? base + 1 : word;
 for (i = 0; shells[i]; i++)
  if (strcmp(base, shells[i]) == 0) {
   *shell = 1;
   return 1;
  }
 *shell = 0;
 for (i = 0; others[i]; i++)
  if (strncmp(base, others[i], strlen(others[i])) == 0) return 1;
 return 0;
}

/**
 * contain_candidate_hidden - Is @word a file of his own that exists and that the view does not show?  Keep it.
 * @v: the view; @word: a word of the command line.  Return: 1 when it is kept.
 *
 * Also keeps the folder to add and whether adding it would be taken, by the test the listing itself makes.
 */
static int contain_candidate_hidden(WpeContainView *v, const char *word)
{
 char path[WPE_PATH_SIZE], real[WPE_PATH_SIZE], shown[WPE_PATH_SIZE], folder[WPE_PATH_SIZE], *slash;
 struct stat st;

 if (!contain_word_path(v, word, path, sizeof path, shown, sizeof shown) ||
     !realpath(path, real) || stat(real, &st) != 0 || !S_ISREG(st.st_mode) || !contain_view_hides(v, real))
  return 0;
 (void)WPE_FMT_SHOWN(contain_not_shown, "%s", shown);
 (void)WPE_FMT_SHOWN(folder, "%s", real);
 slash = strrchr(folder, '/');
 if (slash && slash != folder)
  *slash = '\0';
 (void)WPE_FMT_SHOWN(contain_not_shown_folder, "%s", folder);
 contain_not_shown_listable = !(v->wide_home[0] && strcmp(folder, v->wide_home) == 0) &&
                              !(v->home[0] && strcmp(folder, v->home) == 0) &&
                              !contain_place_why_not(v, folder, 1) && !contain_credential_inside(v, folder) &&
                              !contain_runtime_touches(folder);
 return 1;
}

/**
 * contain_note_words - Read one command line (or one argument) for the program and its script.
 * @v: the view; @text: the words; @rd: where the reading stands, kept from one argument to the next.
 *
 * Only the program (the first word, after assignments and exec) and, for an interpreter, its script (the first word
 * that is no option) can be the reason an engine did not start; a word after another option, a redirect target, an
 * assignment's value and a comment never are.  A -c of a shell makes the next word a whole line, read afresh.
 */
static void contain_note_words(WpeContainView *v, const char *text, ContainCmdRead *rd)
{
 char word[WPE_PATH_SIZE];
 const char *cursor = text;
 int rc;

 while (!rd->stop && !contain_not_shown[0]) {
  const char *before = cursor, *seen = cursor;
  int redirect;

  rc = contain_command_word_next(&cursor, word, sizeof word);
  if (rc == CONTAIN_WORD_END)
   return;
  while (*seen && strchr(CONTAIN_COMMAND_WORD_SEPARATORS, *seen) && !strchr(CONTAIN_COMMAND_QUOTES, *seen))
   seen++;
  redirect = memchr(before, '<', (size_t)(seen - before)) != NULL || memchr(before, '>', (size_t)(seen - before)) != NULL;
  if (rc != CONTAIN_WORD_READ || redirect)
   continue;
  if (rd->wants_line) {                     /* sh -c 'LINE': the line is read afresh */
   ContainCmdRead fresh;

   memset(&fresh, 0, sizeof fresh);
   fresh.first = 1;
   rd->wants_line = 0;
   contain_note_words(v, word, &fresh);
   rd->stop = 1;
   return;
  }
  if (word[0] == '#') {
   rd->stop = 1;
   return;
  }
  if (*cursor == '=') {                     /* NAME=value before the program: no program yet */
   (void)contain_command_word_next(&cursor, word, sizeof word);
   continue;
  }
  if (rd->first) {
   if (strcmp(word, "exec") == 0 || strcmp(word, "env") == 0)
    continue;
   rd->first = 0;
   if (contain_candidate_hidden(v, word))
    return;
   if (!contain_is_interpreter(word, &rd->shell)) {
    rd->stop = 1;
    return;
   }
   rd->script_wanted = 1;
   continue;
  }
  if (rd->script_wanted && word[0] == '-') {
   if (strcmp(word, "-c") == 0 && rd->shell) {
    rd->wants_line = 1;
    continue;
   }
   if (strcmp(word, "-c") == 0 || strcmp(word, "-m") == 0 || strcmp(word, "-e") == 0 || strcmp(word, "-E") == 0) {
    rd->stop = 1;                           /* the code or the module is given, not a script */
    return;
   }
   continue;                                /* another option of the interpreter */
  }
  if (rd->script_wanted)
   (void)contain_candidate_hidden(v, word);
  rd->stop = 1;
  return;
 }
}

/**
 * contain_note_not_shown - Keep the first file the command line names that the view does not show.
 * @v: the view, with its folders asked; @argv: the command's arguments (the shell line among them).
 *
 * What the user gets: an engine that ended at its start because its script is kept where the sandbox shows
 * nothing (his home, a place his credentials are in) is told so by name, with what to do.  Only a file that
 * exists on his side and is not in the view is named, and not a word that is the value of an option (--key X):
 * the first that is neither, or none when it cannot be told.  Nothing here shows anything: the view is what the
 * folders he listed make it.
 */
static void contain_note_not_shown(WpeContainView *v, char *const *argv)
{
 size_t i;
 ContainCmdRead rd;

 memset(contain_not_shown, 0, sizeof contain_not_shown);
 memset(contain_not_shown_folder, 0, sizeof contain_not_shown_folder);
 contain_not_shown_listable = 0;
 memset(&rd, 0, sizeof rd);
 rd.first = 1;
 for (i = 0; argv && argv[i] && !contain_not_shown[0]; i++) {
  if (rd.wants_line) {                      /* the argument after a shell's -c is a whole line, read afresh */
   ContainCmdRead fresh;

   memset(&fresh, 0, sizeof fresh);
   fresh.first = 1;
   contain_note_words(v, argv[i], &fresh);
   break;
  }
  contain_note_words(v, argv[i], &rd);
  if (rd.stop && !rd.wants_line) break;
 }
}

/**
 * contain_view_show_command - Keep the files the user's own command names reachable.
 * @v: the view; @argv: the command's arguments (the shell line of the hosted command among them).
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a hosted command such as `python3 /tmp/engine/run.py` finds its script
 * although /tmp is empty for it: the folder of every absolute path the command line names, quoted
 * with spaces, through a link, with a "..", or inside a colon separated value, is shown read-only
 * when it lies below /tmp, /var/tmp or /run, as the folders of the program and the PATH are.
 */
static int contain_view_show_command(WpeContainView *v, char *const *argv)
{
 char word[WPE_PATH_SIZE];
 const char *cursor;
 size_t i;
 int rc;

 contain_note_not_shown(v, argv);      /* the sentence of an engine that ended at its start; never what the view shows */
 for (i = 0; argv && argv[i]; i++) {
  if (argv[i][0] == '/' && contain_view_show_command_path(v, argv[i], strlen(argv[i])))
   return -1;
  cursor = argv[i];
  while ((rc = contain_command_word_next(&cursor, word, sizeof word)) != CONTAIN_WORD_END)
   if (rc == CONTAIN_WORD_READ && contain_view_show_command_word(v, word))
    return -1;
 }
 return 0;
}

/**
 * contain_view_show_file - Show one file of the user's, read-only, at the name he gives it.
 * @v: the view, its writable places added; @path: the name.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a settings file a tool reads is found, also when it is a link into his
 * dotfiles.  Nothing is added for a file that is not there, a credential place, or one a shown
 * folder already holds (he may be working on it).
 */
static int contain_view_show_file(WpeContainView *v, const char *path)
{
 char real[WPE_PATH_SIZE];
 struct stat st;

 if (!realpath(path, real) || stat(real, &st) != 0 || !S_ISREG(st.st_mode) || contain_credential_inside(v, real))
  return 0;
 if (!contain_bound_under(v, real) && contain_list_add_existing(&v->ro, real))
  return -1;
 return contain_name_remember(v, path, real);
}

/**
 * contain_view_show_home_folder - Ask for one folder of the tables below the home, in the hosted command's view.
 * @v: the view; @folder: the table's word.  Return: 0, or -1 out of memory.
 *
 * A link is followed by the rule of the assistant's own commands (contain_home_link_followed); one that
 * leads to a folder the command sees anyway needs no leave.
 */
static int contain_view_show_home_folder(WpeContainView *v, const char *folder)
{
 char name[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (!contain_home_folder_find(v, folder, name, real))
  return 0;
 if (contain_view_hides(v, real) && !contain_home_link_followed(v, folder, name, real)) {
  contain_name_refuse(v, name, real, WPE_CONTAIN_NAME_TOOLCHAIN, CONTAIN_WHY_PLACE_GATE, NULL);
  return 0;
 }
 return contain_name_ask(v, name, WPE_CONTAIN_NAME_TOOLCHAIN, NULL);
}

/**
 * contain_view_show_toolchains - Ask for the toolchain homes below the home (read-only, when they are there).
 * @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: an empty home does not mean a compiler, an interpreter or a module cache that
 * cannot be found.  A home that is a link keeps its name; a ~/.cargo that holds a credentials file
 * is shown with that file masked.
 */
static int contain_view_show_toolchains(WpeContainView *v)
{
 char dir[WPE_PATH_SIZE];
 int i;

 for (i = 0; contain_toolchain_homes[i]; i++)
  if (contain_view_show_home_folder(v, contain_toolchain_homes[i]))
   return -1;
 for (i = 0; contain_tool_caches[i].tool; i++)
  if (contain_view_show_home_folder(v, contain_tool_caches[i].folder))
   return -1;
 for (i = 0; v->home[0] && contain_toolchain_files[i]; i++)
  if (wpe_path_join(dir, sizeof dir, v->home, contain_toolchain_files[i]) == 0 && contain_view_show_file(v, dir))
   return -1;
 return v->home[0] ? contain_mise_show(v) : 0;
}

#define CONTAIN_TRACE_GIT_NOT_SHOWN "contain repository not shown: "

/** contain_git_not_shown - Say in the trace which repository outside the workspace stays hidden. */
static void contain_git_not_shown(const char *common)
{
 char line[sizeof CONTAIN_TRACE_GIT_NOT_SHOWN + WPE_PATH_SIZE];

 if (WPE_FMT_SHOWN(line, "%s%s", CONTAIN_TRACE_GIT_NOT_SHOWN, common) == WPE_FMT_OK)
  wpe_child_trace_note(line);
}

/** contain_same_folder - Do the two names lead to one folder? */
static int contain_same_folder(const char *a, const char *b)
{
 WpeSeen sa, sb;
 unsigned long long dev_a, ino_a, dev_b, ino_b;

 if (wpe_seen_look_name(a, 1, &sa) != 0 || wpe_seen_look_name(b, 1, &sb) != 0)
  return 0;
 return wpe_seen_object_key(&sa, &dev_a, &ino_a) && wpe_seen_object_key(&sb, &dev_b, &ino_b) &&
        dev_a == dev_b && ino_a == ino_b;
}

/**
 * contain_git_of_the_home - Is @common, a real path, kept by a repository of the home or of a folder
 * above it (its .git, or anything inside that, as a submodule's folder is)?
 */
static int contain_git_of_the_home(const WpeContainView *v, const char *common)
{
 char folder[WPE_PATH_SIZE], dotgit[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 char *slash;

 if (!v->home[0] || !realpath(v->home, folder))
  return 0;
 for (;;) {
  if (wpe_git_entry_path(folder, dotgit, sizeof dotgit) == 0 && realpath(dotgit, real) &&
      contain_inside(common, real))
   return 1;
  slash = strrchr(folder, '/');
  if (!slash || slash == folder)
   break;
  *slash = '\0';
 }
 return wpe_git_entry_path("/", dotgit, sizeof dotgit) == 0 && realpath(dotgit, real) && contain_inside(common, real);
}

/**
 * contain_git_is_own - Is the repository the workspace @root's own?
 *
 * The workspace has to be the top folder of its checkout (below it, the view holds only a part of
 * the files the repository knows), and the repository has to name the checkout itself.  The home,
 * or a folder above it, kept as a repository is nobody's own: its history holds whatever was ever
 * committed there.
 */
static int contain_git_is_own(const WpeContainView *v, const char *root, const char *top, const char *gitdir,
                              const char *common)
{
 if (!contain_same_folder(root, top) || (v->home[0] && contain_inside(v->home, top)))
  return 0;
 return !contain_git_of_the_home(v, common) && wpe_git_claims(top, gitdir, common);
}

/**
 * contain_git_place_open - Is @common a place a view may show at all?
 *
 * The first test refuses a place that reaches a folder through a second mount.  Without it a
 * repository would still have to hold no credential, lie outside the runtime folder and name the
 * checkout back, and it would still be shown read-only.
 */
static int contain_git_place_open(WpeContainView *v, const char *common)
{
 return !contain_place_why_not(v, common, 1) && !contain_credential_inside(v, common) &&
        !contain_runtime_touches(common);
}

/**
 * contain_git_may_open - May the repository of the workspace @root, hidden by the view, be shown?
 * @v: the view; @top, @gitdir, @common: what contain_git_repo_find gave.
 */
static int contain_git_may_open(WpeContainView *v, const char *root, const char *top, const char *gitdir,
                                const char *common)
{
 if (!contain_view_hides(v, common))
  return 0;
 if (contain_git_is_own(v, root, top, gitdir, common) && contain_git_place_open(v, common))
  return 1;
 contain_git_not_shown(common);
 return 0;
}

/** contain_git_show_elsewhere - Show the checkout @top's repository, its entry and its data read-only. */
static int contain_git_show_elsewhere(WpeContainView *v, const char *top, const char *gitdir, const char *common)
{
 WpeGitEntry e;

 memset(&e, 0, sizeof e);
 if (wpe_git_entry_path(top, e.path, sizeof e.path) != 0)
  return 0;
 e.kind = contain_is_folder(e.path) ? WPE_GIT_FOLDER : WPE_GIT_FILE;
 e.outside = 1;
 contain_path_set(e.gitdir, sizeof e.gitdir, gitdir);
 contain_path_set(e.common, sizeof e.common, common);
 contain_path_set(e.top, sizeof e.top, top);
 return contain_git_entry(v, &e, 0, NULL) ? -1 : 0;
}

/**
 * contain_git_worktree_writes - Let a commit made in a linked worktree land in its repository elsewhere.
 * @v: the view, which shows the repository read-only; @gitdir, @common: the worktree's own folder and the shared one.
 *
 * What the user gets: add, commit, stash and a new branch work in the worktree he opened.  The shared folder
 * itself stays read-only, so no name can be made in it: its settings, hooks, the state of the main checkout and
 * the other worktrees are out of reach.  A submodule has no folder of its own beside the shared one: nothing is
 * opened there.  Return: 0, or -1 out of memory.
 */
static int contain_git_worktree_writes(WpeContainView *v, const char *gitdir, const char *common)
{
 char part[WPE_PATH_SIZE];
 struct stat st;
 int i;

 if (strcmp(gitdir, common) == 0)
  return 0;
 for (i = 0; wpe_git_history_names()[i]; i++)
  if (wpe_path_join(part, sizeof part, common, wpe_git_history_names()[i]) == 0 && lstat(part, &st) == 0 &&
      S_ISDIR(st.st_mode) && contain_list_add_existing(&v->rw, part))
   return -1;
 if (!realpath(gitdir, part))
  return 0;
 contain_list_drop(&v->ro, part);      /* shown read-only with the rest until here */
 contain_git_names_make(part, 1, 0);
 return contain_git_form(v, part, 1);
}

static int contain_name_has_control(const char *name);

/** contain_dir_shows - Does showing @dir, as the user chose it, show the folder @top? */
static int contain_dir_shows(const char *dir, const char *top)
{
 char real[WPE_PATH_SIZE];

 return dir[0] == '/' && realpath(dir, real) && contain_inside(top, real);
}

/** contain_top_granted - Did the user say Yes to reading @top, or a folder that holds it, for this session? */
static int contain_top_granted(const char *top)
{
 char **dirs = NULL;
 int n, i, shown = 0;

 if (!contain_grants_fn)
  return 0;
 n = contain_grants_fn(&dirs);
 for (i = 0; i < n; i++) {
  shown = shown || contain_dir_shows(dirs[i], top);
  free(dirs[i]);
 }
 free(dirs);
 return shown;
}

/** contain_top_listed - Is @top, or a folder that holds it, in AIContainRead? */
static int contain_top_listed(const char *top)
{
 const char *c = contain_names_in_force(WPE_CONTAIN_ENV_READ, contain_read_folders);
 char tok[WPE_PATH_SIZE];
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && contain_dir_shows(tok, top))
   return 1;
 return 0;
}

/**
 * contain_top_may_show - May the repository @top with its git folder @gitdir be shown for git work?
 *
 * What the user gets: only a plain repository, with `.git` a folder at its top.  A linked worktree
 * or a submodule keeps its data elsewhere; the home, a folder above it and a place of credentials
 * are never shown whole.  A name the guard of a branch change cannot quote is left shut.
 */
static int contain_top_may_show(const char *top, const char *gitdir)
{
 char own[WPE_PATH_SIZE], home[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (wpe_git_entry_path(top, own, sizeof own) != 0 || strcmp(own, gitdir) != 0 || !contain_is_folder(own))
  return 0;
 if (wpe_user_home(home, sizeof home) == 0 && realpath(home, real) && contain_inside(real, top))
  return 0;
 return !strchr(top, '\'') && !contain_name_has_control(top) && !wpe_contain_holds_credentials(top);
}

/* How the repository above a folder stands: none, one git work cannot use, one the user has not
   allowed to be read, one git work runs in. */
enum { CONTAIN_OUTER_NONE, CONTAIN_OUTER_SHUT, CONTAIN_OUTER_UNREAD, CONTAIN_OUTER_SHOWN };

/**
 * contain_outer_state - The repository above @workspace, and whether git work may run in it.
 * @top: its top, WPE_PATH_SIZE bytes; @sub: the folder's path below it, the same room.
 * Return: CONTAIN_OUTER_*.
 */
static int contain_outer_state(const char *workspace, char *top, char *sub)
{
 char real[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];

 if (!workspace || !realpath(workspace, real) ||
     !contain_git_repo_find(real, top, gitdir, common, WPE_PATH_SIZE) || strcmp(top, real) == 0 ||
     !contain_inside(real, top))
  return CONTAIN_OUTER_NONE;
 if (wpe_path_copy(sub, WPE_PATH_SIZE, real + strlen(top) + 1) != 0 || strchr(sub, '\'') ||
     !contain_top_may_show(top, gitdir))
  return CONTAIN_OUTER_SHUT;
 return contain_top_granted(top) || contain_top_listed(top) ? CONTAIN_OUTER_SHOWN : CONTAIN_OUTER_UNREAD;
}

/**
 * contain_git_note_show - Make the git note for the command's PATH @path and show it, read-only.
 * @top, @sub: the repository above the folder and the folder in it where git work runs there, else "".
 */
static int contain_git_note_show(WpeContainView *v, const char *path, const char *top, const char *sub)
{
 char folder[WPE_PATH_SIZE];

 if (!contain_git_note_place(path, folder, sizeof folder, v->git_note, sizeof v->git_note, top, sub)) {
  v->git_note[0] = '\0';
  return 0;
 }
 return contain_list_add_existing(&v->ro, v->git_note) ? -1 : 0;
}

/**
 * contain_view_git_elsewhere - Show the repository of a workspace that keeps it elsewhere.
 * @v: the view, its roots made.  Return: 0, or -1 out of memory.
 *
 * What the user gets: git status, log, diff and show work in a linked worktree or a submodule
 * although the repository lies outside the workspace, and a commit in a linked worktree lands
 * (contain_git_worktree_writes).  All the rest of the repository is read-only, so a command can
 * leave nothing in it that the user's own git would run or follow.  Called after
 * contain_git_hold_writable, which begins the list of the names made and looks through every
 * writable place for repositories: the history is not one to look through.
 */
static int contain_view_git_elsewhere(WpeContainView *v, const char *path)
{
 char top[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; i < v->roots.n; i++) {
  if (contain_git_repo_find(v->roots.v[i], top, gitdir, common, sizeof top) &&
      contain_git_may_open(v, v->roots.v[i], top, gitdir, common) &&
      (contain_git_show_elsewhere(v, top, gitdir, common) || contain_git_worktree_writes(v, gitdir, common) ||
       contain_git_note_show(v, path, "", "")))
   return -1;
 }
 return 0;
}

/**
 * contain_view_git_below - Where git work runs below the top of its repository, put the guard of a
 * branch change before git on the command's PATH.  Return: 0, or -1 out of memory.
 */
static int contain_view_git_below(WpeContainView *v, const WpeContainProfile *p, const char *workspace,
                                  const char *path)
{
 char top[WPE_PATH_SIZE], sub[WPE_PATH_SIZE];

 if (!p->with_git || contain_outer_state(workspace, top, sub) != CONTAIN_OUTER_SHOWN)
  return 0;
 return contain_git_note_show(v, path, top, sub);
}

/**
 * contain_path_entry_shown - Is @dir a folder of the home that another place of the view shows already
 * (~/.local/bin, whose programs are links elsewhere)?  @real receives its real path.
 */
static int contain_path_entry_shown(const WpeContainView *v, const char *dir, char *real)
{
 return realpath(dir, real) && contain_is_folder(real) && v->home[0] && contain_inside(real, v->home) &&
        !contain_view_hides(v, real);
}

/**
 * contain_view_show_path - Ask for every folder of the PATH the child is given.
 * @v: the view; @path: the PATH (or NULL).  Return: 0, or -1 out of memory.
 */
static int contain_view_show_path(WpeContainView *v, const char *path)
{
 char dir[WPE_PATH_SIZE], shown[WPE_PATH_SIZE];
 const char *p = path;
 size_t n;
 int already;

 while (p && *p) {
  n = strcspn(p, ":");
  if (n && n < sizeof dir) {
   memcpy(dir, p, n);
   dir[n] = '\0';
   already = contain_path_entry_shown(v, dir, shown);       /* asked first: asking shows it */
   if (contain_name_ask(v, dir, WPE_CONTAIN_NAME_PATH, NULL) ||
       (already && contain_path_links_add(v, shown)))
    return -1;
  }
  p += n;
  if (*p == ':')
   p++;
 }
 return 0;
}

/**
 * contain_view_show_programs - Keep the folders a command finds its programs in reachable.
 * @v: the view; @in: the program as the owner resolved it and the PATH the child is given (or NULL).
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a program installed under /tmp or in the home, or a PATH that names folders
 * there (a test suite's tool folders), still finds its programs although /tmp and the home are empty
 * for it.  The toolchains, the program's folder and the PATH's folders are asked once, from what
 * the child is really given.
 */
static int contain_view_show_programs(WpeContainView *v, const WpeContainNamesIn *in)
{
 char dir[WPE_PATH_SIZE], *slash;

 if (v->home[0] && contain_view_show_toolchains(v))
  return -1;
 if (!in)
  return 0;
 if (contain_view_show_path(v, in->path))
  return -1;
 if (in->prog && wpe_path_copy(dir, sizeof dir, in->prog) == 0) {
  slash = strrchr(dir, '/');
  if (slash && slash != dir) {
   *slash = '\0';
   if (contain_name_ask(v, dir, WPE_CONTAIN_NAME_WORD, NULL))
    return -1;
  }
 }
 return 0;
}

/** contain_view_host_check - The owner's assertions over a host view just made.  Return: 0, or -1 when one fails. */
static int contain_view_host_check(WpeContainView *v, int command)
{
 if (contain_check_names(v) || contain_check_once(v) || (command && contain_check_hidden(v, NULL)) ||
     contain_check_reach_covered(v))
  return -1;
 return command ? contain_check_place_names(v) : 0;
}

/** contain_view_host_failed - Say, as a refusal, that the host view could not be made safe (never a bare failure). */
static void contain_view_host_failed(WpeContainView *v)
{
 contain_host_refuse(v, v->chdir, CONTAIN_WHY_VIEW_CHECK, CONTAIN_KEY_VIEW);
}

/**
 * contain_view_host_verify - Run the owner's assertions over a host view just made, and refuse when one fails.
 * @v: the view; @command: 1 for the user's own command (its place names are checked too).
 * Return: 1 when the view was refused (by an earlier reason or by this check), else 0.
 */
static int contain_view_host_verify(WpeContainView *v, int command)
{
 if (!v->refused_why && contain_view_host_check(v, command))
  contain_view_host_failed(v);
 return v->refused_why != NULL;
}

/**
 * contain_view_cover - Hide what must stay hidden, after every place the view shows.
 * @v: the view, every place laid; @p: the profile.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: the credential places, the editor's own folders and the masks a lane asked for are
 * hidden last, so no folder added after them (a listed folder, a place the lane named, a PATH link's
 * folder) can show again what they hide.  Every view maker calls this once, after its last place.
 */
static int contain_view_cover(WpeContainView *v, const WpeContainProfile *p)
{
 if (contain_masks_make(v, p))
  return -1;
 if (contain_lane_masks(v) || contain_cover_reach(v))
  return -1;
 contain_layer_fit(v);
 return 0;
}

/* ---- the built-in engine's home ----------------------------------------------------------------
   The engine gets the empty home of the user's own command, and in it the folder it keeps its login
   in (~/.claude, or CLAUDE_CONFIG_DIR).  What of that folder it may write is decided by three tables:
   what it shares with the user's own sessions, what is its own for one start, and everything else,
   which stays as it is.  A name nobody listed is in the third. */

/* Written by the engine and kept: the login, the talks and what they need. */
static const char *const contain_engine_shared[] = {
 ".credentials.json", "projects", "todos", "tasks", "plans", "file-history", "history.jsonl", "sessions", "cache",
 "paste-cache", "image-cache", "statsig", "stats-cache.json", "debug", "telemetry", NULL
};
#define CONTAIN_ENGINE_LOCK_SUFFIX ".lock"
/* What another session of the user runs or obeys while it is open: the engine gets an empty one. */
static const char *const contain_engine_private[] = {
 "shell-snapshots", "session-env", "jobs", "daemon", "ide", "rm-guard", "remote", "backups", NULL
};
/* The private ones the program makes by itself: given also where there is none, or it would be kept. */
static const char *const contain_engine_private_made[] = {
 "shell-snapshots", "session-env", "rm-guard", "backups", NULL
};

#define CONTAIN_ENGINE_ENV "CLAUDE_CONFIG_DIR"
#define CONTAIN_ENGINE_FOLDER ".claude"
#define CONTAIN_ENGINE_NOTES ".claude.json"
#define CONTAIN_ENGINE_SETTINGS "settings.json"
#define CONTAIN_ENGINE_SETTINGS_EMPTY "{}\n"
#define CONTAIN_ENGINE_SETTINGS_MODE 0600
#define CONTAIN_ENGINE_NOTES_MOST ((size_t)16 << 20)
#define CONTAIN_ENGINE_READ_WHAT "the engine's folder"
#define CONTAIN_ENGINE_TOLD_MAX 32
#define CONTAIN_ENGINE_SAY_NAMES \
 "[AI] not started: " CONTAIN_ENGINE_ENV " names %s, which the engine would get whole: name a folder of its own."
#define CONTAIN_ENGINE_SAY_CHANGED \
 "[agent] %s/%s changed while the engine ran: your next claude session obeys it. " \
 "Look at it if you did not change it."
#define CONTAIN_TRACE_ENGINE_NOTES "contain engine notes not copied: "
#define CONTAIN_TRACE_ENGINE_FOLDER "contain engine folder not shown: "
#define CONTAIN_TRACE_ENGINE_GRANT "contain engine grant not shown: "
#define CONTAIN_TRACE_ENGINE_LINK "contain engine link not followed: "

static void contain_engine_say(const char *line);
static void contain_engine_folder_shown(const char *dir, char *out, size_t n);
typedef struct ContainEngine ContainEngine;

/* The links of an engine's folder, kept on disk while it runs and, those that came meanwhile, after it.  The
   editor's state folder is hidden from every engine. */
#define CONTAIN_LINKS_FOLDER "engine-links"
#define CONTAIN_LINKS_HEAD "xwpe engine links 1"
#define CONTAIN_ENGINE_LINKS_WHAT "the links of the engine's folder"
#define CONTAIN_LINKS_BYTES_MOST ((size_t)16 << 20)
#define CONTAIN_LINKS_LOOKS_MOST 200000  /* entries one look goes through: a folder of talks holds some thousands */
#define CONTAIN_LINKS_SLOTS_FIRST 64     /* slots of a list's first index; a power of two */
#define CONTAIN_LINKS_DEEP 16           /* folders below one another in what the engine writes */
#define CONTAIN_LINKS_HELD_DEEP 2        /* skills/x, plugins/marketplaces/x */
#define CONTAIN_LINKS_SAID_MOST 5        /* lines of one look; the rest is counted */
#define CONTAIN_LINK_THERE 'l'           /* a link that was there at the start */
#define CONTAIN_LINK_FOLDER 'h'          /* a folder the engine could not write in, as it was at the start */
#define CONTAIN_LINK_CAME 't'            /* a link that came while the engine ran */
#define CONTAIN_ENGINE_SAY_LINK_READ \
 "[agent] %s/%s became a link to %s while an engine ran: the engine is not shown what it leads to. " \
 "If you made it, list its target in AIHostRead or make the link again."
#define CONTAIN_ENGINE_SAY_LINK_WRITE \
 "[agent] %s/%s became a link to %s while an engine ran: your next claude session would write there. " \
 "Remove it if you did not make it."
#define CONTAIN_ENGINE_SAY_LINKS_MORE "[agent] %zu more links came in %s while an engine ran. Look for them there."
#define CONTAIN_ENGINE_SAY_LINKS_UNSEEN \
 "[agent] %s holds too many files to look through for links an engine may have left there."

typedef struct {
 char kind;                  /* CONTAIN_LINK_* */
 char *rel, *text;           /* its name below the engine's folder; where it leads as written, "" for a folder */
 char *real;                 /* where it leads in the end, "" where nothing is */
 WpeSeen seen;
} ContainEngineLink;

typedef struct {
 char dir[WPE_PATH_SIZE];    /* the engine's folder, at the real path */
 char file[WPE_PATH_SIZE];   /* where this list is kept, "" when it is not */
 int running;                /* its engine has not been seen to end */
 char owner[WPE_JOURNAL_OWNER_MAX];    /* the editor that started it, as wpe_journal_program_put names it */
 ContainEngineLink *v;
 size_t n, cap, looked;
 size_t *slot, slots;        /* v by name: 1 + the place in v, 0 for a free slot; slots is a power of two */
 char way[WPE_PATH_SIZE];    /* the folder the last link looked at named as its target's, "" for none */
 char way_real[WPE_PATH_SIZE];    /* ... and where that folder leads, "" where it is not */
 int cut;                    /* the folders whose links are followed hold more than one look goes through */
 int lacks;                  /* a name could not be kept for want of memory: what is not in the list proves nothing */
} ContainEngineLinks;

/* One name of the engine's folder that stays as it is, as it was when the engine started. */
typedef struct {
 char *name, *link;          /* link: the link's text, "" for any other kind */
 WpeSeen seen;               /* the object at the name itself */
} ContainEngineSeen;

/* What one engine was given, kept while it runs. */
struct ContainEngine {
 char dir[WPE_PATH_SIZE];    /* its folder, at the real path; "" when it has none */
 char home[WPE_PATH_SIZE];
 WpeContainRoom room;        /* where its copy of the notes lies */
 WpeContainList bound;       /* the places its view shows */
 WpeContainList lands;       /* ... those where what it writes lands in the user's files */
 WpeContainList stays;       /* ... and those, also inside one of them, where it does not */
 ContainEngineSeen *seen;
 size_t n, cap;
 ContainEngineLinks links;
};

static ContainEngine *contain_engine_next;    /* built with a view, taken by the run of its start */
static WpeContainList contain_engine_told;    /* the changed names already said in this session */
static ContainEngineLinks *contain_links_kept;   /* what the disk says of earlier engines, while a view is made */
static size_t contain_links_kept_n;

static void contain_links_close(ContainEngineLinks *l);

/** contain_engine_free - Forget what one engine was given; its copy of the notes is removed. */
static void contain_engine_free(ContainEngine *e)
{
 size_t i;

 if (!e)
  return;
 contain_links_close(&e->links);
 wpe_contain_room_drop(&e->room);
 for (i = 0; i < e->n; i++) {
  free(e->seen[i].name);
  free(e->seen[i].link);
 }
 free(e->seen);
 wpe_contain_list_free(&e->bound);
 wpe_contain_list_free(&e->lands);
 wpe_contain_list_free(&e->stays);
 free(e);
}

/**
 * contain_engine_take - What the view of an engine's start gave it, handed to that start's run.
 * @p: the profile of the start.  Return: the record, the caller's to free; NULL for any other start, so a
 * git the editor runs while the run is being made never takes the engine's.  The user's own hosted command
 * has one too: what it can write and read is asked for it the same way.
 */
static ContainEngine *contain_engine_take(const WpeContainProfile *p)
{
 ContainEngine *e;

 if (!p || p->view != WPE_CONTAIN_VIEW_HOST)
  return NULL;
 e = contain_engine_next;
 contain_engine_next = NULL;
 return e;
}

/** contain_engine_trace - Say in the trace what an engine was not given, and why. */
static void contain_engine_trace(const char *what, const char *name)
{
 char line[WPE_PATH_SIZE + 128];

 if (WPE_FMT_SHOWN(line, "%s%s", what, name) == WPE_FMT_OK)
  wpe_child_trace_note(line);
}

/** contain_name_in - Is @name one of the NULL-ended @table? */
static int contain_name_in(const char *const *table, const char *name)
{
 int i;

 for (i = 0; table[i]; i++)
  if (strcmp(table[i], name) == 0)
   return 1;
 return 0;
}

/** contain_engine_shares - Does the engine write @name and keep it? */
static int contain_engine_shares(const char *name)
{
 size_t n = strlen(name), s = strlen(CONTAIN_ENGINE_LOCK_SUFFIX);

 return contain_name_in(contain_engine_shared, name) ||
        (n > s && strcmp(name + n - s, CONTAIN_ENGINE_LOCK_SUFFIX) == 0);
}

/** contain_engine_is_link - Is @name of the folder @dir a link? */
static int contain_engine_is_link(const char *dir, const char *name)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 return wpe_path_join(path, sizeof path, dir, name) == 0 && lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

/**
 * contain_engine_looks_at - Is @name of the folder @dir one whose change the user is told?
 *
 * Every name that stays as it is.  Of the names the engine writes or has for itself: a link, through which his
 * next session would write or run another file, and a folder of an open session that is not covered because it
 * was not there at the start.
 */
static int contain_engine_looks_at(const char *dir, const char *name)
{
 if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || strcmp(name, CONTAIN_ENGINE_NOTES) == 0)
  return 0;
 if (contain_engine_is_link(dir, name))
  return 1;
 return !contain_engine_shares(name) && !contain_name_in(contain_engine_private_made, name);
}

/** contain_engine_dir_named - The engine's folder as it is named: the variable (from the start folder), else ~/.claude. */
static int contain_engine_dir_named(const WpeContainView *v, const WpeChildSpec *spec, char *out, size_t n)
{
 const char *env = getenv(CONTAIN_ENGINE_ENV);
 char here[WPE_PATH_SIZE];
 const char *start;

 if (!env || !env[0])
  return v->home[0] ? wpe_path_join(out, n, v->home, CONTAIN_ENGINE_FOLDER) : -1;
 if (env[0] == '/')
  return wpe_path_copy(out, n, env);
 start = contain_workspace_of(spec, here, sizeof here);
 return start ? wpe_path_join(out, n, start, env) : -1;
}

/** contain_engine_dir_real - Where @named leads, also when its last part is not there yet. */
static int contain_engine_dir_real(const char *named, char *real, size_t n)
{
 char parent[WPE_PATH_SIZE], at[WPE_PATH_SIZE], found[WPE_PATH_SIZE];
 const char *leaf = strrchr(named, '/');

 if (realpath(named, found))
  return wpe_path_copy(real, n, found);
 if (!leaf || !leaf[1] || contain_parent_of(named, parent, sizeof parent) != 0 || !realpath(parent, at))
  return -1;
 return wpe_path_join(real, n, at, leaf + 1);
}

/** contain_engine_own_place - Is the folder one of the engine's own names in the home (~/.claude*)? */
static int contain_engine_own_place(const WpeContainView *v, const char *named, const char *real)
{
 char usual[WPE_PATH_SIZE], at[WPE_PATH_SIZE];
 size_t n = strlen(v->home);

 if (n && contain_inside(real, v->home) && strlen(real) > n &&
     strncmp(real + n + 1, CONTAIN_ENGINE_FOLDER, strlen(CONTAIN_ENGINE_FOLDER)) == 0)
  return 1;
 if (wpe_path_join(usual, sizeof usual, v->home, CONTAIN_ENGINE_FOLDER) != 0)
  return 0;
 return strcmp(named, usual) == 0 || (realpath(usual, at) && strcmp(at, real) == 0);
}

/** contain_engine_dir_too_wide - Would showing @real whole give the engine what is not its own? */
static int contain_engine_dir_too_wide(WpeContainView *v, const char *named, const char *real)
{
 char cfg[WPE_PATH_SIZE];

 if (contain_components(real) < 1 || (v->home[0] && contain_inside(v->home, real)))
  return 1;
 if (contain_config_home(cfg, sizeof cfg) && strcmp(cfg, real) == 0)
  return 1;
 return contain_credential_inside(v, real) && !contain_engine_own_place(v, named, real);
}

/** contain_engine_dir_refuse - Refuse the start: the variable names a folder the engine must not get whole. */
static void contain_engine_dir_refuse(WpeContainView *v, const char *real)
{
 const char *env = getenv(CONTAIN_ENGINE_ENV);

 contain_host_refuse(v, real, CONTAIN_WHY_PLACE_GATE, CONTAIN_ENGINE_ENV);
 WPE_FMT_SHOWN(v->refused_say, CONTAIN_ENGINE_SAY_NAMES, env ? env : real);
 contain_engine_say(v->refused_say);    /* also in the pane: an engine's start shows only how it ended */
}

/** contain_engine_settings_make - Make the settings file the program obeys, empty, where there is none. */
static void contain_engine_settings_make(const char *dir)
{
 WpeWriteExpect free_name;
 WpeWriteOutcome o;
 char path[WPE_PATH_SIZE];
 int fd;

 if (wpe_path_join(path, sizeof path, dir, CONTAIN_ENGINE_SETTINGS) != 0 || contain_exists(path))
  return;
 fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0)
  return;
 memset(&free_name, 0, sizeof free_name);
 free_name.judged = 1;
 if (wpe_write_restore_text_at(fd, CONTAIN_ENGINE_SETTINGS, CONTAIN_ENGINE_SETTINGS_EMPTY,
                               strlen(CONTAIN_ENGINE_SETTINGS_EMPTY), CONTAIN_ENGINE_SETTINGS_MODE, NULL,
                               &free_name, &o) != 0)
  contain_engine_trace(CONTAIN_TRACE_ENGINE_FOLDER, path);
 close(fd);
}

/**
 * contain_engine_dir_find - The folder the engine is given: gated, and made where there is none.
 * Return: 1 with @named and @real set; 0 when it gets none (the view is refused, or nothing could be made).
 */
static int contain_engine_dir_find(WpeContainView *v, const WpeChildSpec *spec, char *named, char *real, size_t n)
{
 if (contain_engine_dir_named(v, spec, named, n) != 0 || contain_engine_dir_real(named, real, n) != 0)
  return 0;
 if (contain_engine_dir_too_wide(v, named, real)) {
  contain_engine_dir_refuse(v, real);
  return 0;
 }
 if ((!contain_exists(real) && wpe_write_record_folder(real) != 0) || !contain_is_folder(real)) {
  contain_engine_trace(CONTAIN_TRACE_ENGINE_FOLDER, named);
  return 0;
 }
 return 1;
}

/** contain_engine_was_told - Did this session say that @path, a name of the engine's folder, changed under an engine? */
static int contain_engine_was_told(const char *path)
{
 size_t i;

 for (i = 0; i < contain_engine_told.n; i++)
  if (strcmp(contain_engine_told.v[i], path) == 0)
   return 1;
 return 0;
}

/* ---- the links of the engine's folder ----------------------------------------------------------
   A link that came while an engine ran may be the engine's own work: following it would show the next one any
   file of the user's it cares to name.  Which links were there is written down at each start and compared at
   the end, or at the next start when the editor was killed. */

static int contain_links_lost;     /* the list could not be written: this session goes by what it told */
static int contain_links_unread;   /* no memory for a list of an earlier engine: this start follows no link */
static size_t contain_links_memory = SIZE_MAX;    /* names a list has memory for; a unit test lowers it */

/** contain_links_free - Forget a list; its file stays. */
static void contain_links_free(ContainEngineLinks *l)
{
 size_t i;

 for (i = 0; i < l->n; i++) {
  free(l->v[i].rel);
  free(l->v[i].text);
  free(l->v[i].real);
 }
 free(l->v);
 free(l->slot);
 memset(l, 0, sizeof *l);
}

/** contain_links_slot - Where the search for the name @rel begins among @slots places (FNV-1a). */
static size_t contain_links_slot(const char *rel, size_t slots)
{
 unsigned long long h = 14695981039346656037ULL;

 for (; *rel; rel++)
  h = (h ^ (unsigned char)*rel) * 1099511628211ULL;
 return (size_t)(h ^ (h >> 32)) & (slots - 1);
}

/** contain_links_index - Make the name at the place @i of @l one that is found by its name. */
static void contain_links_index(ContainEngineLinks *l, size_t i)
{
 size_t at = contain_links_slot(l->v[i].rel, l->slots);

 while (l->slot[at])
  at = (at + 1) & (l->slots - 1);
 l->slot[at] = i + 1;
}

/** contain_links_index_room - Keep at least half of the slots free for one name more.  0, or -1 out of memory. */
static int contain_links_index_room(ContainEngineLinks *l)
{
 size_t i, slots = l->slots ? l->slots * 2 : CONTAIN_LINKS_SLOTS_FIRST;
 size_t *slot;

 if ((l->n + 1) * 2 <= l->slots)
  return 0;
 slot = calloc(slots, sizeof *slot);
 if (!slot)
  return -1;
 free(l->slot);
 l->slot = slot;
 l->slots = slots;
 for (i = 0; i < l->n; i++)
  contain_links_index(l, i);
 return 0;
}

/**
 * contain_links_next - The next name of @l called @rel, in the order they were kept.
 * @at: 0 for the first one; where the search goes on after it.  Return: the name, or NULL when there is no more.
 */
static const ContainEngineLink *contain_links_next(const ContainEngineLinks *l, const char *rel, size_t *at)
{
 size_t first = l->slots ? contain_links_slot(rel, l->slots) : 0;

 while (*at < l->slots) {
  size_t i = l->slot[(first + (*at)++) & (l->slots - 1)];

  if (!i)
   return NULL;
  if (strcmp(l->v[i - 1].rel, rel) == 0)
   return &l->v[i - 1];
 }
 return NULL;
}

/** contain_links_add_to - Keep one name.  0, or -1 out of memory. */
static int contain_links_add_to(ContainEngineLinks *l, const ContainEngineLink *a)
{
 ContainEngineLink *to;

 if (l->n >= contain_links_memory || contain_links_index_room(l) != 0)
  return -1;
 if (l->n == l->cap) {
  to = realloc(l->v, (l->cap * 2 + CONTAIN_ENGINE_TOLD_MAX) * sizeof *to);
  if (!to)
   return -1;
  l->v = to;
  l->cap = l->cap * 2 + CONTAIN_ENGINE_TOLD_MAX;
 }
 to = &l->v[l->n];
 *to = *a;
 to->rel = strdup(a->rel);
 to->text = strdup(a->text);
 to->real = strdup(a->real);
 if (to->rel && to->text && to->real) {
  contain_links_index(l, l->n++);
  return 0;
 }
 free(to->rel);
 free(to->text);
 free(to->real);
 return -1;
}

/** contain_links_add - Keep one name; the list knows when it lacks one.  0, or -1 out of memory. */
static int contain_links_add(ContainEngineLinks *l, const ContainEngineLink *a)
{
 if (contain_links_add_to(l, a) == 0)
  return 0;
 l->lacks = 1;
 return -1;
}

/** contain_links_way - Where the folder @folder leads, "" where it is not: asked once for links that follow one another. */
static const char *contain_links_way(ContainEngineLinks *l, const char *folder)
{
 if (strcmp(l->way, folder) != 0) {
  contain_path_set(l->way, sizeof l->way, folder);
  if (!realpath(folder, l->way_real))
   l->way_real[0] = '\0';
 }
 return l->way_real;
}

/**
 * contain_links_target - The path the words @text of the link @path name, in @at, and the folder of that path in @folder.
 * @n: the size of each of the two.  Return: 1, or 0 when the path has no plain last name or does not fit.
 */
static int contain_links_target(const char *path, const char *text, char *folder, char *at, size_t n)
{
 const char *leaf;

 if (!text[0] || (text[0] == '/' ? wpe_path_copy(at, n, text) != 0 :
                  contain_parent_of(path, folder, n) != 0 || wpe_path_join(at, n, folder, text) != 0))
  return 0;
 leaf = strrchr(at, '/');
 return leaf && leaf[1] && strcmp(leaf, "/.") != 0 && strcmp(leaf, "/..") != 0 && contain_parent_of(at, folder, n) == 0;
}

/**
 * contain_links_lead - Where the link @path with the words @text leads in the end, "" where nothing is.
 * @real: WPE_PATH_SIZE bytes, as realpath would fill them.
 *
 * Most links of a folder lead into one other folder, so that one is resolved once and only the last name is
 * looked at.  A target that is a link itself, or has no plain last name, is resolved whole.
 */
static void contain_links_lead(ContainEngineLinks *l, const char *path, const char *text, char *real)
{
 char folder[WPE_PATH_SIZE], named[WPE_PATH_SIZE], at[WPE_PATH_SIZE];
 const char *way;
 struct stat st;
 int plain = contain_links_target(path, text, folder, named, sizeof named);

 way = plain ? contain_links_way(l, folder) : "";
 if (plain && way[0])
  plain = wpe_path_join(at, sizeof at, way, strrchr(named, '/') + 1) == 0;
 if (plain && (!way[0] || lstat(at, &st) != 0))
  real[0] = '\0';
 else if (plain && !S_ISLNK(st.st_mode))
  contain_path_set(real, WPE_PATH_SIZE, at);
 else if (!realpath(path, real))
  real[0] = '\0';
}

/** contain_links_take - Look at the link @path, called @rel below the engine's folder, and keep it. */
static void contain_links_take(ContainEngineLinks *l, const char *path, const char *rel)
{
 WpeSeenName look;
 ContainEngineLink a;
 char real[WPE_PATH_SIZE], name[WPE_PATH_SIZE];

 wpe_seen_name_look(path, &look);
 if (!look.seen.known || wpe_path_copy(name, sizeof name, rel) != 0)
  return;
 contain_links_lead(l, path, look.text, real);
 a.kind = CONTAIN_LINK_THERE;
 a.rel = name;
 a.text = look.text;
 a.real = real;
 a.seen = look.seen;
 (void)contain_links_add(l, &a);
}

/** contain_links_scan_in - Keep the links in the folder @path, called @rel, and @deep folders below it. */
static void contain_links_scan_in(ContainEngineLinks *l, const char *path, const char *rel, int deep)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CONTAIN_ENGINE_LINKS_WHAT);
 WpeReadOutcome o;
 char at[WPE_PATH_SIZE], name[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d = deep > 0 && l->looked < CONTAIN_LINKS_LOOKS_MOST ? wpe_read_folder(path, &ask, &o) : NULL;

 while (d && (e = readdir(d)) != NULL && l->looked++ < CONTAIN_LINKS_LOOKS_MOST) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 || e->d_type == DT_REG ||
      wpe_path_join(at, sizeof at, path, e->d_name) != 0 || wpe_path_join(name, sizeof name, rel, e->d_name) != 0 ||
      (e->d_type != DT_LNK && lstat(at, &st) != 0))
   continue;
  if (e->d_type == DT_LNK || S_ISLNK(st.st_mode))
   contain_links_take(l, at, name);
  else if (S_ISDIR(st.st_mode))
   contain_links_scan_in(l, at, name, deep - 1);
 }
 if (d)
  closedir(d);
}

/** contain_links_scan_of - Keep the links in the folders the engine writes (@shared), or the top ones and those in the rest. */
static void contain_links_scan_of(ContainEngineLinks *l, int shared)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(CONTAIN_ENGINE_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(l->dir, &ask, &o);
 char path[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;

 while (d && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
      wpe_path_join(path, sizeof path, l->dir, e->d_name) != 0 || lstat(path, &st) != 0)
   continue;
  if (!shared && S_ISLNK(st.st_mode))
   contain_links_take(l, path, e->d_name);
  if (contain_engine_shares(e->d_name) == shared && !contain_name_in(contain_engine_private, e->d_name) &&
      realpath(path, real) && contain_is_folder(real))
   contain_links_scan_in(l, real, e->d_name, shared ? CONTAIN_LINKS_DEEP : CONTAIN_LINKS_HELD_DEEP);
 }
 if (d)
  closedir(d);
}

/**
 * contain_links_scan - Keep every link of the engine's folder: all that it writes, two folders deep in the rest.
 *
 * The links a later start follows come first and are counted alone, so no number of talks hides one of them.
 */
static void contain_links_scan(ContainEngineLinks *l)
{
 contain_links_scan_of(l, 0);
 l->cut = l->looked >= CONTAIN_LINKS_LOOKS_MOST;
 l->looked = 0;
 contain_links_scan_of(l, 1);
}

/** contain_links_can_write - May the engine of the view @v write in the folder @real, one of those it is shown? */
static int contain_links_can_write(const WpeContainView *v, const char *real)
{
 size_t i;

 if (contain_under_any(&v->roots, real))
  return 1;
 for (i = 0; i < v->roots.n; i++)
  if (contain_inside(v->roots.v[i], real))
   return 1;
 for (i = 0; i < v->rw.n; i++)
  if (strcmp(v->rw.v[i], v->engine_dir) != 0 &&
      (contain_inside(real, v->rw.v[i]) || contain_inside(v->rw.v[i], real)))
   return 1;
 return 0;
}

/** contain_links_hold - Keep which folders this engine cannot write in: a link made there meanwhile is the user's. */
static void contain_links_hold(ContainEngineLinks *l, const WpeContainView *v)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(CONTAIN_ENGINE_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(l->dir, &ask, &o);
 char path[WPE_PATH_SIZE], real[WPE_PATH_SIZE], none[] = "";
 ContainEngineLink a;
 struct dirent *e;

 while (d && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 || contain_engine_shares(e->d_name) ||
      wpe_path_join(path, sizeof path, l->dir, e->d_name) != 0 || !realpath(path, real) ||
      !contain_is_folder(real) || contain_links_can_write(v, real) || wpe_seen_look_name(real, 1, &a.seen) != 0)
   continue;
  a.kind = CONTAIN_LINK_FOLDER;
  a.rel = e->d_name;
  a.text = a.real = none;
  (void)contain_links_add(l, &a);
 }
 if (d)
  closedir(d);
}

/** contain_link_is - Is @a the link @b, the same object with the same words? */
static int contain_link_is(const ContainEngineLink *a, const ContainEngineLink *b)
{
 dev_t was, is;

 return strcmp(a->rel, b->rel) == 0 && strcmp(a->text, b->text) == 0 &&
        wpe_seen_same_but_disk(&a->seen, &b->seen, &was, &is);
}

/** contain_links_has - Does @l hold the link @a as one of @kind? */
static const ContainEngineLink *contain_links_has(const ContainEngineLinks *l, char kind, const ContainEngineLink *a)
{
 const ContainEngineLink *is;
 size_t at = 0;

 while ((is = contain_links_next(l, a->rel, &at)) != NULL)
  if (is->kind == kind && contain_link_is(is, a))
   return is;
 return NULL;
}

/** contain_links_held_there - Does the link @rel lie in a folder the engine of @l could not write in all the time? */
static int contain_links_held_there(const ContainEngineLinks *l, const char *rel)
{
 char path[WPE_PATH_SIZE], top[WPE_PATH_SIZE];
 const ContainEngineLink *held;
 WpeSeen now;
 dev_t was, is;
 size_t at = 0;

 if (!strchr(rel, '/') || wpe_path_copy(top, sizeof top, rel) != 0)
  return 0;
 *strchr(top, '/') = '\0';
 while ((held = contain_links_next(l, top, &at)) != NULL && held->kind != CONTAIN_LINK_FOLDER)
  ;
 return held && wpe_path_join(path, sizeof path, l->dir, top) == 0 && wpe_seen_look_name(path, 1, &now) == 0 &&
        wpe_seen_same_but_disk(&held->seen, &now, &was, &is);
}

/**
 * contain_links_came - Did the link @a come while the engine of @l ran?
 *
 * Also one that is what it was and leads elsewhere now: a folder on its way lay where the engine writes.
 */
static int contain_links_came(const ContainEngineLinks *l, const ContainEngineLink *a)
{
 const ContainEngineLink *was = contain_links_has(l, CONTAIN_LINK_THERE, a);

 return was ? strcmp(was->real, a->real) != 0 : !contain_links_held_there(l, a->rel);
}

/** contain_links_shared - Does @rel, a name below the engine's folder, begin with one the engine writes? */
static int contain_links_shared(const char *rel)
{
 char top[WPE_PATH_SIZE];

 if (wpe_path_copy(top, sizeof top, rel) != 0)
  return 0;
 if (strchr(top, '/'))
  *strchr(top, '/') = '\0';
 return contain_engine_shares(top);
}

/** contain_links_harmless - A link among the talks that leads to another place the engine writes anyway. */
static int contain_links_harmless(const ContainEngineLinks *l, const ContainEngineLink *a)
{
 char path[WPE_PATH_SIZE], folder[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 size_t n = strlen(l->dir);

 if (!strchr(a->rel, '/') || !contain_links_shared(a->rel))
  return 0;
 if (a->text[0] == '/' ? wpe_path_copy(path, sizeof path, a->text) != 0 :
     wpe_path_join(real, sizeof real, l->dir, a->rel) != 0 ||
     contain_parent_of(real, folder, sizeof folder) != 0 || wpe_path_join(path, sizeof path, folder, a->text) != 0)
  return 0;
 if (a->real[0] ? wpe_path_copy(real, sizeof real, a->real) != 0 : contain_engine_dir_real(path, real, sizeof real) != 0)
  return 0;
 return contain_inside(real, l->dir) && real[n] == '/' &&
        contain_links_shared(real + n + 1);
}

/** contain_links_text - The list as it is written: a head, the folder, then each name with its look.  Malloc'd or NULL. */
static char *contain_links_text(const ContainEngineLinks *l, size_t *len)
{
 char *text = NULL;
 FILE *f = open_memstream(&text, len);
 long long look[WPE_SEEN_NUMBERS];
 size_t i;
 int k;

 if (!f)
  return NULL;
 fprintf(f, "%s\n%d %zu %zu\n%s\n%s\n", CONTAIN_LINKS_HEAD, l->running, strlen(l->owner), strlen(l->dir),
         l->owner, l->dir);
 for (i = 0; i < l->n; i++) {
  wpe_seen_to_numbers(&l->v[i].seen, look);
  fprintf(f, "%c %zu %zu %zu", l->v[i].kind, strlen(l->v[i].rel), strlen(l->v[i].text), strlen(l->v[i].real));
  for (k = 0; k < WPE_SEEN_NUMBERS; k++)
   fprintf(f, " %lld", look[k]);
  fprintf(f, "\n%s\n%s\n%s\n", l->v[i].rel, l->v[i].text, l->v[i].real);
 }
 if (fclose(f) == 0)
  return text;
 free(text);
 return NULL;
}

/**
 * contain_links_store - Write the list down; one with nothing to say of an engine that ended is removed.
 *
 * One longer than its reader takes is not written: the list of the engine's start stays on disk, and by that one
 * every link that came since is refused.  Return: 0, or -1 when it is not written.
 */
static int contain_links_store(const ContainEngineLinks *l)
{
 size_t len = 0;
 char *text;
 int rc;

 if (!l->file[0])
  return -1;
 if (!l->running && l->n == 0) {
  wpe_journal_remove(l->file);
  return 0;
 }
 text = contain_links_text(l, &len);
 rc = text && len < CONTAIN_LINKS_BYTES_MOST ? wpe_journal_write_whole(l->file, text, len) : -1;
 free(text);
 return rc;
}

/** contain_links_word - Take @n bytes and the line end after them from *@at; NULL when they are not there. */
static char *contain_links_word(char **at, const char *end, size_t n)
{
 char *word = *at;

 if (n >= WPE_PATH_SIZE || (size_t)(end - word) <= n || word[n] != '\n')
  return NULL;
 word[n] = '\0';
 *at = word + n + 1;
 return word;
}

/** contain_links_number - Take one number from *@at. */
static long long contain_links_number(char **at)
{
 return strtoll(*at, at, 10);
}

/** contain_links_parse - Read one name of a written list.  1, 0 at its end or at what is not one. */
static int contain_links_parse(ContainEngineLinks *l, char **at, const char *end)
{
 ContainEngineLink a;
 long long look[WPE_SEEN_NUMBERS];
 size_t rel, text, real;
 int k;

 if (*at >= end)
  return 0;
 a.kind = *(*at)++;
 rel = (size_t)contain_links_number(at);
 text = (size_t)contain_links_number(at);
 real = (size_t)contain_links_number(at);
 for (k = 0; k < WPE_SEEN_NUMBERS; k++)
  look[k] = contain_links_number(at);
 if (*at >= end || *(*at)++ != '\n' || !(a.rel = contain_links_word(at, end, rel)) ||
     !(a.text = contain_links_word(at, end, text)) || !(a.real = contain_links_word(at, end, real)))
  return 0;
 wpe_seen_from_numbers(&a.seen, look);
 return contain_links_add(l, &a) == 0;
}

/** contain_links_read - The list written in @file.  0, or -1 when it is not one. */
static int contain_links_read(ContainEngineLinks *l, const char *file)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED(CONTAIN_ENGINE_LINKS_WHAT,CONTAIN_LINKS_BYTES_MOST);
 WpeReadOutcome o;
 size_t len = 0, head = strlen(CONTAIN_LINKS_HEAD), n, on;
 char *text = wpe_read_text(file, &ask, &len, &o), *at = text, *dir = NULL, *owner;

 memset(l, 0, sizeof *l);
 if (text && len > head && strncmp(text, CONTAIN_LINKS_HEAD "\n", head + 1) == 0) {
  at += head + 1;
  l->running = contain_links_number(&at) != 0;
  on = (size_t)contain_links_number(&at);
  n = (size_t)contain_links_number(&at);
  if (*at == '\n' && at++ && on < sizeof l->owner && (owner = contain_links_word(&at, text + len, on)) != NULL &&
      (dir = contain_links_word(&at, text + len, n)) != NULL) {
   memcpy(l->owner, owner, on + 1);
   contain_path_set(l->dir, sizeof l->dir, dir);
   contain_path_set(l->file, sizeof l->file, file);
   while (contain_links_parse(l, &at, text + len))
    ;
  }
 }
 free(text);
 return dir ? 0 : -1;
}

/** contain_link_tell - Say that the link @a of the engine's folder @dir came, once a session. */
static void contain_link_tell(const char *dir, const ContainEngineLink *a)
{
 char folder[WPE_PATH_SIZE], line[WPE_CONTAIN_NOTE_MAX], path[WPE_PATH_SIZE];

 if (wpe_path_join(path, sizeof path, dir, a->rel) != 0 || contain_engine_was_told(path) ||
     wpe_contain_list_add(&contain_engine_told, path))
  return;
 contain_engine_folder_shown(dir, folder, sizeof folder);
 if (contain_links_shared(a->rel))
  WPE_FMT_SHOWN(line, CONTAIN_ENGINE_SAY_LINK_WRITE, folder, a->rel, a->text);
 else
  WPE_FMT_SHOWN(line, CONTAIN_ENGINE_SAY_LINK_READ, folder, a->rel, a->text);
 contain_engine_say(line);
}

/** contain_links_tell - Say which links came: the names of @l from @first on, a few by name and the rest counted. */
static void contain_links_tell(const ContainEngineLinks *l, size_t first)
{
 char folder[WPE_PATH_SIZE], line[WPE_CONTAIN_NOTE_MAX];
 size_t i;

 for (i = first; i < l->n && i - first < CONTAIN_LINKS_SAID_MOST; i++)
  contain_link_tell(l->dir, &l->v[i]);
 if (i == l->n)
  return;
 contain_engine_folder_shown(l->dir, folder, sizeof folder);
 WPE_FMT_SHOWN(line, CONTAIN_ENGINE_SAY_LINKS_MORE, l->n - i, folder);
 contain_engine_say(line);
}

/** contain_links_unseen - Say once a session that a folder is too full to look through. */
static void contain_links_unseen(const ContainEngineLinks *l)
{
 static int said;
 char folder[WPE_PATH_SIZE], line[WPE_CONTAIN_NOTE_MAX];

 if (said || (!l->cut && l->looked < CONTAIN_LINKS_LOOKS_MOST))
  return;
 said = 1;
 contain_engine_folder_shown(l->dir, folder, sizeof folder);
 WPE_FMT_SHOWN(line, CONTAIN_ENGINE_SAY_LINKS_UNSEEN, folder);
 contain_engine_say(line);
}

/**
 * contain_links_look - Find the links that came since the list was made: written down first, then told.
 *
 * @now: an empty list, which gets every link seen; the caller frees it.
 *
 * What the user gets: a link an engine left is not followed at a later start, also when the editor ends here.
 * Return: 1 when every link a later start would follow was seen.
 */
static int contain_links_look(ContainEngineLinks *l, ContainEngineLinks *now)
{
 size_t i, first = l->n;

 contain_path_set(now->dir, sizeof now->dir, l->dir);
 contain_links_scan(now);
 for (i = 0; i < now->n; i++) {
  now->v[i].kind = CONTAIN_LINK_CAME;
  if (contain_links_came(l, &now->v[i]) && !contain_links_has(l, CONTAIN_LINK_CAME, &now->v[i]) &&
      !contain_links_harmless(l, &now->v[i]) && contain_links_add(l, &now->v[i]) != 0)
   break;
 }
 if (l->n > first) {
  if (contain_links_store(l) != 0)
   contain_links_lost = 1;
  contain_links_tell(l, first);
 }
 contain_links_unseen(now);
 return !now->cut && !now->lacks && !l->lacks;
}

/**
 * contain_links_keep_came - Add the link @was, one that came, to @kept when it is there still.
 * @now: what the look of this moment saw; a link that is not in it is looked at by its name.
 */
static void contain_links_keep_came(ContainEngineLinks *kept, const ContainEngineLinks *now, const ContainEngineLink *was)
{
 const ContainEngineLink *is = contain_links_has(now, CONTAIN_LINK_CAME, was);
 ContainEngineLinks one;
 char path[WPE_PATH_SIZE];

 if (is) {
  (void)contain_links_add(kept, is);
  return;
 }
 memset(&one, 0, sizeof one);
 if (wpe_path_join(path, sizeof path, kept->dir, was->rel) == 0)
  contain_links_take(&one, path, was->rel);
 if (one.n && contain_link_is(&one.v[0], was)) {
  one.v[0].kind = CONTAIN_LINK_CAME;
  (void)contain_links_add(kept, &one.v[0]);
 }
 kept->lacks |= one.lacks;
 contain_links_free(&one);
}

/**
 * contain_links_settle - The engine of @l is gone: only the links that came with it, and are there still, are kept.
 *
 * A folder too full to look through, or too little memory for it, keeps the list as it is, that of an engine still
 * running: a link that is not in it stays refused until a look sees all.
 */
static void contain_links_settle(ContainEngineLinks *l)
{
 ContainEngineLinks now, kept;
 size_t i;

 memset(&now, 0, sizeof now);
 memset(&kept, 0, sizeof kept);
 if ((l->running && !contain_links_look(l, &now)) || l->lacks) {
  contain_links_free(&now);
  return;
 }
 contain_path_set(kept.dir, sizeof kept.dir, l->dir);
 contain_path_set(kept.file, sizeof kept.file, l->file);
 for (i = 0; i < l->n; i++)
  if (l->v[i].kind == CONTAIN_LINK_CAME)
   contain_links_keep_came(&kept, &now, &l->v[i]);
 contain_links_free(&now);
 if (kept.lacks) {
  contain_links_free(&kept);
  return;
 }
 contain_links_free(l);
 *l = kept;
 if (l->file[0] && contain_links_store(l) != 0)
  contain_links_lost = 1;
}

/** contain_links_close - An engine's record goes: what came while it ran stays written down. */
static void contain_links_close(ContainEngineLinks *l)
{
 if (l->running)
  contain_links_settle(l);
 contain_links_free(l);
}

/** contain_links_folder - The folder of the written lists: looked for, or made. */
static int contain_links_folder(char *out, size_t n, WpeOwnHow how)
{
 WpeWriteOutcome o;
 WpeOwnDir d;

 return wpe_own_dir(WPE_OWN_STATE, CONTAIN_LINKS_FOLDER, how, &d, &o) == 0 ? wpe_path_copy(out, n, d.path) : -1;
}

/** contain_links_begin - Write down which links the engine's folder has, before the engine starts. */
static void contain_links_begin(ContainEngineLinks *l, const WpeContainView *v)
{
 static unsigned count;
 char folder[WPE_PATH_SIZE], leaf[64];

 if (!v->engine_dir[0])
  return;
 contain_path_set(l->dir, sizeof l->dir, v->engine_dir);
 l->running = 1;
 if (wpe_journal_program_put((long)getpid(), l->owner, sizeof l->owner) != 0)
  l->owner[0] = '\0';       /* the next start takes this editor for gone: it looks and tells, and follows no less */
 contain_links_scan(l);
 contain_links_hold(l, v);
 if (contain_links_folder(folder, sizeof folder, WPE_OWN_MAKE) == 0)
  do {
   WPE_FMT_SHOWN(leaf, "%ld-%u", (long)getpid(), count++);
   if (wpe_path_join(l->file, sizeof l->file, folder, leaf) != 0)
    l->file[0] = '\0';
  } while (l->file[0] && contain_exists(l->file));
 if (contain_links_store(l) == 0)
  return;
 contain_links_lost = 1;
 l->file[0] = '\0';
 contain_engine_trace(CONTAIN_TRACE_ENGINE_LINK, "the list of links could not be written");
}

/** contain_links_kept_free - Forget what was read of earlier engines. */
static void contain_links_kept_free(void)
{
 while (contain_links_kept_n)
  contain_links_free(&contain_links_kept[--contain_links_kept_n]);
 free(contain_links_kept);
 contain_links_kept = NULL;
}

/** contain_links_pid - The process number of the editor that wrote the list called @leaf. */
static long contain_links_pid(const char *leaf)
{
 return strtol(leaf, NULL, 10);
}

/** contain_links_load - Read the lists of the folder @dir; one whose editor was killed is settled now. */
static void contain_links_load(const char *dir)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(CONTAIN_ENGINE_LINKS_WHAT);
 WpeReadOutcome o;
 char folder[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 ContainEngineLinks l, *more;
 struct dirent *e;
 DIR *d;

 contain_links_kept_free();
 contain_links_unread = 0;
 d = contain_links_folder(folder, sizeof folder, WPE_OWN_LOOK) == 0 ? wpe_read_folder(folder, &ask, &o) : NULL;
 while (d && (e = readdir(d)) != NULL) {
  if (e->d_name[0] == '.' || wpe_path_join(file, sizeof file, folder, e->d_name) != 0 ||
      contain_links_read(&l, file) != 0)
   continue;
  more = strcmp(l.dir, dir) == 0 ? realloc(contain_links_kept, (contain_links_kept_n + 1) * sizeof *more) : NULL;
  if (!more) {
   contain_links_unread |= strcmp(l.dir, dir) == 0;
   contain_links_free(&l);
   continue;
  }
  if (!l.running || !wpe_journal_program_alive(contain_links_pid(e->d_name), l.owner))
   contain_links_settle(&l);
  contain_links_kept = more;
  contain_links_kept[contain_links_kept_n++] = l;
 }
 if (d)
  closedir(d);
}

/**
 * contain_link_refused - Is the link @path, called @rel, one that came while an engine ran?  The user is told once.
 * @real: where the caller saw it lead.  A link that is gone or leads elsewhere by now is being changed: refused too.
 */
static int contain_link_refused(const WpeContainView *v, const char *path, const char *rel, const char *real)
{
 ContainEngineLinks one;
 size_t i;
 int no = contain_links_lost && contain_engine_was_told(path);

 memset(&one, 0, sizeof one);
 contain_links_take(&one, path, rel);
 if (one.n == 0 || strcmp(one.v[0].real, real) != 0 || contain_links_unread)
  no = 1;
 for (i = 0; one.n && !no && i < contain_links_kept_n; i++)
  no = contain_links_kept[i].lacks || contain_links_has(&contain_links_kept[i], CONTAIN_LINK_CAME, &one.v[0]) ||
       (contain_links_kept[i].running && contain_links_came(&contain_links_kept[i], &one.v[0]));
 if (no)
  contain_engine_trace(CONTAIN_TRACE_ENGINE_LINK, path);
 if (no && one.n)
  contain_link_tell(v->engine_dir, &one.v[0]);
 contain_links_free(&one);
 return no;
}

static ContainEngineLinks contain_links_tested;    /* the list of the unit tests' engine */

/** wpe_contain_test_links_begin - See we_contain.h. */
void wpe_contain_test_links_begin(const char *dir)
{
 WpeContainView v;

 memset(&v, 0, sizeof v);
 contain_path_set(v.engine_dir, sizeof v.engine_dir, dir);
 contain_links_begin(&contain_links_tested, &v);
}

/** wpe_contain_test_links_end - See we_contain.h. */
void wpe_contain_test_links_end(size_t most)
{
 contain_links_memory = most ? most : SIZE_MAX;
 contain_links_close(&contain_links_tested);
 contain_links_memory = SIZE_MAX;
}

/** wpe_contain_test_links_refused - See we_contain.h. */
int wpe_contain_test_links_refused(const char *dir, const char *rel, size_t most)
{
 WpeContainView v;
 char path[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int refused;

 memset(&v, 0, sizeof v);
 contain_path_set(v.engine_dir, sizeof v.engine_dir, dir);
 if (wpe_path_join(path, sizeof path, dir, rel) != 0 || !realpath(path, real))
  return -1;
 contain_links_memory = most ? most : SIZE_MAX;
 contain_links_load(dir);
 refused = contain_link_refused(&v, path, rel, real);
 contain_links_kept_free();
 contain_links_memory = SIZE_MAX;
 return refused;
}

/**
 * contain_engine_target_fits - May @real, where a link of the engine's folder leads, be shown as @list says?
 *
 * What the user gets: a file the engine writes through a link (a history kept elsewhere) is never one his next
 * shell or login runs, nor one that lies in his home itself or in another folder too wide to show.
 */
static int contain_engine_target_fits(WpeContainView *v, const WpeContainList *list, const char *real)
{
 char folder[WPE_PATH_SIZE];

 if (contain_credential_inside(v, real))
  return 0;
 if (contain_is_folder(real))
  return !contain_name_why_not(v, real, WPE_CONTAIN_NAME_PATH);
 if (list != &v->rw)
  return 1;
 return contain_parent_of(real, folder, sizeof folder) == 0 && !contain_name_why_not(v, folder, WPE_CONTAIN_NAME_PATH) &&
        !(v->home[0] && contain_inside(real, v->home) && wpe_home_hold_names(v->home, real));
}

/**
 * contain_engine_link_show - Show where a link of the engine's folder leads: @list says read-only or writable.
 *
 * Never a credential place or a wide one, and never by a link that came while an engine ran or by way of one
 * a command can write.
 */
static int contain_engine_link_show(WpeContainView *v, WpeContainList *list, const char *path, const char *rel)
{
 char real[WPE_PATH_SIZE];

 if (!realpath(path, real) || contain_inside(real, v->engine_dir) || contain_under_any(&v->roots, real) ||
     (list == &v->rw ? contain_under_any(&v->rw, real) : !contain_view_hides(v, real)))
  return 0;
 if (contain_link_refused(v, path, rel, real))
  return 0;
 if (contain_way_is_led(v, path, v->engine_dir) || !contain_engine_target_fits(v, list, real)) {
  contain_engine_trace(CONTAIN_TRACE_ENGINE_LINK, path);
  return 0;
 }
 return contain_list_add_existing(list, real) ? -1 : 0;
}

/**
 * contain_engine_links_below - Show where the links in the held folder @name lead.
 *
 * What the user gets: a skill, a command or a plugin he keeps elsewhere and linked into the engine's folder is
 * there for the engine.
 */
static int contain_engine_links_below(WpeContainView *v, const char *name)
{
 ContainEngineLinks in;
 char path[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 size_t i;
 int rc = 0;

 if (wpe_path_join(path, sizeof path, v->engine_dir, name) != 0 || !realpath(path, real) || !contain_is_folder(real) ||
     (contain_view_hides(v, real) && !contain_inside(real, v->engine_dir)))
  return 0;
 memset(&in, 0, sizeof in);
 contain_links_scan_in(&in, real, name, CONTAIN_LINKS_HELD_DEEP);
 for (i = 0; i < in.n && rc == 0; i++)
  if (wpe_path_join(path, sizeof path, v->engine_dir, in.v[i].rel) == 0)
   rc = contain_engine_link_show(v, &v->ro, path, in.v[i].rel);
 contain_links_free(&in);
 return rc;
}

/** contain_engine_inside_root - Is @path an entry inside a workspace that itself lies in the engine's folder? */
static int contain_engine_inside_root(const WpeContainView *v, const char *path)
{
 size_t i;

 for (i = 0; i < v->roots.n; i++)
  if (contain_inside(v->roots.v[i], v->engine_dir) && contain_inside(path, v->roots.v[i]))
   return 1;
 return 0;
}

/**
 * contain_private_add - Give the command an empty folder of its own at @path, which it may write and
 * which is gone with it: what it writes there never reaches the disk.
 */
static int contain_private_add(WpeContainView *v, const char *path)
{
 return wpe_contain_list_add(&v->mask_dirs, path);
}

/** contain_engine_entry - Give one entry of the engine's folder its class. */
static int contain_engine_entry(WpeContainView *v, const char *name)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(path, sizeof path, v->engine_dir, name) != 0 || lstat(path, &st) != 0)
  return 0;
 if (contain_name_in(contain_engine_private, name))
  return S_ISDIR(st.st_mode) ? contain_private_add(v, path) : contain_mask_add(v, path);
 if (S_ISSOCK(st.st_mode))
  return contain_mask_add(v, path);
 if (contain_engine_shares(name))
  return S_ISLNK(st.st_mode) ? contain_engine_link_show(v, &v->rw, path, name) : 0;
 if (contain_engine_inside_root(v, path))
  return 0;
 if (S_ISLNK(st.st_mode) ? contain_engine_link_show(v, &v->ro, path, name) : contain_list_add_existing(&v->ro, path))
  return -1;
 return contain_engine_links_below(v, name);
}

/** contain_engine_entries - Read the engine's folder once and give every entry its class. */
static int contain_engine_entries(WpeContainView *v)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(CONTAIN_ENGINE_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(v->engine_dir, &ask, &o);
 struct dirent *e;
 char path[WPE_PATH_SIZE];
 int i, rc = 0;

 if (!d)
  return -1;                     /* a folder that cannot be listed cannot be held */
 while (rc == 0 && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
   rc = contain_engine_entry(v, e->d_name);
 closedir(d);
 for (i = 0; contain_engine_private_made[i] && rc == 0; i++)
  if (wpe_path_join(path, sizeof path, v->engine_dir, contain_engine_private_made[i]) == 0 &&
      !contain_exists(path))
   rc = contain_private_add(v, path);
 return rc;
}

/** contain_list_drop - Take @path out of @l. */
static void contain_list_drop(WpeContainList *l, const char *path)
{
 size_t i, kept = 0;

 for (i = 0; i < l->n; i++)
  if (strcmp(l->v[i], path) != 0)
   l->v[kept++] = l->v[i];
  else
   free(l->v[i]);
 l->n = kept;
}

/**
 * contain_view_engine_folder - Show the engine its own folder: the login and the talks writable, what
 * the user's next session obeys as it is, what an open session runs not at all.
 */
static int contain_view_engine_folder(WpeContainView *v, const WpeContainProfile *p, const WpeChildSpec *spec)
{
 char named[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int rc;

 if (p->engine != WPE_CONTAIN_ENGINE_CLAUDE || !contain_engine_dir_find(v, spec, named, real, sizeof real))
  return 0;
 if (!contain_under_any(&v->roots, real))
  contain_engine_settings_make(real);     /* inside the workspace it would be a change of the run's to review */
 contain_path_set(v->engine_dir, sizeof v->engine_dir, real);
 contain_list_drop(&v->ro, real);                  /* a folder listed to read must not hold the login */
 if (contain_list_add_existing(&v->rw, real) || contain_name_remember(v, named, real))
  return -1;
 contain_links_load(v->engine_dir);
 rc = contain_engine_entries(v);
 contain_links_kept_free();
 return rc;
}

/** contain_engine_seen_take - Look at one held name itself, with the text of a link. */
static int contain_engine_seen_take(const char *dir, const char *name, ContainEngineSeen *s)
{
 char path[WPE_PATH_SIZE];
 WpeSeenName look;

 if (wpe_path_join(path, sizeof path, dir, name) != 0)
  return -1;
 wpe_seen_name_look(path, &look);
 if (!look.seen.known)
  return -1;
 memset(s, 0, sizeof *s);
 s->seen = look.seen;
 s->name = strdup(name);
 s->link = strdup(look.text);
 return s->name && s->link ? 0 : -1;
}

/**
 * contain_engine_differs - Would the user find the name other than it was?
 *
 * Another object or another link text always.  A file also when its size or
 * time of writing moved; a folder's own move with what is saved in it, so
 * they say nothing.
 */
static int contain_engine_differs(const ContainEngineSeen *was, const ContainEngineSeen *now)
{
 if (wpe_seen_judge(&was->seen, &now->seen) == WPE_SEEN_OTHER || strcmp(was->link, now->link) != 0)
  return 1;
 if (S_ISDIR(wpe_seen_kind(&now->seen)))
  return 0;
 return wpe_seen_size(&was->seen) != wpe_seen_size(&now->seen) ||
        wpe_seen_mtime(&was->seen) != wpe_seen_mtime(&now->seen);
}

/** contain_engine_seen_add - Keep one look of the snapshot. */
static void contain_engine_seen_add(ContainEngine *e, const char *name)
{
 ContainEngineSeen *bigger;

 if (e->n == e->cap) {
  bigger = realloc(e->seen, (e->cap + CONTAIN_ENGINE_TOLD_MAX) * sizeof *bigger);
  if (!bigger)
   return;
  e->seen = bigger;
  e->cap += CONTAIN_ENGINE_TOLD_MAX;
 }
 if (contain_engine_seen_take(e->dir, name, &e->seen[e->n]) == 0)
  e->n++;
}

/** contain_engine_kept - Was @name looked at when the engine started? */
static int contain_engine_kept(const ContainEngine *e, const char *name)
{
 size_t i;

 for (i = 0; i < e->n; i++)
  if (strcmp(e->seen[i].name, name) == 0)
   return 1;
 return 0;
}

/** contain_engine_changed - Is @name new, or not what it was when the engine started? */
static int contain_engine_changed(const ContainEngine *e, const char *name)
{
 ContainEngineSeen now;
 size_t i;
 int changed = 1;

 if (contain_engine_seen_take(e->dir, name, &now) != 0)
  return 0;
 for (i = 0; i < e->n; i++)
  if (strcmp(e->seen[i].name, name) == 0) {
   changed = contain_engine_differs(&e->seen[i], &now);
   break;
  }
 free(now.name);
 free(now.link);
 return changed;
}

/** contain_engine_folder_shown - The folder as the user writes it: below the home with "~". */
static void contain_engine_folder_shown(const char *dir, char *out, size_t n)
{
 char home[WPE_PATH_SIZE];
 size_t h;

 contain_home_real(home, sizeof home);
 h = strlen(home);
 if (h && strlen(dir) > h && contain_inside(dir, home))
  wpe_fmt_shown(out, n, "~%s", dir + h);
 else
  wpe_fmt_shown(out, n, "%s", dir);
}

/* Declared here, defined with the proxy and with the watch: where a line for the pane goes. */
static void (*contain_refused_say)(const char *line);
static void contain_notes_add(const char *line, void *data);

/** contain_engine_say - One line for the pane about the engine's sandbox. */
static void contain_engine_say(const char *line)
{
 wpe_child_trace_note(line);
 if (contain_refused_say)
  contain_refused_say(line);
 else
  contain_notes_add(line, NULL);
}

/** contain_engine_tell - Say once a session that @name of the engine's folder changed. */
static void contain_engine_tell(const ContainEngine *e, const char *name)
{
 char folder[WPE_PATH_SIZE], line[WPE_CONTAIN_NOTE_MAX], path[WPE_PATH_SIZE];

 if (wpe_path_join(path, sizeof path, e->dir, name) != 0 || contain_engine_was_told(path))
  return;
 if (wpe_contain_list_add(&contain_engine_told, path))
  return;
 contain_engine_folder_shown(e->dir, folder, sizeof folder);
 WPE_FMT_SHOWN(line, CONTAIN_ENGINE_SAY_CHANGED, folder, name);
 contain_engine_say(line);
}

/**
 * contain_engine_walk - Over the held names of the engine's folder: keep them (@tell 0), or tell of
 * those that are new or changed since they were kept (@tell 1).
 */
static void contain_engine_walk(ContainEngine *e, int tell)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(CONTAIN_ENGINE_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = e->dir[0] ? wpe_read_folder(e->dir, &ask, &o) : NULL;
 struct dirent *entry;

 while (d && (entry = readdir(d)) != NULL) {
  const char *name = entry->d_name;

  if (!contain_engine_looks_at(e->dir, name) && !contain_engine_kept(e, name))
   continue;
  if (!tell)
   contain_engine_seen_add(e, name);
  else if (!contain_engine_is_link(e->dir, name) && contain_engine_changed(e, name))
   contain_engine_tell(e, name);
 }
 if (d)
  closedir(d);
}

/** contain_engine_look - While the engine @e runs: tell what changed in its folder, and which links came. */
static void contain_engine_look(ContainEngine *e)
{
 ContainEngineLinks now;

 contain_engine_walk(e, 1);
 if (!e->links.running)
  return;
 memset(&now, 0, sizeof now);
 (void)contain_links_look(&e->links, &now);
 contain_links_free(&now);
}

/** contain_engine_over - The engine @e ended: the same for the last time, in one look. */
static void contain_engine_over(ContainEngine *e)
{
 contain_engine_walk(e, 1);
 contain_links_close(&e->links);
}

/** contain_engine_notes_path - The notes file the engine reads, at its real path when it is there. */
static int contain_engine_notes_path(const WpeContainView *v, char *out, size_t n)
{
 const char *env = getenv(CONTAIN_ENGINE_ENV);
 const char *folder = env && env[0] ? v->engine_dir : v->home;

 return folder[0] ? wpe_path_join(out, n, folder, CONTAIN_ENGINE_NOTES) : -1;
}

/** contain_engine_notes_copy - A private copy of the notes @from for this start, in a room of its own. */
static int contain_engine_notes_copy(ContainEngine *e, const char *from, char *copy, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("the engine's notes", CONTAIN_ENGINE_NOTES_MOST);
 WpeReadOutcome in;
 size_t len = 0;
 char *bytes = wpe_read_text(from, &ask, &len, &in);
 int rc = -1;

 if (bytes && wpe_contain_room_make(&e->room, WPE_ROOM_START) == 0 &&
     wpe_contain_room_out(&e->room, CONTAIN_ENGINE_NOTES, copy, n) == 0)
  rc = wpe_journal_write_whole(copy, bytes, len);
 free(bytes);
 if (rc != 0)
  contain_engine_trace(CONTAIN_TRACE_ENGINE_NOTES, from);
 return rc;
}

/**
 * contain_engine_notes_place - Give the engine its own copy of the notes file, after every place and
 * name is laid: a link to it where the view does not show the file, else the copy over the file.
 */
static int contain_engine_notes_place(WpeContainView *v, ContainEngine *e)
{
 char notes[WPE_PATH_SIZE], real[WPE_PATH_SIZE], copy[WPE_PATH_SIZE], folder[WPE_PATH_SIZE];
 int hidden;

 if (!v->engine_dir[0] || contain_engine_notes_path(v, notes, sizeof notes) != 0 || !realpath(notes, real))
  return 0;
 hidden = contain_view_hides(v, notes);
 if (contain_engine_notes_copy(e, real, copy, sizeof copy) != 0)
  return 0;
 if (!hidden) {
  contain_list_drop(&v->ro, real);      /* the copy lies over it: the file itself is bound nowhere */
  return wpe_contain_list_add(&v->swap_src, copy) || wpe_contain_list_add(&v->swap_dst, real) ? -1 : 0;
 }
 if (contain_runtime_touches(copy)) {
  contain_engine_trace(CONTAIN_TRACE_ENGINE_NOTES, copy);
  return 0;
 }
 contain_path_set(v->notes_spot, sizeof v->notes_spot, notes);
 contain_path_set(v->notes_copy, sizeof v->notes_copy, copy);
 if (contain_parent_of(copy, folder, sizeof folder) != 0 || contain_list_add_existing(&v->rw, folder))
  return -1;
 return contain_name_lay_link(v, notes, copy) < 0 ? -1 : 0;
}

/** contain_engine_next_make - A new, empty record for the start whose view is being built.  0, or -1 out of memory. */
static int contain_engine_next_make(void)
{
 contain_engine_free(contain_engine_next);
 contain_engine_next = calloc(1, sizeof *contain_engine_next);
 return contain_engine_next ? 0 : -1;
}

/** contain_engine_keep_lists - Add every place of the @n lists @from to @to.  Return: 0, or -1 out of memory. */
static int contain_engine_keep_lists(WpeContainList *to, const WpeContainList *const *from, size_t n)
{
 size_t i, k;

 for (k = 0; k < n; k++)
  for (i = 0; i < from[k]->n; i++)
   if (wpe_contain_list_add(to, from[k]->v[i]))
    return -1;
 return 0;
}

/** contain_engine_keep - What one engine was given, to look at while it runs. */
static int contain_engine_keep(const WpeContainView *v)
{
 const WpeContainList *const bound[] = { &v->roots, &v->ro, &v->rw, &v->grants };
 const WpeContainList *const lands[] = { &v->roots, &v->rw };
 const WpeContainList *const stays[] = { &v->ro, &v->grants, &v->overlays, &v->caches, &v->mask_dirs, &v->mask_files };
 ContainEngine *e = contain_engine_next;

 contain_path_set(e->dir, sizeof e->dir, v->engine_dir);
 contain_path_set(e->home, sizeof e->home, v->home);
 if (contain_engine_keep_lists(&e->bound, bound, sizeof bound / sizeof bound[0]) ||
     contain_engine_keep_lists(&e->lands, lands, sizeof lands / sizeof lands[0]) ||
     contain_engine_keep_lists(&e->stays, stays, sizeof stays / sizeof stays[0]))
  return -1;
 contain_engine_walk(e, 0);
 contain_links_begin(&e->links, v);
 return 0;
}

/** contain_engine_keeps_out - Is @real a folder an engine is not shown, whoever granted it? */
static int contain_engine_keeps_out(WpeContainView *v, const char *real)
{
 char own[WPE_PATH_SIZE], at[WPE_PATH_SIZE];
 const char *env = getenv(CONTAIN_ENGINE_ENV);

 if (contain_credential_inside(v, real))
  return 1;
 if (!env || env[0] != '/' || wpe_path_copy(own, sizeof own, env) != 0 || !realpath(own, at))
  return 0;
 return contain_inside(real, at);
}

/** wpe_contain_engine_may_show - See we_contain.h. */
int wpe_contain_engine_may_show(const char *dir)
{
 WpeContainView v;
 char real[WPE_PATH_SIZE];
 int may;

 memset(&v, 0, sizeof v);
 if (wpe_user_home(v.home, sizeof v.home) != 0)
  v.home[0] = '\0';
 contain_home_resolve(&v);
 may = !realpath(dir, real) || !contain_engine_keeps_out(&v, real);
 wpe_contain_view_free(&v);
 return may;
}

/** contain_engine_grants_make - The granted folders an engine sees: never a credential place or its own folder. */
static int contain_engine_grants_make(WpeContainView *v)
{
 char **dirs = NULL;
 char real[WPE_PATH_SIZE];
 int n, i, rc = 0;

 if (!contain_grants_fn)
  return 0;
 n = contain_grants_fn(&dirs);
 for (i = 0; i < n && rc == 0; i++) {
  if (contain_under_any(&v->roots, dirs[i]) || !realpath(dirs[i], real))
   continue;
  if (contain_engine_keeps_out(v, real))
   contain_engine_trace(CONTAIN_TRACE_ENGINE_GRANT, dirs[i]);
  else
   rc = contain_read_folder_add(v, &v->grants, dirs[i], CONTAIN_KEY_GRANT);
 }
 for (i = 0; i < n; i++)
  free(dirs[i]);
 free(dirs);
 return rc;
}

/** contain_engine_identity - The user's git settings, read-only, so the engine's commit has its author. */
static int contain_engine_identity(WpeContainView *v)
{
 char path[WPE_PATH_SIZE], cfg[WPE_PATH_SIZE];

 if (v->home[0] && wpe_path_join(path, sizeof path, v->home, CONTAIN_GITCONFIG_NAME) == 0 &&
     contain_view_show_file(v, path))
  return -1;
 if (contain_config_home(cfg, sizeof cfg) && wpe_path_join(path, sizeof path, cfg, "git") == 0 &&
     contain_name_ask(v, path, WPE_CONTAIN_NAME_TOOLCHAIN, NULL))
  return -1;
 return 0;
}

/** contain_engine_home_layer - The first layer of an engine's home: empty.  The one place to choose otherwise. */
static int contain_engine_home_layer(WpeContainView *v)
{
 return contain_view_home(v);
}

/**
 * contain_engine_program - The engine itself is found: the file its name leads to, when that lies in
 * the emptied home outside every folder shown (the native installer's ~/.local/share/claude/versions).
 */
static int contain_engine_program(WpeContainView *v, const WpeContainNamesIn *in)
{
 char real[WPE_PATH_SIZE];

 if (!in || !in->prog || !realpath(in->prog, real) || !contain_view_hides(v, real))
  return 0;
 return contain_view_show_file(v, in->prog);
}

/** contain_view_engine_places - Every place of an engine's view, in the order the later ones need. */
static int contain_view_engine_places(WpeContainView *v, const WpeContainProfile *p, const WpeChildSpec *spec,
                                      const WpeContainNamesIn *in)
{
 if (contain_engine_home_layer(v) || contain_roots_make(v, spec) || contain_view_workspace_name(v, spec) ||
     (v->home_name[0] && contain_name_ask(v, v->home_name, WPE_CONTAIN_NAME_EDITOR, NULL)))
  return -1;
 if (spec->give_file && contain_list_add_existing(&v->ro, spec->give_file))
  return -1;                      /* the text the editor gives the engine, read-only: one file of its run folder */
 if (contain_engine_grants_make(v) || contain_host_grants_make(v) || contain_engine_identity(v) ||
     contain_git_hold_writable(v) || contain_view_git_elsewhere(v, in ? in->path : NULL) || contain_home_hold(v, p))
  return -1;
 /* after the hold, which takes back writable dot folders of a held home; before the programs, one of
    which may lie inside the engine's folder, and before the masks */
 return contain_view_engine_folder(v, p, spec) || contain_view_show_programs(v, in) ||
        contain_engine_program(v, in) ? -1 : 0;
}

/**
 * contain_view_engine - The files of the engine the editor starts: an empty home with its own folder.
 * @v: the view, begun; @p: the profile; @spec: the start; @in: the program and PATH, or NULL.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: what a command of the engine runs cannot read his keys, nor write what his next
 * shell or his next session runs, while the login, its renewal and the talks go on, and the commits
 * of a repository kept in the workspace.
 */
static int contain_view_engine(WpeContainView *v, const WpeContainProfile *p, const WpeChildSpec *spec,
                               const WpeContainNamesIn *in)
{
 if (contain_engine_next_make() || contain_view_engine_places(v, p, spec, in) || contain_view_cover(v, p) ||
     wpe_contain_view_host_runtime(v) || contain_names_lay(v) ||
     contain_engine_notes_place(v, contain_engine_next) || contain_engine_keep(v))
  return -1;
 contain_view_host_verify(v, 0);
 return 0;
}

/**
 * contain_view_host_command - The files of the user's own hosted command: an empty home.
 * @v: the view, begun; @p: the profile; @spec: the start; @in: the program and PATH, or NULL.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: the command starts with an empty home, as every other profile does, so
 * its login, settings and history are not there to be read or sent; the toolchains under the
 * home and the PATH's folders in it are shown read-only so its programs still run, and the folders
 * the user listed (AIHostRead, AIHostWrite) are shown beside the workspace.  The listed folders are
 * asked first, so a PATH folder inside one is not mounted again.  The masks come after every place
 * and every name is laid after them.
 */
static int contain_view_host_command(WpeContainView *v, const WpeContainProfile *p, const WpeChildSpec *spec,
                                     const WpeContainNamesIn *in)
{
 if (contain_view_home(v) || contain_roots_make(v, spec) || contain_view_workspace_name(v, spec) ||
     (v->home_name[0] && contain_name_ask(v, v->home_name, WPE_CONTAIN_NAME_EDITOR, NULL)) ||
     contain_host_grants_make(v) || contain_git_hold_writable(v) ||
     contain_view_git_elsewhere(v, in ? in->path : NULL) ||
     contain_view_show_programs(v, in) ||
     contain_view_show_command(v, spec->argv) || contain_home_hold(v, p) || contain_view_cover(v, p) ||
     wpe_contain_view_host_runtime(v) || contain_names_lay(v) || contain_engine_next_make() || contain_engine_keep(v))
  return -1;
 contain_view_host_verify(v, 1);
 return 0;
}

/**
 * contain_view_host_files - Show the command the host's own files: the system read-only, the home
 * empty, /run, /tmp and /var/tmp folders of its own.
 * @v: the view, begun; @p: the profile; @spec: the start; @in: the program and PATH, or NULL.
 * Return: 0, or -1 out of memory.
 */
static int contain_view_host_files(WpeContainView *v, const WpeContainProfile *p, const WpeChildSpec *spec,
                                   const WpeContainNamesIn *in)
{
 v->host_files = 1;
 if (p->engine == WPE_CONTAIN_ENGINE_COMMAND)
  return contain_view_host_command(v, p, spec, in);
 return contain_view_engine(v, p, spec, in);
}

/* ---- the pin: a place of the sandbox is the folder that was planned ------------------------
   The view decides about paths and bubblewrap binds whatever a path leads to when it runs.  When a
   view is complete, every place that comes from the host's tree is opened without following a link
   that the user could have made (we_pin.h) and its device and inode are kept.  A place that is such
   a link by then refuses the view.  The helper looks at the same identities inside the sandbox. */

/* Why a view is refused when a place is no longer the folder that was planned, and the whole sentence. */
#define CONTAIN_WHY_PLACE_CHANGED "was replaced while the command was being started"
#define CONTAIN_SAY_CHANGED_FMT \
 "[AI] not started: %s was replaced while the command was being started, so nothing was run. " \
 "Start it again once nothing is changing that folder."

/* What taking one pin comes to. */
#define CONTAIN_PIN_OK      0
#define CONTAIN_PIN_CHANGED 1     /* the view now carries the refusal */
#define CONTAIN_PIN_MEMORY  (-1)

/* The swap a unit test armed (wpe_contain_test_swap_arm): the point, the place and what replaces it. */
static int contain_swap_at;
static char contain_swap_place[WPE_PATH_SIZE];
static char contain_swap_target[WPE_PATH_SIZE];

/** wpe_contain_test_swap_arm - Arm one swap for the next start, or disarm it with a NULL @place. */
void wpe_contain_test_swap_arm(int point, const char *place, const char *target)
{
 contain_swap_at = place && target ? point : 0;
 contain_path_set(contain_swap_place, sizeof contain_swap_place, place ? place : "");
 contain_path_set(contain_swap_target, sizeof contain_swap_target, target ? target : "");
}

/* The environment form of the same swap, for tests of the running editor:
   "<point>:<place>:<target>[:<profile>]" with the point "before" or "after" (the pin) and, when given,
   the name of the profile whose start it is for ("tool": the assistant's commands, not the checkpoint's
   git that starts first).  It fires once in the process, and only in a test run. */
#define CONTAIN_SWAP_ENV_BEFORE "before"
#define CONTAIN_SWAP_ENV_AFTER  "after"
#define CONTAIN_SWAP_SCRATCH    "@scratch"   /* the place word for the start's own scratch folder */
#define CONTAIN_SWAP_FOLDER     "@folder"    /* the target word for an empty real folder instead of a link */
#define CONTAIN_SWAP_FOLDER_MODE 0755
static int contain_swap_env_done;

/**
 * contain_swap_env_point - The point a word of WPE_CONTAIN_ENV_SWAP names.
 * @word: "before" or "after" (ended by the colon).  Return: WPE_CONTAIN_SWAP_*, or 0 for another word.
 */
static int contain_swap_env_point(const char *word, size_t len)
{
 if (len == strlen(CONTAIN_SWAP_ENV_BEFORE) && strncmp(word, CONTAIN_SWAP_ENV_BEFORE, len) == 0)
  return WPE_CONTAIN_SWAP_BEFORE_PIN;
 if (len == strlen(CONTAIN_SWAP_ENV_AFTER) && strncmp(word, CONTAIN_SWAP_ENV_AFTER, len) == 0)
  return WPE_CONTAIN_SWAP_AFTER_PIN;
 return 0;
}

/** contain_swap_part - Copy the @len bytes at @from into @out of @n bytes; an empty text when they do not fit. */
static void contain_swap_part(char *out, size_t n, const char *from, size_t len)
{
 if (len >= n) {
  out[0] = '\0';
  return;
 }
 memcpy(out, from, len);
 out[len] = '\0';
}

/**
 * contain_swap_env_take - Arm the swap the environment names when the start is at @point.
 * @point: WPE_CONTAIN_SWAP_*.
 * Return: 1 when the swap of the environment is for this point and was loaded as the armed one (it
 * is then spent), 0 otherwise.
 *
 * What the test gets: a swap between the plan and the start in a running editor, where no C test can
 * reach, with no timing: the place is renamed aside at the exact point.
 */
static int contain_swap_env_take(int point, const char *profile)
{
 const char *e = getenv(WPE_CONTAIN_ENV_SWAP);
 const char *colon, *sep, *name;
 size_t target_len;

 if (contain_swap_env_done || !e || !*e)
  return 0;
 colon = strchr(e, ':');
 if (!colon || contain_swap_env_point(e, (size_t)(colon - e)) != point)
  return 0;
 sep = strchr(colon + 1, ':');
 if (!sep)
  return 0;
 name = strchr(sep + 1, ':');
 target_len = name ? (size_t)(name - sep - 1) : strlen(sep + 1);
 if (name && (!profile || strcmp(name + 1, profile) != 0))
  return 0;
 contain_swap_env_done = 1;
 contain_swap_part(contain_swap_place, sizeof contain_swap_place, colon + 1, (size_t)(sep - colon - 1));
 contain_swap_part(contain_swap_target, sizeof contain_swap_target, sep + 1, target_len);
 return 1;
}

/**
 * contain_swap_put - Put the armed swap's stand-in where the place was: a link to the target, or an empty
 * folder of the user's own when the target is "@folder" (a place swapped for another real folder, which a
 * mount accepts and only the sandbox's first process can tell from the one that was judged).
 * @place: the name, free now.  Return: 1 when it was made.
 */
static int contain_swap_put(const char *place)
{
 if (strcmp(contain_swap_target, CONTAIN_SWAP_FOLDER) == 0)
  return mkdir(place, CONTAIN_SWAP_FOLDER_MODE) == 0;
 return symlink(contain_swap_target, place) == 0;
}

/**
 * contain_swap_seam - Replace the armed place by a link when the start reaches the armed point.
 * @point: where the start is.
 *
 * A test of the pin needs the swap a racing program makes, at an exact moment: the place is renamed
 * aside and a link to the target stands at its name.  It fires once, and only in a test run.  The place
 * "@scratch" is the editor-made scratch folder of the start (@scratch), whose path no test can know.
 */
static void contain_swap_seam(int point, const char *profile, const char *scratch)
{
 char aside[WPE_PATH_SIZE + 8];
 const char *place = contain_swap_place;

 if (!wpe_test_seams_on())
  return;
 if (contain_swap_at != point && !contain_swap_env_take(point, profile))
  return;
 contain_swap_at = 0;
 if (strcmp(place, CONTAIN_SWAP_SCRATCH) == 0)
  place = scratch;
 if (!place[0] || WPE_FMT_WHOLE(aside, "%s.aside", place) != WPE_FMT_OK)
  return;
 if (rename(place, aside) != 0)
  return;
 if (!contain_swap_put(place))
  rename(aside, place);
}

/** contain_pin_listed - Is a pin of @path already taken? */
static int contain_pin_listed(const WpeContainView *v, const char *path)
{
 const char *kept;
 size_t i;

 for (i = 0; i < v->pins.n; i++) {
  kept = wpe_pin_entry_path(v->pins.v[i]);
  if (kept && strcmp(kept, path) == 0)
   return 1;
 }
 return 0;
}

/**
 * contain_pin_refuse - Refuse the view because @path is not the folder that was planned.
 * @v: the view; @path: the place.
 *
 * What the user gets: one sentence that names the folder and says what to do next, never a view
 * that shows something else at that place.
 */
static void contain_pin_refuse(WpeContainView *v, const char *path)
{
 contain_host_refuse(v, path, CONTAIN_WHY_PLACE_CHANGED, CONTAIN_KEY_VIEW);
 WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_CHANGED_FMT, path);
}

/* The sentence for a view of more places than the helper's word can number. */
#define CONTAIN_WHY_PLACES_MANY "shows more folders than the sandbox can check"
#define CONTAIN_SAY_PLACES_MANY \
 "[AI] not started: the command would be shown more folders than the sandbox can check. " \
 "List fewer folders to read or write."

/* The most places a view may have: what the helper's word can number.  A unit test lowers it
   (wpe_contain_test_pins_max) so the row does not need sixty-five thousand folders. */
static size_t contain_pins_max = WPE_CONTAIN_SAME_MAX;

/** wpe_contain_test_pins_max - Lower the most places a view may have, or restore the real limit with 0. */
void wpe_contain_test_pins_max(size_t most)
{
 contain_pins_max = most ? most : WPE_CONTAIN_SAME_MAX;
}

/**
 * contain_pin_refuse_many - Refuse the view: it has more places than the helper's channel can number.
 * @v: the view.
 *
 * What the user gets: a view is never run with places the sandbox cannot check; one sentence says
 * what to do (list fewer folders).
 */
static void contain_pin_refuse_many(WpeContainView *v)
{
 contain_host_refuse(v, "", CONTAIN_WHY_PLACES_MANY, CONTAIN_KEY_VIEW);
 WPE_FMT_SHOWN(v->refused_say, "%s", CONTAIN_SAY_PLACES_MANY);
}

/**
 * contain_pin_one - Keep the identity of one place, once for each path.
 * @v: the view; @path: the place as it will be bound.
 *
 * The entry names the place by the very path the vector binds, and the identity is of what the walk
 * found there.  The helper walks that same path inside the sandbox, where it is the mount bubblewrap
 * made (a system link such as /bin is bound as a folder at /bin), so it compares what was mounted.
 * The path is never read a second time to name the entry: a program that swapped the place between
 * the walk and a second reading could make the entry name another folder, which it had moved there
 * with the planned identity, and the helper would then compare that folder while bubblewrap bound the
 * link's target at the planned path.
 * Return: CONTAIN_PIN_OK, CONTAIN_PIN_CHANGED (the view carries the refusal) or CONTAIN_PIN_MEMORY.
 */
static int contain_pin_one(WpeContainView *v, const char *path);

/**
 * contain_pin_as - Keep the identity of @from as the one the sandbox must show at @path.
 * @v: the view; @path: the name the helper looks at inside the sandbox; @from: the host place whose identity
 * that name must have there (the same as @path for a place bound at its own name).
 * Return: as contain_pin_one.
 */
static int contain_pin_as(WpeContainView *v, const char *path, const char *from)
{
 char entry[WPE_PATH_SIZE + 2 * WPE_FMT_DIGITS(unsigned long long) + 4];
 unsigned long long dev, ino;

 if (contain_pin_listed(v, path))
  return CONTAIN_PIN_OK;
 if (v->pins.n >= contain_pins_max) {
  contain_pin_refuse_many(v);
  return CONTAIN_PIN_CHANGED;
 }
 if (wpe_pin_id(from, &dev, &ino) != 0) {
  if (errno == ENOMEM)
   return CONTAIN_PIN_MEMORY;
  contain_pin_refuse(v, from);
  return CONTAIN_PIN_CHANGED;
 }
 if (WPE_FMT_WHOLE(entry, "%llu:%llu:%s", dev, ino, path) != WPE_FMT_OK) {
  contain_pin_refuse(v, path);
  return CONTAIN_PIN_CHANGED;
 }
 return wpe_contain_list_add(&v->pins, entry) == 0 ? CONTAIN_PIN_OK : CONTAIN_PIN_MEMORY;
}

/** contain_pin_one - See above: a place that is shown at its own name. */
static int contain_pin_one(WpeContainView *v, const char *path)
{
 return contain_pin_as(v, path, path);
}

/**
 * contain_pin_swaps - Pin each swapped folder: its source's identity is the one its target must show.
 * @v: the view.  Return: as contain_pin_one, the first that is not OK.
 *
 * What the user gets: a source that is swapped for a link between the check and the start refuses the start,
 * as a --rw folder does, so what was judged is what is shown.
 */
static int contain_pin_swaps(WpeContainView *v)
{
 size_t i;
 int rc = CONTAIN_PIN_OK;

 for (i = 0; i < v->swap_src.n && i < v->swap_dst.n && rc == CONTAIN_PIN_OK; i++)
  rc = contain_pin_as(v, v->swap_dst.v[i], v->swap_src.v[i]);
 return rc;
}

/**
 * contain_pin_sinks - Pin each discarded file: it is the file that was judged now, and it shows the null device.
 * @v: the view.  Return: as contain_pin_one, the first that is not OK.
 *
 * The identity the helper must find at the file's name is the null device's; the file itself must be, here and
 * now, the plain file that was judged (no link): a link there would take the bind to its target.
 */
static int contain_pin_sinks(WpeContainView *v)
{
 unsigned long long dev, ino;
 size_t i;
 int rc = CONTAIN_PIN_OK;

 for (i = 0; i < v->sinks.n && rc == CONTAIN_PIN_OK; i++) {
  if (wpe_pin_id(v->sinks.v[i], &dev, &ino) != 0) {
   if (errno == ENOMEM)
    return CONTAIN_PIN_MEMORY;
   contain_pin_refuse(v, v->sinks.v[i]);
   return CONTAIN_PIN_CHANGED;
  }
  rc = contain_pin_as(v, v->sinks.v[i], CONTAIN_NULL_DEVICE);
 }
 return rc;
}

/** contain_pin_list - Pin each place of @l.  Return: as contain_pin_one, the first that is not OK. */
static int contain_pin_list(WpeContainView *v, const WpeContainList *l)
{
 size_t i;
 int rc = CONTAIN_PIN_OK;

 for (i = 0; i < l->n && rc == CONTAIN_PIN_OK; i++)
  rc = contain_pin_one(v, l->v[i]);
 return rc;
}

/**
 * contain_pin_chains - Pin the folders on the way to a nested place, which the bind vector binds onto themselves.
 * @v: the view.  Return: as contain_pin_one, the first that is not OK.
 */
static int contain_pin_chains(WpeContainView *v)
{
 WpeContainList chains = { NULL, 0, 0 };
 int rc;

 if (wpe_contain_view_chains(v, &chains) != 0) {
  wpe_contain_list_free(&chains);
  return CONTAIN_PIN_MEMORY;
 }
 rc = contain_pin_list(v, &chains);
 wpe_contain_list_free(&chains);
 return rc;
}

/* The sentence for an overlay start that cannot be watched: nothing is run unwatched. */
#define CONTAIN_WHY_NO_WATCH "has an overlay whose way the editor cannot watch"
#define CONTAIN_TRACE_HOLD_GO    "contain hold go: nothing on the way to an overlay changed"
#define CONTAIN_TRACE_HOLD_ABORT "contain hold abort: the way to an overlay changed"
#define CONTAIN_TRACE_HOLD_RELEASED "contain hold released: the start was ended before its helper was ready"
#define CONTAIN_SAY_NO_WATCH_FMT \
 "[AI] not started: the editor cannot watch the way to %s (%s), and an overlay is never run unwatched. " \
 "Close some programs or raise the system's inotify limits, then start it again."

/**
 * contain_hold_open - Watch the way to each overlay's lower folder, before any place is pinned.
 * @v: the view.
 *
 * What the user gets: a folder that is swapped for a link on the way to an overlay's lower folder
 * while the sandbox is made cannot make the overlay show another folder (the home, unmasked): the
 * start is held until the helper is ready, the editor reads the watch, and a start that saw any
 * change of the way is ended with the folder named.  Only a view of the namespace step with a helper
 * and an overlay holds (the floor shows no overlay).  A view that cannot be watched is refused, but for
 * the build tools' caches, which can be shown without a layer: a command that needs none of them runs.
 * A view has overlays (git's) or caches (a command's), never both.  Return: 0, or -1 out of memory.
 */
static int contain_hold_open(WpeContainView *v)
{
 const WpeContainList *lowers = v->overlays.n ? &v->overlays : &v->caches;
 char why[WPE_HOLD_WHY_MAX], line[sizeof CONTAIN_TRACE_CACHE_NO_WATCH + WPE_HOLD_WHY_MAX];

 if (v->lock == WPE_CONTAIN_LOCK_HOST || !v->helper || !v->helper[0] || lowers->n == 0)
  return 0;
 wpe_hold_close(v->hold);
 v->hold = wpe_hold_open((const char *const *)lowers->v, lowers->n, why, sizeof why);
 if (v->hold)
  return 0;
 if (!v->overlays.n) {
  if (WPE_FMT_SHOWN(line, "%s%s", CONTAIN_TRACE_CACHE_NO_WATCH, why) == WPE_FMT_OK)
   wpe_child_trace_note(line);
  return contain_caches_flatten(v, 1);
 }
 contain_host_refuse(v, v->overlays.v[0], CONTAIN_WHY_NO_WATCH, CONTAIN_KEY_VIEW);
 WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_NO_WATCH_FMT, v->overlays.v[0], why);
 return 0;
}

/**
 * wpe_contain_hold_look - The held start's last look: may the command go?
 * @ud: the hold's handle (a WpeContainHold *), which the start took out of the plan's slot;
 * @place: NULL when the editor ended the start before its helper was ready (the watch is only let go);
 * else receives "0:0:<folder>" of the lower whose way changed, as a plan's entry, so the sentence
 * names it; @n: its room.
 * Return: 1 for go, 0 to end the start.
 *
 * Called once by the owner of the child from the loop, when the helper is ready (or the start is over
 * before that); the watch is let go here, so a start never leaves one behind.  A hold taken over by
 * a newer start never says go.
 */
int wpe_contain_hold_look(void *ud, char *place, size_t n)
{
 WpeContainHold *handle = ud;
 char lower[WPE_PATH_SIZE];
 int go;

 if (!handle)
  return 0;
 if (!place) {                          /* the start was ended by the editor: no verdict, only let go */
  wpe_hold_close(handle);
  wpe_child_trace_note(CONTAIN_TRACE_HOLD_RELEASED);
  return 0;
 }
 go = wpe_hold_check(handle, lower, sizeof lower);
 wpe_hold_close(handle);
 wpe_child_trace_note(go ? CONTAIN_TRACE_HOLD_GO : CONTAIN_TRACE_HOLD_ABORT);
 if (!go && n && lower[0])              /* no folder is named when only the events were lost: the words say so */
  (void)wpe_fmt_shown(place, n, "0:0:%s", lower);
 return go;
}

/**
 * contain_view_pin - Keep the identity of every place the host's tree gives the sandbox.
 * @v: the view, complete and checked.
 * Return: 0 (the view is made, and carries its refusal when a place is not what was planned), or -1
 * out of memory.
 *
 * What the user gets: a program that swaps a folder for a link while a command is being planned
 * cannot make the sandbox show another folder; the start is refused with the folder named.  The
 * places are the lists the bind vector reads (system, the workspace, grants, the other writable and
 * read-only places, sockets), the folders on the way to nested places (wpe_contain_view_chains) and
 * the helper's own file.  The pins are in that order, once for each
 * path: the helper and the plan number them the same way.
 */
static int contain_view_pin(WpeContainView *v)
{
 const WpeContainList *lists[] = { &v->system, &v->roots, &v->grants, &v->rw, &v->ro, &v->sockets };
 size_t i;
 int rc = CONTAIN_PIN_OK;

 if (!WPE_PIN_AVAILABLE || v->refused_why)
  return 0;
 if (contain_hold_open(v) != 0)        /* before anything is pinned: a change from here on is seen */
  return -1;
 if (v->refused_why)
  return 0;
 contain_swap_seam(WPE_CONTAIN_SWAP_BEFORE_PIN, v->profile_name, v->scratch);
 for (i = 0; i < sizeof lists / sizeof *lists && rc == CONTAIN_PIN_OK; i++)
  rc = contain_pin_list(v, lists[i]);
 if (rc == CONTAIN_PIN_OK)
  rc = contain_pin_swaps(v);
 if (rc == CONTAIN_PIN_OK)
  rc = contain_pin_sinks(v);
 if (rc == CONTAIN_PIN_OK)
  rc = contain_pin_chains(v);
 if (rc == CONTAIN_PIN_OK && v->helper && v->helper[0])
  rc = contain_pin_one(v, v->helper);
 if (rc == CONTAIN_PIN_OK && v->hosted_check && v->hosted_check[0])
  rc = contain_pin_one(v, v->hosted_check);
 return rc == CONTAIN_PIN_MEMORY ? -1 : 0;
}

/**
 * contain_pin_if_there - Pin @path when it exists; a place that is not there has nothing to compare.
 * @v: the view; @path: the place.  Return: as contain_pin_one.
 *
 * What the user gets: a system without one of the few device files (a container's /dev) still starts,
 * as it did before; the helper skips a place that is not there when it makes its rules.
 */
static int contain_pin_if_there(WpeContainView *v, const char *path)
{
 struct stat st;

 if (lstat(path, &st) != 0 && errno == ENOENT)
  return CONTAIN_PIN_OK;
 return contain_pin_one(v, path);
}

/**
 * contain_pin_floor - Pin the places only the step without bubblewrap gives the helper to grant.
 * @v: the view of the helper alone, its scratch folder made.
 * Return: as contain_pin_one, the first that is not OK.
 *
 * What the user gets: the command's own scratch folder, the few device files and /proc are checked
 * like every other place of the view: the helper compares them before it makes any rule and makes the
 * rule on the descriptor it compared, so a program that swaps one of them for a link in between is
 * refused, with the place named.  The folders of the view's lists are pinned by contain_view_pin.
 */
static int contain_pin_floor(WpeContainView *v)
{
 int i, rc = CONTAIN_PIN_OK;

 if (!WPE_PIN_AVAILABLE || v->refused_why)
  return CONTAIN_PIN_OK;
 if (v->scratch[0])
  rc = contain_pin_if_there(v, v->scratch);
 for (i = 0; rc == CONTAIN_PIN_OK && contain_lock_devices[i]; i++)
  rc = contain_pin_if_there(v, contain_lock_devices[i]);
 if (rc == CONTAIN_PIN_OK)
  rc = contain_pin_if_there(v, CONTAIN_LOCK_PROC);
 return rc;
}

/**
 * contain_view_helper_refused - Refuse a view whose helper this session cannot run.
 * @v: the view, begun; @p: the profile; @sys: what the system gives.
 * Return: 1 when the view is refused and carries the sentence, 0 when the start goes on.
 *
 * What the user gets: a helper that lies where a command can write it is copied for the session, and a
 * copy that cannot be run stops every start with a sentence that names the helper and the copy.  The
 * file a command can write is never run instead: that is the checker a command could have replaced.  A
 * profile that wants no file view, and an engine whose files are the host's, never had a helper and are
 * not refused here.
 */
static int contain_view_helper_refused(WpeContainView *v, const WpeContainProfile *p,
                                       const WpeContainSystem *sys)
{
 if (!sys->helper_refusal[0] || p->view == WPE_CONTAIN_VIEW_NONE || p->view == WPE_CONTAIN_VIEW_HOST)
  return 0;
 contain_host_refuse(v, "", CONTAIN_WHY_HELPER_COPY, CONTAIN_KEY_VIEW);
 WPE_FMT_SHOWN(v->refused_say, "%s", sys->helper_refusal);
 return 1;
}

/* Said once when git cannot be run from the front's place, with the file it is. */
#define CONTAIN_GIT_FRONT_NOT_FMT \
 "[AI] %s does not run from another place, so the session is given it as it is: git works, and a change " \
 "of the repository's settings is refused."

static void contain_notes_add(const char *line, void *data);

/**
 * contain_front_starts - Does the git at @git run from where the front finds it?
 * @bwrap: the wrapper; @front: the program shown in git's place; @git: the file `git` leads to; @path: the
 * session's PATH, which a shim of the user's searches for the git behind it; @own: receives the folder git
 * names as its own, "" when it names none.
 * Return: 1 when `git --exec-path` through the front ends well.
 *
 * What the user gets: the front never breaks git.  One that finds its files beside itself (a relocatable
 * build), or a shim that takes its own folder off PATH and would then find the front again, is left as it is.
 */
static int contain_front_starts(const char *bwrap, const char *front, const char *git, const char *path,
                                char own[WPE_PATH_SIZE])
{
 char *program[3] = { (char *)git, (char *)"--exec-path", NULL };
 char *env[2] = { wpe_fmt_dup("PATH=%s", path), NULL };
 char folder[WPE_PATH_SIZE], out[CONTAIN_PROBE_OUT];
 WpeContainView v;
 WpeChildContain c;
 char **argv = NULL, *slash;
 int status = 0, ran;

 own[0] = '\0';
 memset(&v, 0, sizeof v);
 v.bwrap = bwrap;
 v.host_files = 1;
 v.net = WPE_CONTAIN_NET_OFF;
 v.streams = WPE_CONTAIN_STREAMS_OUT;
 if (wpe_path_copy(v.git_over, sizeof v.git_over, git) == 0 &&
     wpe_path_copy(v.git_front, sizeof v.git_front, front) == 0 &&
     wpe_path_copy(folder, sizeof folder, git) == 0 && (slash = strrchr(folder, '/')) != NULL) {
  *slash = '\0';
  if (contain_list_add_existing(&v.ro, folder) == 0)      /* shown also where the folder is an emptied one */
   argv = wpe_contain_ns_argv(&v, program);
 }
 wpe_contain_view_free(&v);
 if (!argv || !env[0]) {
  wpe_contain_env_free(argv);
  free(env[0]);
  return 0;
 }
 memset(&c, 0, sizeof c);
 c.name = wpe_contain_probe.name;
 c.prog = bwrap;
 c.envp = env;
 c.argv = argv;
 c.core_zero = 1;
 c.words_apart = 1;
 ran = wpe_child_probe_contained(&c, argv, out, sizeof out, CONTAIN_PROBE_MS, &status, "git through its front");
 wpe_contain_env_free(argv);
 free(env[0]);
 if (!wpe_capture_succeeded(ran, status))
  return 0;
 out[strcspn(out, "\n")] = '\0';
 if (out[0] == '/' && wpe_path_copy(own, WPE_PATH_SIZE, out) != 0)
  own[0] = '\0';
 return 1;
}

/**
 * contain_git_inner - The second file of the git at @git in @own, the folder git names as its own.
 * @inner: receives it, "" when there is none to show the front over.
 *
 * What the user gets: git puts that folder first on the PATH of all it starts, so an alias of the shell, a hook
 * or `git flow init` finds this file and not the first one; without the front there their settings are refused.
 * A file that is not the same program is left alone: @git may be a wrapper of the user's that starts it.
 */
static void contain_git_inner(const char *git, const char *own, char inner[WPE_PATH_SIZE])
{
 char path[WPE_PATH_SIZE];
 struct stat outer, second;

 inner[0] = '\0';
 if (!own[0] || wpe_path_join(path, sizeof path, own, "git") != 0 || !realpath(path, inner) ||
     strcmp(inner, git) == 0 || stat(git, &outer) != 0 || stat(inner, &second) != 0 ||
     outer.st_size != second.st_size)
  inner[0] = '\0';
}

/**
 * contain_view_git_front - Name the git the session finds, and the front to show in its place.
 * @v: the view of a hosted session; @path: the PATH its engine is given.
 *
 * Left as git is where there is no helper, no git, one inside the workspace, or one that does not run
 * from the front's place; the last is said once.
 */
static void contain_view_git_front(WpeContainView *v, const char *path)
{
 static char tried[WPE_PATH_SIZE], own[WPE_PATH_SIZE];
 static int starts;
 char git[WPE_PATH_SIZE], said[WPE_PATH_SIZE + sizeof CONTAIN_GIT_FRONT_NOT_FMT], *found;

 if (!v->hosted_check || !v->bwrap || !path || !(found = wpe_contain_resolve("git", path)))
  return;
 if (!realpath(found, git) || contain_under_any(&v->roots, git))
  git[0] = '\0';
 free(found);
 if (!git[0])
  return;
 if (strcmp(tried, git) != 0) {
  starts = contain_front_starts(v->bwrap, v->hosted_check, git, path, own);
  if (wpe_path_copy(tried, sizeof tried, git) != 0)
   tried[0] = '\0';
  if (!starts) {
   WPE_FMT_SHOWN(said, CONTAIN_GIT_FRONT_NOT_FMT, git);
   contain_notes_add(said, NULL);
  }
 }
 if (!starts || wpe_path_copy(v->git_front, sizeof v->git_front, v->hosted_check) != 0 ||
     wpe_path_copy(v->git_over, sizeof v->git_over, git) != 0)
  v->git_over[0] = '\0';
 contain_git_inner(git, own, v->git_inner);
 if (contain_under_any(&v->roots, v->git_inner) || (v->home[0] && contain_inside(v->git_inner, v->home)))
  v->git_inner[0] = '\0';          /* where the session may write, or may not see its folder */
}

/**
 * contain_view_make - What a profile's command is shown on this system.
 * @v: receives the view (free it with wpe_contain_view_free); @p: the profile;
 * @sys: what the system gives; @spec: the start; @in: the program as resolved and the PATH the
 * child is given (the host view asks for their folders; NULL for none).
 * Return: 0, or -1 out of memory.
 */
static int contain_view_make(WpeContainView *v, const WpeContainProfile *p,
                             const WpeContainSystem *sys, const WpeChildSpec *spec,
                             const WpeContainNamesIn *in)
{
 int made;

 contain_view_begin(v, p, sys, spec);
 if (contain_view_helper_refused(v, p, sys))
  return 0;
 if (p->view == WPE_CONTAIN_VIEW_HOST) {
  made = contain_view_host_files(v, p, spec, in);
  if (!made && p->git_front && !v->refused_why) {
   contain_view_git_front(v, in ? in->path : NULL);
   if (v->git_over[0] && wpe_path_copy(v->git_door, sizeof v->git_door, contain_git_door) != 0)
    v->git_door[0] = '\0';
  }
  return made ? made : contain_view_pin(v);
 }
 contain_view_lock(v, p, sys);
 if (contain_view_home(v) || contain_view_system(v) || contain_roots_make(v, spec) || contain_grants_make(v) ||
     contain_user_reads_make(v) ||
     contain_lane_places(v) || contain_toolchains_make(v, getenv("PATH")) ||
     contain_build_caches_make(v, p) ||
     contain_git_protect_make(v, p) || contain_view_git_below(v, p, spec->cwd, in ? in->path : NULL) ||
     contain_profile_places(v, p, spec) || contain_home_hold(v, p) || contain_view_cover(v, p))
  return -1;
 made = contain_links_make(v, spec);
 made = made ? made : contain_view_verify(v, p);
 return made ? made : contain_view_pin(v);
}

/** wpe_contain_test_view_make - contain_view_make for the unit tests of the names. */
int wpe_contain_test_view_make(WpeContainView *v, const WpeContainProfile *p, const WpeContainSystem *sys,
                               const WpeChildSpec *spec, const WpeContainNamesIn *in)
{
 return contain_view_make(v, p, sys, spec, in);
}

/** wpe_contain_test_view_pin - contain_view_pin for the unit tests (a view the test added places to by hand). */
int wpe_contain_test_view_pin(WpeContainView *v)
{
 return contain_view_pin(v);
}

/** wpe_contain_test_name_ask - contain_name_ask for the unit tests (ask without laying). */
int wpe_contain_test_name_ask(WpeContainView *v, const char *raw, WpeContainNameHow how, const char *key)
{
 return contain_name_ask(v, raw, how, key);
}

/** wpe_contain_test_names_lay - contain_names_lay and the owner's check, for the unit tests. */
int wpe_contain_test_names_lay(WpeContainView *v)
{
 return contain_names_lay(v) ? -1 : contain_check_names(v);
}

/** wpe_contain_test_check_names - contain_check_names for the unit tests: 0, or -1 when the view is not safe. */
int wpe_contain_test_check_names(WpeContainView *v)
{
 return contain_check_names(v);
}

/** wpe_contain_test_view_verify - contain_view_host_verify for the unit tests: 1 when the view was refused. */
int wpe_contain_test_view_verify(WpeContainView *v)
{
 return contain_view_host_verify(v, 1);
}

/** wpe_contain_test_view_verified - contain_view_verify for the unit tests: 0 (made, refused or not), or -1 out of memory. */
int wpe_contain_test_view_verified(WpeContainView *v, const WpeContainProfile *p)
{
 return contain_view_verify(v, p);
}

/** wpe_contain_test_name_why_not - contain_name_why_not for the unit tests. */
const char *wpe_contain_test_name_why_not(WpeContainView *v, const char *real, WpeContainNameHow how)
{
 return contain_name_why_not(v, real, how);
}

/** wpe_contain_test_masks_make - contain_masks_make for the unit tests. */
int wpe_contain_test_masks_make(WpeContainView *v, const WpeContainProfile *p)
{
 return contain_masks_make(v, p);
}

/** wpe_contain_test_reach_table - See we_contain.h. */
int wpe_contain_test_reach_table(const char *table, const char *place, int id, WpeContainView *v)
{
 ContainMounts t;
 int rc;

 rc = contain_mounts_read(table, NULL, &t, v->reach_failed, sizeof v->reach_failed);
 if (rc)
  return -1;
 rc = contain_reach_scan(v, &t, place, id, 0);
 contain_mounts_free(&t);
 return rc || v->reach_failed[0] ? -1 : 0;
}

/** wpe_contain_test_reach_parts - See we_contain.h. */
int wpe_contain_test_reach_parts(const char *table, const char *home, int home_id, WpeContainView *v)
{
 ContainMounts t;
 int rc = 0;

 contain_path_set(v->home, sizeof v->home, home);
 if (contain_mounts_read(table, NULL, &t, v->reach_failed, sizeof v->reach_failed))
  return -1;
 if (home_id >= 0)
  rc = contain_reach_scan(v, &t, home, home_id, 0);
 if (rc == 0)
  rc = contain_reach_parts(v, &t, 0);
 contain_mounts_free(&t);
 return rc || v->reach_failed[0] ? -1 : 0;
}

/** wpe_contain_test_reach_unreadable - See we_contain.h: a stream that cannot be read (a folder) is a failure. */
int wpe_contain_test_reach_unreadable(WpeContainView *v)
{
 ContainMounts t;
 FILE *fp = fopen("/", "r");
 int rc;

 if (!fp)
  return -1;
 rc = contain_mounts_read(NULL, fp, &t, v->reach_failed, sizeof v->reach_failed);
 fclose(fp);
 return rc ? -1 : 0;
}

/** wpe_contain_test_mounts_text - See we_contain.h. */
void wpe_contain_test_mounts_text(const char *text)
{
 contain_mounts_text = text;
}

/** wpe_contain_test_mounts_file - See we_contain.h. */
void wpe_contain_test_mounts_file(const char *path)
{
 contain_mounts_file = path;
}

/** wpe_contain_test_mount_reads - See we_contain.h. */
unsigned wpe_contain_test_mount_reads(void)
{
 return contain_mount_reads;
}

/** wpe_contain_test_mount_reads_reset - See we_contain.h. */
void wpe_contain_test_mount_reads_reset(void)
{
 contain_mount_reads = 0;
}

/** wpe_contain_test_reach_add - See we_contain.h. */
int wpe_contain_test_reach_add(WpeContainView *v, const char *place, const char *other, const char *first, int by_text)
{
 return contain_reach_push(v, other, first, place, by_text);
}

/** wpe_contain_test_hidden_make - See we_contain.h. */
int wpe_contain_test_hidden_make(WpeContainView *v)
{
 return contain_hidden_make(v);
}

/** wpe_contain_test_cover_reach - See we_contain.h. */
int wpe_contain_test_cover_reach(WpeContainView *v)
{
 return contain_cover_reach(v);
}

/** wpe_contain_test_hidden_why - See we_contain.h. */
const char *wpe_contain_test_hidden_why(const WpeContainView *v, const char *real, char *first, size_t n)
{
 const char *why = contain_hidden_why(v, real);

 if (why && strcmp(why, CONTAIN_WHY_PLACE_SECOND) == 0)
  contain_path_set(first, n, contain_hit.first);
 else if (why)
  contain_path_set(first, n, contain_hit.other);
 return why;
}

/** wpe_contain_test_credential_listed - See we_contain.h. */
int wpe_contain_test_credential_listed(WpeContainView *v, const char *real)
{
 return contain_credential_listed_note(v, real);
}

/** wpe_contain_test_gate_counts - How many times the place gate read its homes and bases, and judged a PATH link's folder. */
void wpe_contain_test_gate_counts(unsigned *lookups, unsigned *calls)
{
 *lookups = contain_gate_lookups;
 *calls = contain_gate_calls;
}

/** wpe_contain_test_gate_counts_reset - Start the two counts again. */
void wpe_contain_test_gate_counts_reset(void)
{
 contain_gate_lookups = 0;
 contain_gate_calls = 0;
}

/** wpe_contain_test_path_folder_add - contain_path_folder_add for the unit tests (a PATH folder and its links). */
int wpe_contain_test_path_folder_add(WpeContainView *v, const char *folder)
{
 return contain_path_folder_add(v, folder);
}

/** contain_inside_named - Does @path lie at or in a place of @names below the folder @base, there or not? */
static int contain_inside_named(const char *path, const char *base, const char *const *names)
{
 char real[WPE_PATH_SIZE], place[WPE_PATH_SIZE];
 int i;

 if (!base[0] || !realpath(base, real))
  return 0;
 for (i = 0; names[i]; i++)
  if (wpe_path_join(place, sizeof place, real, names[i]) == 0 && contain_inside(path, place))
   return 1;
 return 0;
}

/**
 * contain_credentials_to_be - Would @path, once it is made, lie in a place credentials are kept in?
 * @home: the home at its real path, or "".
 *
 * What the user gets: a first key or login file is judged as the second one is, also while its folder
 * (~/.ssh, ~/.aws) is not there yet.  Only a path inside such a place counts, never a folder above one.
 */
static int contain_credentials_to_be(const char *home, const char *path)
{
 char cfg[WPE_PATH_SIZE], name[WPE_PATH_SIZE], *end;

 if (contain_inside_named(path, home, contain_mask_home))
  return 1;
 if (contain_config_home(cfg, sizeof cfg) && contain_inside_named(path, cfg, contain_mask_config))
  return 1;
 if (contain_config_default(home, cfg, sizeof cfg) && contain_inside_named(path, cfg, contain_mask_config))
  return 1;
 if (!home[0] || strcmp(path, home) == 0 || !contain_inside(path, home) ||
     wpe_path_copy(name, sizeof name, path + strlen(home) + 1) != 0)
  return 0;
 end = strchr(name, '/');
 if (end)
  *end = '\0';
 return contain_mask_by_name(name);
}

/**
 * wpe_contain_holds_credentials - Is @path a place the sandbox hides as a credential, inside one, or a folder that holds one?
 * @path: a real path; what it names need not be there.
 * Return: 1 when it is.  The same list as the masks, so what a command never sees is never opened for good to a read.
 */
int wpe_contain_holds_credentials(const char *path)
{
 WpeContainView v;
 char home[WPE_PATH_SIZE];
 int hit;

 memset(&v, 0, sizeof v);
 contain_home_real(home, sizeof home);
 hit = contain_mask_hit(&v, home, path, NULL);
 wpe_contain_view_free(&v);
 return hit || contain_credentials_to_be(home, path);
}

/** wpe_contain_test_mask_home - The credential places below a home, as the masks hide them (NULL ended). */
const char *const *wpe_contain_test_mask_home(void)
{
 return contain_mask_home;
}

/** wpe_contain_test_mask_config - The credential places below the configuration folder (NULL ended). */
const char *const *wpe_contain_test_mask_config(void)
{
 return contain_mask_config;
}

/** wpe_contain_test_lay_link - contain_name_lay_link for the unit tests. */
int wpe_contain_test_lay_link(WpeContainView *v, const char *spot, const char *target)
{
 return contain_name_lay_link(v, spot, target);
}


/**
 * contain_place_why_not - The one place gate: may a folder be shown as a place of a view?
 * @v: the view (its home and workspace); @place: the folder; @shown: 1 for a place the command is
 * granted (read-only, read-write or the workspace), 0 for a socket, which only has to be itself.
 * Return: NULL when it may, else the words that say why not (CONTAIN_WHY_PLACE_*).
 *
 * What the user gets: AIContainRead, AIHostRead and AIHostWrite refuse "/", a folder above the home,
 * and a link, by the same rule.  The home itself is shown with its credential places masked
 * (contain_name_why_place), so a grant never shows what the masks hide.
 */
static const char *contain_place_why_not(const WpeContainView *v, const char *place, int shown)
{
 struct stat st;
 const char *why = shown ? contain_name_why_place(v, place) : NULL;

 if (why)
  return why;
 if (lstat(place, &st) == 0 && S_ISLNK(st.st_mode))
  return CONTAIN_WHY_PLACE_LINK;     /* bwrap cannot bind over a link: it must be the place itself */
 return NULL;
}

/** contain_check_place_names - No place is "/" or the home or above it, and no bind destination is a link. */
static int contain_check_place_names(const WpeContainView *v)
{
 const WpeContainList *lists[5] = { &v->ro, &v->rw, &v->grants, &v->roots, &v->sockets };
 size_t i, k;

 for (i = 0; i < 5; i++)
  for (k = 0; k < lists[i]->n; k++)
   if (contain_place_why_not(v, lists[i]->v[k], i < 3))
    return -1;
 return 0;
}

/** contain_check_one_name - Is the identity of @path new among the @n places already looked at? */
static int contain_check_one_name(const char *path, struct stat *ids, size_t n)
{
 struct stat st;
 size_t i;

 if (stat(path, &st) != 0)
  return 0;
 for (i = 0; i < n; i++)
  if (ids[i].st_dev == st.st_dev && ids[i].st_ino == st.st_ino)
   return -1;
 ids[n] = st;
 return 1;
}

/** contain_seen_before - Is the path at @lists[@i]->v[@k] spelled the same earlier in the lists? */
static int contain_seen_before(const WpeContainList *const *lists, size_t i, size_t k)
{
 size_t a, b;

 for (a = 0; a <= i; a++)
  for (b = 0; b < (a == i ? k : lists[a]->n); b++)
   if (strcmp(lists[a]->v[b], lists[i]->v[k]) == 0)
    return 1;
 return 0;
}

/* What a check of the view answers besides 0 (the view is safe) and -1 (it is not): the check could not be made. */
#define CONTAIN_CHECK_MEMORY (-2)

/** contain_check_once - No two bound paths are the same folder or file under two names. Return: 0, -1, or CONTAIN_CHECK_MEMORY. */
static int contain_check_once(const WpeContainView *v)
{
 const WpeContainList *lists[4] = { &v->roots, &v->grants, &v->rw, &v->ro };
 size_t total = v->roots.n + v->grants.n + v->rw.n + v->ro.n, n = 0, i, k;
 struct stat *ids = calloc(total ? total : 1, sizeof *ids);
 int rc = 0, got;

 if (!ids)
  return CONTAIN_CHECK_MEMORY;
 for (i = 0; i < 4 && rc == 0; i++)
  for (k = 0; k < lists[i]->n && rc == 0; k++) {
   if (contain_seen_before(lists, i, k))
    continue;                    /* the same string twice is one bind (the read-only one wins) */
   got = contain_check_one_name(lists[i]->v[k], ids, n);
   if (got < 0)
    rc = -1;
   else
    n += (size_t)got;
  }
 free(ids);
 return rc;
}

/** contain_check_masks_bound - Every mask lies inside something that is bound. */
static int contain_check_masks_bound(const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->mask_dirs.n; i++)
  if (!contain_bound_any(v, v->mask_dirs.v[i]))
   return -1;
 for (i = 0; i < v->mask_files.n; i++)
  if (!contain_bound_any(v, v->mask_files.v[i]))
   return -1;
 return 0;
}

/** contain_check_git_entry - A git folder in the workspace has the form its view allows. */
static int contain_check_git_entry(const WpeContainView *v, const WpeContainProfile *p, const WpeGitEntry *e)
{
 int writable = contain_under_any(&v->rw, e->gitdir) && !contain_under_any(&v->ro, e->gitdir);
 int whole_ro = contain_under_any(&v->ro, e->gitdir);

 if (e->kind == WPE_GIT_LINK)
  return 0;
 if (!p->with_git && writable)
  return -1;                        /* a writable git folder only for a command flagged as git work */
 return writable || whole_ro ? 0 : -1;
}

/** contain_check_git - Every git entry of a workspace has one of the two forms, and the writable one only with the flag. */
static int contain_check_git(const WpeContainView *v, const WpeContainProfile *p)
{
 size_t i, k;
 int rc = 0;

 if (p->view == WPE_CONTAIN_VIEW_GIT)
  return 0;
 for (i = 0; i < v->roots.n && rc == 0; i++) {
  WpeGitScan s;

  if (wpe_git_scan(v->roots.v[i], &s) != 0)
   return CONTAIN_CHECK_MEMORY;
  for (k = 0; k < s.n && rc == 0; k++)
   rc = contain_check_git_entry(v, p, &s.v[k]);
  wpe_git_scan_free(&s);
 }
 return rc;
}

/** contain_root_overlaid - Is a workspace root shown as an overlay (a private layer) in this view? */
static int contain_root_overlaid(const WpeContainView *v, const char *root)
{
 char real[WPE_PATH_SIZE];

 return realpath(root, real) && contain_overlay_has(v, real);
}

#define CONTAIN_ROOM_IN            "in"
#define CONTAIN_ROOM_OUT           "out"

/** contain_is_room_part - Is @path the room's folder named @part (in, out)? */
static int contain_is_room_part(const WpeContainView *v, const char *path, const char *part)
{
 char want[WPE_PATH_SIZE];

 return v->room[0] && wpe_path_join(want, sizeof want, v->room, part) == 0 && strcmp(want, path) == 0;
}

/** contain_writes_only_out - Is the room's out/ all that the view shows writable? */
static int contain_writes_only_out(const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->rw.n; i++)
  if (!contain_is_room_part(v, v->rw.v[i], CONTAIN_ROOM_OUT))
   return 0;
 return 1;
}

/**
 * contain_check_git_form - An editor git's view has the form its profile names.
 * @v: the view; @p: the profile.
 *
 * What the user gets: no git of the editor runs with workspace code and a
 * writable git folder at once.  In every form each workspace root is
 * read-only; in the read form no git folder of the workspace is writable
 * either.  Only the profile's own form sets these (contain_git_place).  With no writable place but the
 * room's own out/ no repository can lie in one, and the folders are not walked for it: a turn starts git a
 * dozen times, and the user's keys wait for each walk of a large project.
 * Return: 0, or -1 so the start is refused.
 */
static int contain_check_git_form(const WpeContainView *v, const WpeContainProfile *p)
{
 size_t i, k;
 int rc = 0, only_out = contain_writes_only_out(v);

 if (p->view != WPE_CONTAIN_VIEW_GIT || p->git_form == WPE_CONTAIN_FORM_NONE)
  return p->view == WPE_CONTAIN_VIEW_GIT ? -1 : 0;      /* a git view with no form is refused */
 for (i = 0; i < v->roots.n; i++) {
  WpeGitScan s;

  if (!contain_under_any(&v->ro, v->roots.v[i]))
   return -1;
  if (p->git_form == WPE_CONTAIN_FORM_HOOKS && !contain_root_overlaid(v, v->roots.v[i]))
   return -1;                     /* the hooks write: only into a layer that is dropped */
  if (p->git_form != WPE_CONTAIN_FORM_READ || only_out)
   continue;
  if (wpe_git_scan(v->roots.v[i], &s) != 0)
   return -1;
  for (k = 0; k < s.n && rc == 0; k++)
   if (s.v[k].kind != WPE_GIT_LINK && contain_under_any(&v->rw, s.v[k].gitdir) &&
       !contain_under_any(&v->ro, s.v[k].gitdir))
    rc = -1;
  wpe_git_scan_free(&s);
 }
 return rc;
}

/* ---- the writable places of a git view: the six refusals ------------------------------- */

#define CONTAIN_WORD_RW_FOREIGN    "git-rw-foreign"      /* 1: a writable place that is not the room's out/ or git's own data */
#define CONTAIN_WORD_ROOM_USED     "git-room-used"       /* 2: a room an earlier start had (or none at all) */
#define CONTAIN_WORD_STORE_RW      "git-store-writable"  /* 3: a store or held room shown, or lying, writable */
#define CONTAIN_WORD_LAYER_PLACE   "git-layer-place"     /* 4: an overlay layer outside layers/ or under a bound place */
#define CONTAIN_WORD_ROOM_PAIR     "git-room-pair"       /* 5: a read-only place of a room inside a writable one, or the reverse */
#define CONTAIN_WORD_HOOKS_INPUT   "git-hooks-input"     /* 6: in the hooks form, a read-only place of the editor's that is not its input */

static const char *contain_refusal_word = "";

/** contain_refuse - Say which check refused the view, and refuse it. */
static int contain_refuse(const char *word)
{
 contain_refusal_word = word;
 return -1;
}

/** wpe_contain_refusal_word - See we_contain.h. */
const char *wpe_contain_refusal_word(void)
{
 return contain_refusal_word;
}

/** contain_rooms_folder_of - The folder that holds the view's room (and the others), or "" . */
static void contain_rooms_folder_of(const WpeContainView *v, char *out, size_t n)
{
 char *slash;

 if (wpe_path_copy(out, n, v->room) != 0 || !(slash = strrchr(out, '/')) || slash == out) {
  out[0] = '\0';
  return;
 }
 *slash = '\0';
}

/** contain_rw_is_git_data - Does @entry lie in a git folder of a workspace root (where git keeps its data)? */
static int contain_rw_is_git_data(const WpeContainView *v, const char *entry)
{
 char top[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; i < v->roots.n; i++)
  if (contain_git_repo_find(v->roots.v[i], top, gitdir, common, sizeof top) &&
      (contain_inside(entry, gitdir) || contain_inside(entry, common)))
   return 1;
 return 0;
}

/** contain_check_rw_places - 1: every writable place is the room's out/ or a git folder's data. */
static int contain_check_rw_places(const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->rw.n; i++)
  if (!contain_is_room_part(v, v->rw.v[i], CONTAIN_ROOM_OUT) && !contain_rw_is_git_data(v, v->rw.v[i]))
   return contain_refuse(CONTAIN_WORD_RW_FOREIGN);
 return 0;
}

/** contain_check_room_unused - 2: the view has a room, and no earlier start was given it. */
static int contain_check_room_unused(const WpeContainView *v)
{
 return v->room[0] && !v->room_used_before ? 0 : contain_refuse(CONTAIN_WORD_ROOM_USED);
}

/** contain_check_rooms_not_writable - 3: no store or held room is writable, or inside, or above, a writable place. */
static int contain_check_rooms_not_writable(const WpeContainView *v)
{
 size_t i, k;

 for (i = 0; i < v->rooms_ro.n; i++)
  for (k = 0; k < v->rw.n; k++)
   if (contain_inside(v->rw.v[k], v->rooms_ro.v[i]) || contain_inside(v->rooms_ro.v[i], v->rw.v[k]))
    return contain_refuse(CONTAIN_WORD_STORE_RW);
 return 0;
}

/** contain_check_layers - 4: every overlay layer is inside the room's layers/ and under no bound place. */
static int contain_check_layers(const WpeContainView *v)
{
 const WpeContainList *both[2] = { &v->overlay_uppers, &v->overlay_works };
 char layers[WPE_PATH_SIZE];
 size_t i, k;

 if (wpe_path_join(layers, sizeof layers, v->room, CONTAIN_ROOM_LAYERS) != 0)
  return contain_refuse(CONTAIN_WORD_LAYER_PLACE);
 for (i = 0; i < 2; i++)
  for (k = 0; k < both[i]->n; k++)
   if (!contain_inside(both[i]->v[k], layers) || contain_under_any(&v->rw, both[i]->v[k]) ||
       contain_under_any(&v->ro, both[i]->v[k]) || contain_under_any(&v->roots, both[i]->v[k]))
    return contain_refuse(CONTAIN_WORD_LAYER_PLACE);
 return 0;
}

/**
 * contain_check_room_pairs - 5: among the places of the rooms folder, none lies inside one of the
 * other mode (the bind that is deeper wins, so such a pair would change what a mode means).
 */
static int contain_check_room_pairs(const WpeContainView *v)
{
 char folder[WPE_PATH_SIZE];
 size_t i, k;

 contain_rooms_folder_of(v, folder, sizeof folder);
 for (i = 0; folder[0] && i < v->rw.n; i++)
  for (k = 0; k < v->ro.n; k++)
   if (contain_inside(v->rw.v[i], folder) && contain_inside(v->ro.v[k], folder) &&
       strcmp(v->rw.v[i], v->ro.v[k]) != 0 &&
       (contain_inside(v->rw.v[i], v->ro.v[k]) || contain_inside(v->ro.v[k], v->rw.v[i])))
    return contain_refuse(CONTAIN_WORD_ROOM_PAIR);
 return 0;
}

/** contain_held_in_is - Is @path the `in/` of one of the held rooms the view was given? */
static int contain_held_in_is(const WpeContainView *v, const char *path)
{
 char want[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; i < v->rooms_ro.n; i++)
  if (wpe_path_join(want, sizeof want, v->rooms_ro.v[i], CONTAIN_ROOM_IN) == 0 && strcmp(want, path) == 0)
   return 1;
 return 0;
}

/** contain_check_hooks_inputs - 6: in the hooks form the editor's own read-only places are its input and a held room's input. */
static int contain_check_hooks_inputs(const WpeContainView *v, const WpeContainProfile *p)
{
 char folder[WPE_PATH_SIZE];
 size_t i;

 if (p->git_form != WPE_CONTAIN_FORM_HOOKS)
  return 0;
 contain_rooms_folder_of(v, folder, sizeof folder);
 for (i = 0; folder[0] && i < v->ro.n; i++)
  if (contain_inside(v->ro.v[i], folder) && !contain_is_room_part(v, v->ro.v[i], CONTAIN_ROOM_IN) &&
      !contain_held_in_is(v, v->ro.v[i]))
   return contain_refuse(CONTAIN_WORD_HOOKS_INPUT);
 return 0;
}

/**
 * contain_check_git_writable - A contained git of the editor writes one folder of its own: its room's out/.
 * @v: the view; @p: the profile.
 *
 * What the user gets: nothing a git start (or a hook it runs) writes can be found again by a
 * later start as something the editor made, because the places the editor trusts are never
 * writable in the view of a start that runs workspace code.  Six refusals, each with its word
 * (wpe_contain_refusal_word).  Return: 0, or -1 so the start is refused.
 */
static int contain_check_git_writable(const WpeContainView *v, const WpeContainProfile *p)
{
 contain_refusal_word = "";
 if (p->view != WPE_CONTAIN_VIEW_GIT)
  return 0;
 return contain_check_room_unused(v) || contain_check_rw_places(v) || contain_check_rooms_not_writable(v) ||
        contain_check_layers(v) || contain_check_room_pairs(v) || contain_check_hooks_inputs(v, p) ? -1 : 0;
}

/** wpe_contain_view_check_git_writable - See we_contain.h. */
int wpe_contain_view_check_git_writable(const WpeContainView *v, const WpeContainProfile *p)
{
 return contain_check_git_writable(v, p);
}

/**
 * contain_check_state_hidden - The editor's state folder is not visible in the view.
 * @v: the view.
 *
 * What the user gets: the record of a running command and the things set
 * aside live in the state folder, so a command that could see it could
 * rewrite the record or take back what was set aside.  contain_mask_add
 * leaves a state folder unmasked when it holds a place the view binds (a
 * workspace below it); such a view is refused instead of shown.
 * Return: 0, or -1 when the folder is bound, or holds something bound, and no mask hides it.
 */
static int contain_check_state_hidden(const WpeContainView *v)
{
 char real[WPE_PATH_SIZE];
 size_t i;

 if (!contain_state[0] || !realpath(contain_state, real))
  return 0;
 if (!contain_bound_under(v, real) && !contain_bound_holds(v, real))
  return 0;
 for (i = 0; i < v->mask_dirs.n; i++)
  if (strcmp(v->mask_dirs.v[i], real) == 0)
   return 0;
 return -1;
}

/**
 * contain_check_run_hidden - The editor's temporary folder is not inside a place the view shows.
 * @v: the view.
 *
 * What the user gets: the helper script, the pipes and the rooms of the run lie in the temporary
 * folder, and $TMPDIR is the user's to place.  When it lies inside a workspace or a folder the
 * user granted, a command that could see it could rewrite a script the editor then runs, or a
 * room.  Such a view is refused instead of shown (what lies inside the run folder, the rooms
 * and the scratch folder the view binds on purpose, is not the folder itself and stays: a folder
 * the user grants that lies inside the run folder is shown, as the rooms are).  The system
 * folders the view shows read-only (/usr, /etc, /opt, a store) count too: Linux lets a write
 * open of a pipe through a read-only bind, so a command could write into a pipe there.
 * Return: 0, or -1 when the run folder is inside something the view binds.
 */
static int contain_check_run_hidden(const WpeContainView *v)
{
 char run[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (wpe_run_dir(run, sizeof run) != 0 || !realpath(run, real))
  return 0;
 return contain_bound_any(v, real) ? -1 : 0;
}

/** contain_check_sockets - A socket is bound only for the commit that signs. */
static int contain_check_sockets(const WpeContainView *v, const WpeContainProfile *p)
{
 return v->sockets.n == 0 || p->signing != WPE_CONTAIN_SIGN_NONE ? 0 : -1;
}

/**
 * contain_masked - Is what lies at @path hidden from the command: by a mask of the view (a folder mask at
 * or above it, or its file mask), or by the resolver file the editor binds over it?
 *
 * A system whose resolver file is a link or a mount of a place the sandbox empties (a second path of a
 * hidden place) shows nothing of it: the command reads the editor's file there, and a mask laid after the
 * bind would hide that file too.
 */
static int contain_masked(const WpeContainView *v, const char *path)
{
 size_t i;

 if (v->net == WPE_CONTAIN_NET_OPEN && v->dns.file[0] && v->dns.target[0] && strcmp(v->dns.target, path) == 0)
  return 1;
 if (v->net == WPE_CONTAIN_NET_USER && contain_dns_is_system(path))
  return 1;              /* the user's own network has the user's own name servers: shown, though it is a mount of a hidden place */
 if (contain_under_any(&v->mask_dirs, path))
  return 1;
 for (i = 0; i < v->mask_files.n; i++)
  if (strcmp(v->mask_files.v[i], path) == 0)
   return 1;
 return 0;
}

/** contain_strictly_under_any - Does one folder of @l hold @path, @path not being that folder itself? */
static int contain_strictly_under_any(const WpeContainList *l, const char *path)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (strcmp(path, l->v[i]) != 0 && contain_inside(path, l->v[i]))
   return 1;
 return 0;
}

/** contain_bound_above - Is @path shown by a bound place wider than itself (its own folder shown from above)? */
static int contain_bound_above(const WpeContainView *v, const char *path)
{
 return contain_strictly_under_any(&v->roots, path) || contain_strictly_under_any(&v->grants, path) ||
        contain_strictly_under_any(&v->rw, path) || contain_strictly_under_any(&v->ro, path);
}

/** contain_is_signing_gnupg - Is @place the ~/.gnupg a gpg-signing commit is shown on purpose? */
static int contain_is_signing_gnupg(const WpeContainView *v, const WpeContainProfile *p, const char *place)
{
 char gnupg[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (!p || p->signing != WPE_CONTAIN_SIGN_GPG || !v->home[0] ||
     wpe_path_join(gnupg, sizeof gnupg, v->home, CONTAIN_GNUPG_NAME) != 0)
  return 0;
 if (!realpath(gnupg, real))
  return 0;
 return strcmp(real, place) == 0;
}

/**
 * contain_credential_shown - Does the view show the credential place @place with nothing hiding it?
 * @v: the view; @p: the profile; @place: a real path of the mask probe list.
 * Return: 1 when a bound place wider than @place holds it and no mask covers it.  A place bound at
 * @place itself, or only inside it, is one the user chose to work in, and shows nothing else of it;
 * a wider place beside such a choice would show all of it (the mask is not laid over a bound place),
 * so it counts.  A gpg-signing commit shows ~/.gnupg on purpose.
 *
 * What the user gets: listing a folder inside ~/.ssh next to the home listed to read never shows the
 * rest of ~/.ssh; the start is refused instead.
 */
static int contain_credential_shown(const WpeContainView *v, const WpeContainProfile *p, const char *place)
{
 if (!contain_bound_above(v, place) || contain_is_signing_gnupg(v, p, place))
  return 0;
 return !contain_masked(v, place);
}

/* A shown folder as a refusal names it: the list the user put it on. */
typedef struct {
 const char *path;   /* NULL when there is none */
 const char *key;    /* NULL for the workspace */
} ContainShown;

/**
 * contain_shown_find - The first shown folder that lies above @place (@wider) or at or inside it.
 * @v: the view; @place: a real path.
 * Return: the folder and its list, with path NULL when no list has one.
 */
static ContainShown contain_shown_find(const WpeContainView *v, const char *place, int wider)
{
 const WpeContainList *lists[] = { &v->roots, &v->grants, &v->rw, &v->ro };
 static const char *const keys[] = { NULL, "the read access you granted", "the writable folders", "AIContainRead" };
 ContainShown found = { NULL, NULL };
 size_t l, i;

 for (l = 0; l < sizeof lists / sizeof lists[0]; l++)
  for (i = 0; i < lists[l]->n; i++) {
   const char *shown = lists[l]->v[i];
   int above = contain_inside(place, shown) && strcmp(place, shown) != 0;

   if (wider ? above : contain_inside(shown, place)) {
    found.path = shown;
    found.key = keys[l];
    return found;
   }
  }
 return found;
}

/* The refusal of a view that would show a credential place: what shows it, what
   keeps it from being hidden, and the way out last (the status row keeps the end). */
#define CONTAIN_SAY_CREDENTIAL_WS_FMT \
 "[AI] not started: your workspace %s holds %s, a place your credentials are kept in, and %s (%s) keeps it from being " \
 "hidden there. Remove %s from %s, or open a project folder."
#define CONTAIN_SAY_CREDENTIAL_IN_WS_FMT \
 "[AI] not started: %s (%s) holds %s, a place your credentials are kept in, and your workspace %s keeps it from being " \
 "hidden there. Remove %s from %s, or move your project out of %s."
#define CONTAIN_SAY_CREDENTIAL_LISTS_FMT \
 "[AI] not started: %s (%s) holds %s, a place your credentials are kept in, and %s (%s) keeps it from being " \
 "hidden there. Remove %s from %s."

/**
 * contain_refuse_credential - Refuse a view that would show the credential place @place, naming the folders.
 * @v: the view.
 *
 * What the user gets: the pane names the folder that shows the place, the folder chosen at or inside it,
 * and which of the two to change.
 */
static void contain_refuse_credential(WpeContainView *v, const char *place)
{
 ContainShown outer = contain_shown_find(v, place, 1);
 ContainShown inner = contain_shown_find(v, place, 0);

 contain_host_refuse(v, v->chdir, CONTAIN_WHY_CHECK_HIDDEN, CONTAIN_KEY_VIEW);
 if (!outer.path || !inner.path || (!outer.key && !inner.key))
  return;
 if (!outer.key)
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_CREDENTIAL_WS_FMT, outer.path, place, inner.path, inner.key,
                inner.path, inner.key);
 else if (!inner.key)
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_CREDENTIAL_IN_WS_FMT, outer.path, outer.key, place, inner.path,
                outer.path, outer.key, place);
 else
  WPE_FMT_SHOWN(v->refused_say, CONTAIN_SAY_CREDENTIAL_LISTS_FMT, outer.path, outer.key, place, inner.path,
                inner.key, inner.path, inner.key);
}

/**
 * contain_check_hidden - Every credential place a bound place holds is hidden, from the lists and not from
 * what the masks were asked to do.
 * @v: the view; @p: the profile, NULL for a view of the host's own command.
 *
 * What the user gets: a folder shown to the command, whoever chose it and in whatever order the places were
 * added, never shows a login, a key or a token the empty home keeps out of reach.
 * Return: 0, or -1 so the start is refused.
 */
static int contain_check_hidden(WpeContainView *v, const WpeContainProfile *p)
{
 size_t i;

 if (!v->mask_probe_made)
  contain_mask_probe_make(v, v->home);
 for (i = 0; i < v->mask_probe.n; i++)
  if (contain_credential_shown(v, p, v->mask_probe.v[i])) {
   if (p)
    contain_refuse_credential(v, v->mask_probe.v[i]);
   return -1;
  }
 return contain_check_reach(v);
}

/**
 * contain_check_reach_covered - Every other path of a hidden place that the view would show is covered.
 * @v: the view.  Return: 0, or -1 so the start is refused.
 *
 * What the user gets: in every view, the engine's own included, a second mount of a folder the sandbox
 * empties or hides (an agent's socket folder in /tmp, the runtime folder) shows nothing of it, and a
 * cover that could not be laid refuses the start instead of leaving it open.
 */
static int contain_check_reach_covered(const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->others_n; i++)
  if (!contain_view_hides(v, v->others[i].other) && !contain_masked(v, v->others[i].other))
   return -1;
 return 0;
}

/**
 * contain_check_reach - Every other path the view shows is covered, and no place lies at, in or over one.
 * @v: the view.  Return: 0, or -1 so the start is refused.
 *
 * What the user gets: the second path of a hidden place never stays open because a cover was left out
 * or a place was added around the gates.
 */
static int contain_check_reach(const WpeContainView *v)
{
 const WpeContainList *lists[4] = { &v->roots, &v->grants, &v->rw, &v->ro };
 size_t i, k;

 if (contain_check_reach_covered(v))
  return -1;
 for (i = 0; i < 4; i++)
  for (k = 0; k < lists[i]->n; k++)
   if (contain_hidden_why(v, lists[i]->v[k]))
    return -1;
 return 0;
}

/**
 * contain_check_dns - With the network open, /etc/resolv.conf as the command sees it ends at our file or at nothing.
 * @v: the view, its places laid.  Return: 0, or -1 when something laid after our file covers it.
 *
 * What the network is was judged before the view (contain_network_in_force: the walk of the system's file, the
 * place for ours, the write), and the pane, the notice, the header and the command all took it from there.
 * This check takes nothing away: it holds what the order of the binds gives.  Ours is bound after every place,
 * and the masks that follow hide it (the command then reads nothing); only a name laid after them, a link or
 * an empty folder for a ".." to climb, could stand where our file is, and a view that has one there is refused.
 */
static int contain_check_dns(const WpeContainView *v)
{
 size_t i;

 if (v->net != WPE_CONTAIN_NET_OPEN || !v->dns.target[0])
  return 0;
 for (i = 0; i < v->links.n; i++)
  if (contain_inside(v->dns.target, v->links.v[i]))
   return -1;
 for (i = 0; i < v->name_dirs.n; i++)
  if (contain_inside(v->dns.target, v->name_dirs.v[i]))
   return -1;
 return 0;
}

/**
 * contain_view_check - The last word on a view before it is used.
 * @v: the view; @p: the profile it was made for.
 *
 * No place shown may be "/" or the home or a folder above it (it would show
 * what the empty home hides); no bind destination is a link; no folder or file
 * is bound under two names; every mask hides something bound; every git
 * folder of the workspace has one of its two forms, the writable one only for
 * a command flagged as git work; a socket is bound only for a signing commit;
 * the editor's temporary folder is inside no place shown.
 * Return: NULL when the view is safe, else the words that say what it breaks (a refusal, never a
 * bare failure); *@memory is 1 when a check could not be made for want of memory (the only failure
 * of contain_view_make).
 */
static const char *contain_view_check(WpeContainView *v, const WpeContainProfile *p, int *memory)
{
 int rc;

 *memory = 0;
 if (contain_check_dns(v))
  return CONTAIN_WHY_CHECK_DNS;
 if (contain_check_reach(v))
  return CONTAIN_WHY_CHECK_REACH;
 if (contain_check_place_names(v))
  return CONTAIN_WHY_CHECK_PLACE;
 rc = contain_check_once(v);
 if (rc == CONTAIN_CHECK_MEMORY)
  *memory = 1;
 if (rc)
  return *memory ? NULL : CONTAIN_WHY_CHECK_ONCE;
 if (contain_check_masks_bound(v))
  return CONTAIN_WHY_CHECK_MASK;
 if (contain_check_hidden(v, p))
  return CONTAIN_WHY_CHECK_HIDDEN;
 if (contain_check_state_hidden(v) || contain_check_run_hidden(v))
  return CONTAIN_WHY_CHECK_OWN;
 rc = contain_check_git(v, p);
 if (rc == CONTAIN_CHECK_MEMORY)
  *memory = 1;
 if (rc)
  return *memory ? NULL : CONTAIN_WHY_CHECK_GIT;
 if (contain_check_git_form(v, p) || contain_check_git_writable(v, p))
  return CONTAIN_WHY_CHECK_GIT;
 return contain_check_sockets(v, p) ? CONTAIN_WHY_CHECK_SOCKET : NULL;
}

/**
 * contain_view_verify - Run the owner's assertions over a view just made, and refuse when one fails.
 * @v: the view; @p: the profile it was made for.
 * Return: 0 (the view is made, and carries its refusal when a check failed), or -1 out of memory.
 *
 * What the user gets: a view the checks do not allow is a refused start with the words of the check
 * that failed, never "Cannot allocate memory".
 */
static int contain_view_verify(WpeContainView *v, const WpeContainProfile *p)
{
 const char *why;
 int memory;

 if (v->refused_why)
  return 0;
 why = contain_view_check(v, p, &memory);
 if (memory)
  return -1;
 if (why)
  contain_host_refuse(v, v->chdir, why, CONTAIN_KEY_VIEW);
 return 0;
}

/* ---- the sandbox's own entries of the environment ------------------------------- */

/* What a command in namespaces is told about its own /tmp: the temporary folder
   and the caches of the toolchains that would otherwise write below the empty
   home. */
static const char *const contain_sandbox_env[] = {
 "TMPDIR=/tmp", "GOCACHE=/tmp/go-build", "XDG_CACHE_HOME=/tmp/xdg-cache",
 "GIT_NO_REPLACE_OBJECTS=1", "GIT_OPTIONAL_LOCKS=0", NULL
};

/* What every git of the checkpoint and the review is told, whatever its
   repository's config says: no hook runs (a hook a model planted would
   otherwise run at the user's `c`, and `git commit` runs hooks of its own),
   and no file system monitor program is started. */
static const char *const contain_git_env[] = {
 "GIT_CONFIG_COUNT=5",
 "GIT_CONFIG_KEY_0=core.hooksPath", "GIT_CONFIG_VALUE_0=/dev/null",
 "GIT_CONFIG_KEY_1=core.fsmonitor", "GIT_CONFIG_VALUE_1=false",
 "GIT_CONFIG_KEY_2=gc.pruneExpire", "GIT_CONFIG_VALUE_2=never",
 "GIT_CONFIG_KEY_3=gc.reflogExpire", "GIT_CONFIG_VALUE_3=never",
 "GIT_CONFIG_KEY_4=gc.reflogExpireUnreachable", "GIT_CONFIG_VALUE_4=never",
 "GIT_NO_REPLACE_OBJECTS=1", NULL
};

/* The same, for a run that changed an attributes file or a filter setting: the
   attributes come from an empty tree, and no global attributes file is read
   (the system one is switched off by its own variable below). */
static const char *const contain_git_env_no_attrs[] = {
 "GIT_CONFIG_COUNT=6",
 "GIT_CONFIG_KEY_0=core.hooksPath", "GIT_CONFIG_VALUE_0=/dev/null",
 "GIT_CONFIG_KEY_1=core.fsmonitor", "GIT_CONFIG_VALUE_1=false",
 "GIT_CONFIG_KEY_2=gc.pruneExpire", "GIT_CONFIG_VALUE_2=never",
 "GIT_CONFIG_KEY_3=gc.reflogExpire", "GIT_CONFIG_VALUE_3=never",
 "GIT_CONFIG_KEY_4=gc.reflogExpireUnreachable", "GIT_CONFIG_VALUE_4=never",
 "GIT_CONFIG_KEY_5=core.attributesFile", "GIT_CONFIG_VALUE_5=/dev/null",
 "GIT_ATTR_SOURCE=4b825dc642cb6eb9a060e54bf8d69288fbee4904", "GIT_ATTR_NOSYSTEM=1",
 "GIT_NO_REPLACE_OBJECTS=1", NULL
};

/* The same two lists without the hooks override, for the hooks form alone: the
   user's hooks run in a private copy of the workspace and the git folder. */
static const char *const contain_git_env_hooks[] = {
 "GIT_CONFIG_COUNT=4",
 "GIT_CONFIG_KEY_0=core.fsmonitor", "GIT_CONFIG_VALUE_0=false",
 "GIT_CONFIG_KEY_1=gc.pruneExpire", "GIT_CONFIG_VALUE_1=never",
 "GIT_CONFIG_KEY_2=gc.reflogExpire", "GIT_CONFIG_VALUE_2=never",
 "GIT_CONFIG_KEY_3=gc.reflogExpireUnreachable", "GIT_CONFIG_VALUE_3=never",
 "GIT_NO_REPLACE_OBJECTS=1", NULL
};
static const char *const contain_git_env_no_attrs_hooks[] = {
 "GIT_CONFIG_COUNT=5",
 "GIT_CONFIG_KEY_0=core.fsmonitor", "GIT_CONFIG_VALUE_0=false",
 "GIT_CONFIG_KEY_1=gc.pruneExpire", "GIT_CONFIG_VALUE_1=never",
 "GIT_CONFIG_KEY_2=gc.reflogExpire", "GIT_CONFIG_VALUE_2=never",
 "GIT_CONFIG_KEY_3=gc.reflogExpireUnreachable", "GIT_CONFIG_VALUE_3=never",
 "GIT_CONFIG_KEY_4=core.attributesFile", "GIT_CONFIG_VALUE_4=/dev/null",
 "GIT_ATTR_SOURCE=4b825dc642cb6eb9a060e54bf8d69288fbee4904", "GIT_ATTR_NOSYSTEM=1",
 "GIT_NO_REPLACE_OBJECTS=1", NULL
};

/* Set by the review when the run changed what steers the editor's git; see
   wpe_contain_git_attrs_ignore. */
static int contain_git_attrs_off;

/** wpe_contain_git_attrs_ignore - See we_contain.h. */
void wpe_contain_git_attrs_ignore(int on)
{
 contain_git_attrs_off = on != 0;
}

/** wpe_contain_git_noattr_words - See we_contain.h. */
const char *wpe_contain_git_noattr_words(void)
{
 return "GIT_ATTR_SOURCE=\"$ET\" GIT_ATTR_NOSYSTEM=1 ";
}

/** wpe_contain_git_attrs_ignored - See we_contain.h. */
int wpe_contain_git_attrs_ignored(void)
{
 return contain_git_attrs_off;
}

/** wpe_contain_git_diff_flags - See we_contain.h. */
const char *wpe_contain_git_diff_flags(void)
{
 return contain_git_attrs_off ? "--no-ext-diff --no-textconv" : "";
}

/**
 * contain_git_view_env - The list a git of the editor is told.
 * @p: the profile.
 *
 * The plain one, or the one for a run that steered git; and, for the hooks
 * form alone, the one that leaves the user's hooks to run (in their private
 * copy).  A read, a checkpoint, a question and the commit itself never run a
 * hook.
 */
static const char *const *contain_git_view_env(const WpeContainProfile *p)
{
 int hooks = p->git_form == WPE_CONTAIN_FORM_HOOKS;

 if (contain_git_attrs_off)
  return hooks ? contain_git_env_no_attrs_hooks : contain_git_env_no_attrs;
 return hooks ? contain_git_env_hooks : contain_git_env;
}

/* What a git that is asked what the user's git reads and runs is told: no
   override of the hooks folder (git would then answer /dev/null), and no
   monitor program, nothing else. */
static const char *const contain_git_facts_env[] = {
 "GIT_CONFIG_COUNT=1",
 "GIT_CONFIG_KEY_0=core.fsmonitor", "GIT_CONFIG_VALUE_0=false",
 "GIT_NO_REPLACE_OBJECTS=1", NULL
};

/* What a command in namespaces that is git work is told besides: git never
   prunes objects or reflogs inside the sandbox (a deleted commit stays
   reachable for the review's undo), and runs no hook of the repository. */
static const char *const contain_git_work_env[] = {
 "GIT_CONFIG_COUNT=5",
 "GIT_CONFIG_KEY_0=core.hooksPath", "GIT_CONFIG_VALUE_0=/dev/null",
 "GIT_CONFIG_KEY_1=core.fsmonitor", "GIT_CONFIG_VALUE_1=false",
 "GIT_CONFIG_KEY_2=gc.pruneExpire", "GIT_CONFIG_VALUE_2=never",
 "GIT_CONFIG_KEY_3=gc.reflogExpire", "GIT_CONFIG_VALUE_3=never",
 "GIT_CONFIG_KEY_4=gc.reflogExpireUnreachable", "GIT_CONFIG_VALUE_4=never", NULL
};
/* The names git reads settings from, numbered from 0. */
#define CONTAIN_GIT_SETTING_COUNT "GIT_CONFIG_COUNT"
#define CONTAIN_GIT_SETTING_KEY   "GIT_CONFIG_KEY_"
#define CONTAIN_GIT_SETTING_VALUE "GIT_CONFIG_VALUE_"
/* Where `git -c` leaves its settings for the programs git starts, and what a switch written alone means. */
#define CONTAIN_GIT_PARAMETERS "GIT_CONFIG_PARAMETERS"
#define CONTAIN_GIT_SWITCH_ON "true"
#define CONTAIN_GIT_DIR_ENTRY "GIT_DIR=%s"
#define CONTAIN_GIT_TREE_ENTRY "GIT_WORK_TREE=%s"

/* What a session's git on a copy of the settings is told: each name and its value, the hooks' folder first. */
static const char *const contain_git_copy_env[][2] = {
 { CONTAIN_GIT_SETTING_VALUE "0", NULL },
 { CONTAIN_GIT_SETTING_KEY "0", "core.hooksPath" },
 { CONTAIN_GIT_SETTING_KEY "1", "gc.auto" }, { CONTAIN_GIT_SETTING_VALUE "1", "0" },
 { CONTAIN_GIT_SETTING_KEY "2", "maintenance.auto" }, { CONTAIN_GIT_SETTING_VALUE "2", "false" },
 { CONTAIN_GIT_SETTING_COUNT, "3" },
};

/** wpe_contain_git_copy_settings - See we_contain.h. */
int wpe_contain_git_copy_settings(const char *hooks)
{
 size_t i;

 for (i = 0; i < sizeof contain_git_copy_env / sizeof contain_git_copy_env[0]; i++) {
  const char *name = contain_git_copy_env[i][0], *value = contain_git_copy_env[i][1];
  const int failed = hooks ? setenv(name, value ? value : hooks, 1) : unsetenv(name);

  if (failed)
   return -1;
 }
 return 0;
}

/* Hooks that a settings file names (hook.<name>.command, run at every hook.<name>.event): git 2.54 and later
   run them whatever core.hooksPath says.  2.55 and later switch them off by the event's name, which every git
   of the editor is told (an older git passes the words over); 2.54 knows the hook's own name alone, and is told
   that too.  The events are all of githooks(5): one that is missing here is a program that runs. */
static const char *const contain_git_events[] = {
 "applypatch-msg", "pre-applypatch", "post-applypatch", "pre-commit", "pre-merge-commit", "prepare-commit-msg",
 "commit-msg", "post-commit", "pre-rebase", "post-checkout", "post-merge", "pre-push", "pre-receive", "update",
 "proc-receive", "post-receive", "post-update", "reference-transaction", "push-to-checkout", "pre-auto-gc",
 "post-rewrite", "sendemail-validate", "fsmonitor-watchman", "p4-changelist", "p4-prepare-changelist",
 "p4-post-changelist", "p4-pre-submit", "post-index-change",
};
#define CONTAIN_GIT_EVENTS      (sizeof contain_git_events / sizeof contain_git_events[0])
#define CONTAIN_HOOK_SECTION    "hook."
#define CONTAIN_HOOK_OFF_KEY    CONTAIN_HOOK_SECTION "%s.enabled"
#define CONTAIN_HOOK_OFF_VALUE  "false"

static char **contain_hook_names;         /* the names read last, for git 2.54 */
static size_t contain_hook_names_n;

/** wpe_contain_git_names_forget - See we_contain.h. */
void wpe_contain_git_names_forget(void)
{
 while (contain_hook_names_n)
  free(contain_hook_names[--contain_hook_names_n]);
 free(contain_hook_names);
 contain_hook_names = NULL;
}

/** contain_hook_name_keep - Keep the @len bytes at @name once; -1 out of memory. */
static int contain_hook_name_keep(const char *name, size_t len)
{
 char **more;
 size_t i;

 for (i = 0; i < contain_hook_names_n; i++)
  if (strlen(contain_hook_names[i]) == len && memcmp(contain_hook_names[i], name, len) == 0)
   return 0;
 more = realloc(contain_hook_names, (contain_hook_names_n + 1) * sizeof *more);
 if (!more)
  return -1;
 contain_hook_names = more;
 more[contain_hook_names_n] = strndup(name, len);
 if (!more[contain_hook_names_n])
  return -1;
 contain_hook_names_n++;
 return 0;
}

/** contain_hook_name_of - Keep the hook's name when the setting @key gives one a program or an event. */
static int contain_hook_name_of(const char *key)
{
 const size_t section = strlen(CONTAIN_HOOK_SECTION);
 const char *last = strrchr(key, '.');

 if (strncmp(key, CONTAIN_HOOK_SECTION, section) != 0 || last < key + section ||
     (strcmp(last, ".command") != 0 && strcmp(last, ".event") != 0))
  return 0;
 return contain_hook_name_keep(key + section, (size_t)(last - key) - section);
}

/** wpe_contain_git_names_take - See we_contain.h. */
int wpe_contain_git_names_take(const char *keys, size_t len)
{
 const char *at, *end = keys + len;

 wpe_contain_git_names_forget();
 if (len && end[-1] != '\0')
  return -1;                             /* cut short */
 for (at = keys; at < end; at += strlen(at) + 1)
  if (contain_hook_name_of(at) != 0) {
   wpe_contain_git_names_forget();
   return -1;
  }
 return 0;
}

/** contain_env_append_list - Give every entry of a fixed list, each name once; -1 out of memory. */
static int contain_env_append_list(char **vec, size_t *n, const char *const *entries)
{
 int i;

 for (i = 0; entries[i]; i++)
  if (contain_env_set(vec, n, entries[i]) != 0)
   return -1;
 return 0;
}

/** contain_env_append_format - Give "NAME=value" made from @fmt and @value, its name once. */
static int contain_env_append_format(char **vec, size_t *n, const char *fmt, const char *value)
{
 char entry[WPE_PATH_SIZE + 32];

 if (WPE_FMT_WHOLE(entry, fmt, value) != WPE_FMT_OK)
  return 0;   /* a place too long to name is not named: git then looks for itself */
 return contain_env_set(vec, n, entry);
}

/**
 * contain_env_add_repo - Tell a sandboxed git where its repository is.
 * @workspace: where the command works.
 *
 * The sandbox shows the workspace and the repository's own folders but not
 * the folders between them, so git cannot find a `.git` above the workspace
 * by looking upward.  A workspace inside a repository is told its git folder
 * and its work tree; one that holds the repository itself finds it as usual.
 */
static int contain_env_add_repo(char **vec, size_t *n, const char *workspace)
{
 char top[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (!workspace || !realpath(workspace, real))
  return 0;
 if (!contain_git_repo_find(real, top, gitdir, common, sizeof top) || strcmp(top, real) == 0)
  return 0;
 if (contain_env_append_format(vec, n, CONTAIN_GIT_DIR_ENTRY, gitdir) != 0)
  return -1;
 return contain_env_append_format(vec, n, CONTAIN_GIT_TREE_ENTRY, top);
}

/**
 * contain_plan_env_add - Give the plan's command one variable, once.
 * @plan: the plan, its vector made; @entry: "NAME=VALUE", copied.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a name the environment already holds has its value replaced and is never listed twice
 * (C, Go and Python read the first of two entries and a shell the last), whichever way it came: the user's
 * list, the sandbox's own table, or a lane's --env.
 */
static int contain_plan_env_add(WpeContainPlan *plan, const char *entry)
{
 size_t n = contain_env_count(plan->vec);
 int replaced = contain_env_replace(plan->vec, &n, entry);
 char **bigger;
 char *copy;

 if (replaced != 0)
  return replaced < 0 ? -1 : 0;
 copy = strdup(entry);
 if (!copy)
  return -1;
 bigger = realloc(plan->vec, (n + 2) * sizeof *bigger);
 if (!bigger) {
  free(copy);
  return -1;
 }
 bigger[n] = copy;
 bigger[n + 1] = NULL;
 plan->vec = bigger;
 plan->child.envp = bigger;
 return 0;
}

/**
 * contain_plan_env_hook_caches - Tell the hooks where each cache that was shown to them is.
 * @plan: the plan; @v: the view that was made for it.  Return: 0, or -1 out of memory.
 *
 * Inside the sandbox the home is empty and the XDG cache base is elsewhere, so the manager would look in
 * the wrong place; the variable carries the host path the overlay is shown at.  Only a cache the view
 * shows is named: one predicate (the place gate, in contain_hook_caches_show) decides both.
 */
static int contain_plan_env_hook_caches(WpeContainPlan *plan, const WpeContainView *v)
{
 const ContainHookCache *c;
 char host[WPE_PATH_SIZE], real[WPE_PATH_SIZE], entry[WPE_PATH_SIZE + 64];

 for (c = contain_hook_caches; c->name; c++) {
  if (!(v->hook_caches & (1u << (c - contain_hook_caches))))
   continue;
  if (!contain_hook_cache_host(c, host, sizeof host) || !realpath(host, real))
   continue;
  if (WPE_FMT_WHOLE(entry, "%s=%s", c->env, real) != WPE_FMT_OK)
   continue;                    /* a place too long to name is not named */
  if (contain_plan_env_add(plan, entry) != 0)
   return -1;
 }
 return 0;
}

/**
 * contain_plan_env_tool_caches - Tell a build tool where its shown cache is, when it would look elsewhere.
 * @plan: the plan; @v: the view that was made for it.  Return: 0, or -1 out of memory.
 *
 * What the user gets: coursier, and sbt through it, finds what it downloaded.  A value he passes himself
 * stays, and a cache the view does not show is not named.
 */
static int contain_plan_env_tool_caches(WpeContainPlan *plan, const WpeContainView *v)
{
 const ContainToolCacheEnv *e;
 char name[WPE_PATH_SIZE], real[WPE_PATH_SIZE], entry[WPE_PATH_SIZE + 64];

 for (e = contain_tool_cache_env; v->home[0] && e->env; e++) {
  if (contain_env_value(plan->vec, e->env) || wpe_path_join(name, sizeof name, v->home, e->folder) != 0 ||
      !realpath(name, real) || !(contain_under_any(&v->caches, real) || contain_under_any(&v->ro, real)))
   continue;
  if (WPE_FMT_WHOLE(entry, "%s=%s", e->env, name) == WPE_FMT_OK && contain_plan_env_add(plan, entry) != 0)
   return -1;
 }
 return 0;
}

/* ---- the egress endpoint: the one way out of an engine's network ------------------------------ */

/* The proxy's address as an engine reads it: the user name is a placeholder, the password the session's. */
#define CONTAIN_EGRESS_USER    "x"
#define CONTAIN_EGRESS_URL_FMT "%s=http://" CONTAIN_EGRESS_USER ":%s@127.0.0.1:%d"
#define CONTAIN_EGRESS_URL_MAX 112
#define CONTAIN_EGRESS_EMPTY   "%s="
/* The variables an engine reads its way out from: the user's own are replaced, never added to. */
static const char *const contain_proxy_names[] = {
 "HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY", "NO_PROXY",
 "https_proxy", "http_proxy", "all_proxy", "no_proxy", NULL
};
static const char *const contain_proxy_url_names[] = { "HTTPS_PROXY", "HTTP_PROXY", "https_proxy", "http_proxy", NULL };
static const char *const contain_proxy_empty_names[] = { "NO_PROXY", "no_proxy", NULL };

/* The proxies, one per kind of engine (contain_egress_slot): the Claude engines' reaches the built-in
   hosts and the user's, the hosted command's the user's alone. */
#define CONTAIN_EGRESS_SLOT_CLAUDE  0
#define CONTAIN_EGRESS_SLOT_COMMAND 1
#define CONTAIN_EGRESS_SLOTS        2
static WpeEgress *contain_egress[CONTAIN_EGRESS_SLOTS];   /* each made at the first start that needs it */
static char *contain_egress_hosts;         /* what the file said for AIEgressHosts, or NULL */
static int contain_egress_exit_set;

/* The words the user reads about the list (wpe_contain_egress_note). */
#define CONTAIN_EGRESS_NOTE_NO_HOSTS "no hosts named for this engine: set AIEgressHosts"
#define CONTAIN_EGRESS_NOTE_DROPPED  "AIEgressHosts: dropped %s"

/**
 * contain_egress_slot - Which proxy a profile reaches its hosts through.
 * @p: the profile.  Return: CONTAIN_EGRESS_SLOT_*.
 */
static int contain_egress_slot(const WpeContainProfile *p)
{
 return p->engine == WPE_CONTAIN_ENGINE_COMMAND ? CONTAIN_EGRESS_SLOT_COMMAND : CONTAIN_EGRESS_SLOT_CLAUDE;
}

/**
 * contain_egress_user_list - The user's hosts in force, cleaned.
 * @list, @n: receive the list (WPE_EGRESS_HOSTS_MAX is room enough); @dropped, @dn: receive what was dropped, or "".
 *
 * The environment (XWPE_AI_EGRESS_HOSTS) wins over the file for the session.
 */
static void contain_egress_user_list(char *list, size_t n, char *dropped, size_t dn)
{
 const char *raw = contain_names_in_force(WPE_CONTAIN_ENV_EGRESS_HOSTS, contain_egress_hosts);

 wpe_egress_hosts_clean(raw, list, n, dropped, dn);
}

/** wpe_contain_host_command_now - See we_contain.h. */
const WpeContainProfile *wpe_contain_host_command_now(void)
{
 const char *raw = contain_names_in_force(WPE_CONTAIN_ENV_EGRESS_HOSTS, contain_egress_hosts);

 if (raw && raw[strspn(raw, " \t,")])
  return &wpe_contain_host_command;
 return &wpe_contain_host_command_own;
}

/** contain_egress_trace - One line of the proxy, in the child owner's trace beside the start it belongs to. */
static void contain_egress_trace(const char *line, void *ud)
{
 (void)ud;
 wpe_child_trace_note(line);
}

/* The refused hosts that were said, so one that is asked for again and again is one line, and an engine that
   tries many does not fill the pane. */
#define CONTAIN_REFUSED_SAID_MAX 8
#define CONTAIN_REFUSED_LIST_FMT "[AI] refused %s: not in AIEgressHosts (Options > AI > Advanced)"
#define CONTAIN_REFUSED_PORT_FMT "[AI] refused %s port %d: only port 443 is let through to the hosts of AIEgressHosts"
#define CONTAIN_REFUSED_MORE     "[AI] more refused connections are in the trace"
static char contain_refused_said[CONTAIN_REFUSED_SAID_MAX][WPE_CONTAIN_REFUSED_LINE_MAX];
static int contain_refused_n;
static void (*contain_refused_say)(const char *line);

/** wpe_contain_refused_say_set - See we_contain.h. */
void wpe_contain_refused_say_set(void (*say)(const char *line))
{
 contain_refused_say = say;
}

/**
 * contain_egress_refused - The proxy kept an engine from a host: say it once.
 * @host, @port: where it wanted to go; @reason: WPE_EGRESS_NOT_LISTED or WPE_EGRESS_PORT; @ud: unused.
 *
 * What the user gets: one line per host and session that names the host and the setting that would let it
 * through; after CONTAIN_REFUSED_SAID_MAX of them one line says that the rest are in the trace.
 */
static void contain_egress_refused(const char *host, int port, int reason, void *ud)
{
 char line[WPE_CONTAIN_REFUSED_LINE_MAX];
 int i;

 (void)ud;
 if (!contain_refused_say || contain_refused_n > CONTAIN_REFUSED_SAID_MAX)
  return;
 if (reason == WPE_EGRESS_PORT)
  (void)WPE_FMT_SHOWN(line, CONTAIN_REFUSED_PORT_FMT, host, port);
 else
  (void)WPE_FMT_SHOWN(line, CONTAIN_REFUSED_LIST_FMT, host);
 for (i = 0; i < contain_refused_n; i++)
  if (strcmp(contain_refused_said[i], line) == 0)
   return;
 if (contain_refused_n == CONTAIN_REFUSED_SAID_MAX) {
  contain_refused_n++;
  contain_refused_say(CONTAIN_REFUSED_MORE);
  return;
 }
 (void)WPE_FMT_SHOWN(contain_refused_said[contain_refused_n], "%s", line);
 contain_refused_n++;
 contain_refused_say(line);
}

/** contain_egress_at_exit - The editor's end: close the proxy and every tunnel. */
static void contain_egress_at_exit(void)
{
 wpe_contain_egress_stop();
}

/**
 * contain_egress_hosts_refresh - Give the running proxies the user's list in force.
 *
 * A host the user adds in Options is reachable from the next request on, without ending the
 * engine's tunnels; one he takes away is refused from the next request on.
 */
static void contain_egress_hosts_refresh(void)
{
 char list[WPE_EGRESS_HOSTS_MAX], dropped[WPE_EGRESS_HOSTS_MAX];
 int i;

 contain_egress_user_list(list, sizeof list, dropped, sizeof dropped);
 for (i = 0; i < CONTAIN_EGRESS_SLOTS; i++)
  wpe_egress_set_hosts(contain_egress[i], list);
}

/** wpe_contain_egress_hosts_set - See we_contain.h. */
void wpe_contain_egress_hosts_set(const char *list)
{
 free(contain_egress_hosts);
 contain_egress_hosts = NULL;
 if (list && *list)
  contain_egress_hosts = strdup(list);
 contain_egress_hosts_refresh();
}

/** wpe_contain_egress_hosts_file - See we_contain.h. */
const char *wpe_contain_egress_hosts_file(void)
{
 return contain_egress_hosts;
}

/** wpe_contain_egress_note - See we_contain.h. */
const char *wpe_contain_egress_note(const WpeContainProfile *p, char *buf, size_t n)
{
 char list[WPE_EGRESS_HOSTS_MAX], dropped[WPE_EGRESS_HOSTS_MAX];
 WpeFmtText text;

 if (!p || p->net != WPE_CONTAIN_NET_ENDPOINT)
  return NULL;
 contain_egress_user_list(list, sizeof list, dropped, sizeof dropped);
 wpe_fmt_begin_shown(&text, buf, n);
 if (contain_egress_slot(p) == CONTAIN_EGRESS_SLOT_COMMAND && !list[0])
  wpe_fmt_add(&text, "%s", CONTAIN_EGRESS_NOTE_NO_HOSTS);
 if (dropped[0]) {
  if (wpe_fmt_len(&text) > 0)
   wpe_fmt_add(&text, "; ");
  wpe_fmt_add(&text, CONTAIN_EGRESS_NOTE_DROPPED, dropped);
 }
 if (wpe_fmt_len(&text) == 0)
  return NULL;
 return wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED ? NULL : buf;
}

/**
 * contain_env_ms - A number of milliseconds a test seam gives, from the environment.
 * @name: the variable.
 * Return: the number, or 0 when it is not set or not a positive number (the real limit then holds).
 */
static long contain_env_ms(const char *name)
{
 const char *text = getenv(name);
 char *end = NULL;
 long ms;

 if (!text || !*text)
  return 0;
 ms = strtol(text, &end, 10);
 if (*end != '\0' || ms <= 0)
  return 0;
 return ms;
}

/* ---- the Ollama filter: the other endpoint ---- */

static WpeEgress *contain_ollama;          /* the editor's one filter, made at the first local-model start */
static const char *(*contain_ollama_endpoint)(void);   /* the user's model server now (AIEndpoint), or NULL */
static int contain_ollama_exit_set;

/** contain_ollama_endpoint_text - The filter's question "which model server?", answered by the editor's setting. */
static const char *contain_ollama_endpoint_text(void *ud)
{
 (void)ud;
 return contain_ollama_endpoint ? contain_ollama_endpoint() : NULL;
}

/** contain_ollama_at_exit - The editor's end: close the filter and every connection. */
static void contain_ollama_at_exit(void)
{
 wpe_contain_ollama_stop();
}

/** wpe_contain_ollama_endpoint_set - See we_contain.h. */
void wpe_contain_ollama_endpoint_set(const char *(*fn)(void))
{
 contain_ollama_endpoint = fn;
}

/** wpe_contain_ollama_start - See we_contain.h. */
int wpe_contain_ollama_start(void)
{
 WpeOllamaOpts opts;

 if (contain_ollama)
  return 0;
 memset(&opts, 0, sizeof opts);
 opts.endpoint = contain_ollama_endpoint_text;
 opts.idle_ms = contain_env_ms(WPE_CONTAIN_ENV_EGRESS_IDLE_MS);
 opts.setup_ms = contain_env_ms(WPE_CONTAIN_ENV_EGRESS_SETUP_MS);
 opts.trace = contain_egress_trace;
 contain_ollama = wpe_ollama_filter_start(&opts);
 if (!contain_ollama)
  return -1;
 if (!contain_ollama_exit_set) {
  contain_ollama_exit_set = 1;
  atexit(contain_ollama_at_exit);
 }
 return 0;
}

/** wpe_contain_ollama_stop - See we_contain.h. */
void wpe_contain_ollama_stop(void)
{
 wpe_egress_stop(contain_ollama);
 contain_ollama = NULL;
}

/** wpe_contain_ollama_port - See we_contain.h. */
int wpe_contain_ollama_port(void)
{
 return wpe_egress_port(contain_ollama);
}

/** wpe_contain_egress_start - See we_contain.h. */
int wpe_contain_egress_start(const WpeContainProfile *p)
{
 char list[WPE_EGRESS_HOSTS_MAX], dropped[WPE_EGRESS_HOSTS_MAX];
 WpeEgressOpts opts;
 int slot = contain_egress_slot(p);

 contain_egress_user_list(list, sizeof list, dropped, sizeof dropped);
 if (contain_egress[slot])
  return wpe_egress_set_hosts(contain_egress[slot], list);   /* the environment may have changed since */
 memset(&opts, 0, sizeof opts);
 opts.hosts = list;
 opts.own_list_only = slot == CONTAIN_EGRESS_SLOT_COMMAND;
 opts.test_upstream = getenv(WPE_CONTAIN_ENV_EGRESS_SEAM);
 opts.idle_ms = contain_env_ms(WPE_CONTAIN_ENV_EGRESS_IDLE_MS);
 opts.setup_ms = contain_env_ms(WPE_CONTAIN_ENV_EGRESS_SETUP_MS);
 opts.trace = contain_egress_trace;
 opts.refused = contain_egress_refused;
 contain_egress[slot] = wpe_egress_start(&opts);
 if (!contain_egress[slot])
  return -1;
 if (!contain_egress_exit_set) {
  contain_egress_exit_set = 1;
  atexit(contain_egress_at_exit);
 }
 return 0;
}

/** wpe_contain_egress_stop - See we_contain.h. */
void wpe_contain_egress_stop(void)
{
 int i;

 for (i = 0; i < CONTAIN_EGRESS_SLOTS; i++) {
  wpe_egress_stop(contain_egress[i]);
  contain_egress[i] = NULL;
 }
}

/** wpe_contain_egress_port - See we_contain.h. */
int wpe_contain_egress_port(const WpeContainProfile *p)
{
 return wpe_egress_port(contain_egress[contain_egress_slot(p)]);
}

/** wpe_contain_egress_credential - See we_contain.h. */
const char *wpe_contain_egress_credential(const WpeContainProfile *p)
{
 return wpe_egress_credential(contain_egress[contain_egress_slot(p)]);
}

/** wpe_contain_egress_open - See we_contain.h. */
int wpe_contain_egress_open(const WpeContainProfile *p)
{
 return wpe_egress_open_count(contain_egress[contain_egress_slot(p)]);
}

/**
 * contain_plan_env_drop - Take every entry named in @names out of a plan's environment.
 * @plan: the plan, its vector made; @names: NULL-terminated variable names.
 */
static void contain_plan_env_drop(WpeContainPlan *plan, const char *const *names)
{
 char name[CONTAIN_VARNAME_LIMIT];
 size_t from, to = 0;

 for (from = 0; plan->vec[from]; from++) {
  if (contain_name_of(plan->vec[from], name, sizeof name) && contain_in_array(names, name)) {
   free(plan->vec[from]);
   continue;
  }
  plan->vec[to++] = plan->vec[from];
 }
 plan->vec[to] = NULL;
}

/**
 * contain_plan_env_url_add - Set each of @names to the proxy's address, with the session's credential.
 * @plan: the plan; @p: its profile, which says which proxy; @names: the variables.
 * Return: 0, or -1 out of memory or an address that does not fit.
 */
static int contain_plan_env_url_add(WpeContainPlan *plan, const WpeContainProfile *p, const char *const *names)
{
 char entry[CONTAIN_EGRESS_URL_MAX];
 size_t i;

 for (i = 0; names[i]; i++) {
  if (WPE_FMT_WHOLE(entry, CONTAIN_EGRESS_URL_FMT, names[i], wpe_contain_egress_credential(p),
                    wpe_contain_egress_port(p)) != WPE_FMT_OK ||
      contain_plan_env_add(plan, entry) != 0)
   return -1;
 }
 return 0;
}

/** contain_plan_env_empty_add - Add each of @names with an empty value. */
static int contain_plan_env_empty_add(WpeContainPlan *plan, const char *const *names)
{
 char entry[CONTAIN_VARNAME_LIMIT + 2];
 size_t i;

 for (i = 0; names[i]; i++)
  if (WPE_FMT_WHOLE(entry, CONTAIN_EGRESS_EMPTY, names[i]) != WPE_FMT_OK || contain_plan_env_add(plan, entry) != 0)
   return -1;
 return 0;
}

/**
 * contain_plan_env_proxy - Tell an engine in the endpoint network where its way out is.
 * @plan: the plan, its environment made and the proxy running; @p: its profile.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: an engine that reads HTTPS_PROXY reaches its provider through the editor's
 * proxy with the session's credential, and nothing else; a proxy of the user's own is replaced in
 * the sandbox (it is not reachable there), and NO_PROXY is empty so no name goes around it.
 */
static int contain_plan_env_proxy(WpeContainPlan *plan, const WpeContainProfile *p)
{
 contain_plan_env_drop(plan, contain_proxy_names);
 return contain_plan_env_url_add(plan, p, contain_proxy_url_names) ||
        contain_plan_env_empty_add(plan, contain_proxy_empty_names);
}

/* The setting that keeps the Claude engines from calling hosts besides their provider (telemetry, error
   reports, update checks): the proxy would refuse them, and this keeps them from trying. */
#define CONTAIN_QUIET_NAME  "CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC"
#define CONTAIN_QUIET_ENTRY CONTAIN_QUIET_NAME "=1"
static const char *const contain_quiet_names[] = { CONTAIN_QUIET_NAME, NULL };

/**
 * contain_plan_env_quiet - Tell a Claude engine in the endpoint network not to make non-essential calls.
 * @plan: the plan, its environment made.  Return: 0, or -1 out of memory.
 */
static int contain_plan_env_quiet(WpeContainPlan *plan)
{
 contain_plan_env_drop(plan, contain_quiet_names);
 return contain_plan_env_add(plan, CONTAIN_QUIET_ENTRY);
}

/* What contain_plan_egress says. */
#define CONTAIN_EGRESS_READY   0
#define CONTAIN_EGRESS_REFUSED 1
#define CONTAIN_EGRESS_MEMORY  (-1)

/** The sentence for an engine that cannot be started because the editor cannot open its proxy. */
#define CONTAIN_EGRESS_REFUSAL \
 "[AI] not started: the editor could not open the local proxy the engine reaches its provider through."

/**
 * contain_plan_egress - Open the proxy for a start whose network is the endpoint, and name it in the environment.
 * @plan: the plan, its environment made; @p: its profile.
 * Return: CONTAIN_EGRESS_READY, _REFUSED when the proxy could not be opened (the plan then carries the
 * refusal and no wrapper) or _MEMORY.
 *
 * The request not to make non-essential calls is the Claude engines' own setting, so the user's
 * command is not given it.
 */
static int contain_plan_egress(WpeContainPlan *plan, const WpeContainProfile *p)
{
 if (wpe_contain_egress_start(p) != 0) {
  WPE_FMT_SHOWN(plan->refusal, "%s", CONTAIN_EGRESS_REFUSAL);
  plan->child.refusal = plan->refusal;
  return CONTAIN_EGRESS_REFUSED;
 }
 if (contain_plan_env_proxy(plan, p) != 0)
  return CONTAIN_EGRESS_MEMORY;
 if (p->engine == WPE_CONTAIN_ENGINE_CLAUDE && contain_plan_env_quiet(plan) != 0)
  return CONTAIN_EGRESS_MEMORY;
 return CONTAIN_EGRESS_READY;
}

/* What an engine of the local-model endpoint reads its server's address and key from.  The key is a
   fixed word: the filter asks for no secret, and a real key of the user's must not be shown to code
   that cannot use it. */
#define CONTAIN_OLLAMA_BASE_FMT "OPENAI_BASE_URL=http://127.0.0.1:%d/v1"
#define CONTAIN_OLLAMA_KEY      "OPENAI_API_KEY=local"
#define CONTAIN_OLLAMA_BASE_MAX 64
static const char *const contain_ollama_names[] = { "OPENAI_BASE_URL", "OPENAI_API_KEY", NULL };

/** The sentence for an engine that cannot be started because the editor cannot open its filter. */
#define CONTAIN_OLLAMA_REFUSAL \
 "[AI] not started: the editor could not open the local filter the engine reaches its model server through."

/**
 * contain_plan_ollama - Open the Ollama filter for a start whose network is the local-model endpoint,
 * and name it in the environment.
 * @plan: the plan, its environment made.
 * Return: CONTAIN_EGRESS_READY, _REFUSED when the filter could not be opened, or _MEMORY.
 *
 * What the user gets: an engine that reads OPENAI_BASE_URL talks to its local model through the
 * editor's filter, which passes only the inference requests; a proxy or a key of the user's own is
 * replaced in the sandbox, where neither is reachable or needed.
 */
static int contain_plan_ollama(WpeContainPlan *plan)
{
 char entry[CONTAIN_OLLAMA_BASE_MAX];

 if (wpe_contain_ollama_start() != 0) {
  WPE_FMT_SHOWN(plan->refusal, "%s", CONTAIN_OLLAMA_REFUSAL);
  plan->child.refusal = plan->refusal;
  return CONTAIN_EGRESS_REFUSED;
 }
 contain_plan_env_drop(plan, contain_proxy_names);
 contain_plan_env_drop(plan, contain_ollama_names);
 if (WPE_FMT_WHOLE(entry, CONTAIN_OLLAMA_BASE_FMT, wpe_contain_ollama_port()) != WPE_FMT_OK ||
     contain_plan_env_add(plan, entry) != 0 || contain_plan_env_add(plan, CONTAIN_OLLAMA_KEY) != 0)
  return CONTAIN_EGRESS_MEMORY;
 return CONTAIN_EGRESS_READY;
}

/**
 * contain_plan_endpoint - Open what a start whose network is the endpoint reaches, and name it in the environment.
 * @plan: the plan, its environment made; @p: the profile.
 * Return: CONTAIN_EGRESS_READY, _REFUSED or _MEMORY.
 */
static int contain_plan_endpoint(WpeContainPlan *plan, const WpeContainProfile *p)
{
 if (contain_endpoint_of(p) == WPE_CONTAIN_ENDPOINT_LANE)
  return CONTAIN_EGRESS_READY;           /* the lane's own listener: nothing of the editor's to open, nothing to name */
 if (contain_endpoint_of(p) == WPE_CONTAIN_ENDPOINT_OLLAMA)
  return contain_plan_ollama(plan);
 return contain_plan_egress(plan, p);
}

/* The identity git work is committed as: handed for the start that follows (wpe_contain_git_identity_set),
   used by the environment of that start's plan and forgotten there.  Personal data: held here and in the
   child's vector, nowhere else, and never written to a trace, the pane or a report. */
static char *contain_identity[WPE_GIT_IDENTITY_VALUES];

/** contain_identity_forget - Let go of the identity: the start it was handed for has used it. */
static void contain_identity_forget(void)
{
 int i;

 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  free(contain_identity[i]);
  contain_identity[i] = NULL;
 }
}

/** wpe_contain_git_identity_clear - See we_contain.h. */
void wpe_contain_git_identity_clear(void)
{
 contain_identity_forget();
}

/** wpe_contain_git_identity_set - See we_contain.h. */
int wpe_contain_git_identity_set(const char *const who[WPE_GIT_IDENTITY_VALUES])
{
 int i;

 contain_identity_forget();
 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  if (!who[i] || !*who[i])
   continue;
  contain_identity[i] = strdup(who[i]);
  if (!contain_identity[i]) {
   contain_identity_forget();
   return -1;
  }
 }
 return 0;
}

/**
 * contain_env_drop_empty_identity - Take the exported identity variables that hold no text out of the vector.
 * @vec, @n: the vector.
 *
 * An empty value is not a value: git refuses a commit with an empty name whatever else is configured, so an
 * empty one gives way to what is handed.  One that is not empty stays, and git takes it before any config.
 */
static void contain_env_drop_empty_identity(char **vec, size_t *n)
{
 const char *have;
 int i;

 for (i = 0; contain_git_identity[i]; i++) {
  have = contain_env_value(vec, contain_git_identity[i]);
  if (have && !*have)
   contain_env_drop_copies(vec, n, contain_git_identity[i], 0);
 }
}

/** contain_env_set_made - Give the entry @entry (freed here), or -1 when it is NULL or memory is refused. */
static int contain_env_set_made(char **vec, size_t *n, char *entry)
{
 int rc = entry ? contain_env_set(vec, n, entry) : -1;

 free(entry);
 return rc;
}

/** contain_env_settings - How many settings of git the vector holds already (its GIT_CONFIG_COUNT, from the sandbox's own list). */
static int contain_env_settings(char *const *vec)
{
 const char *count = contain_env_value(vec, CONTAIN_GIT_SETTING_COUNT);

 return count ? atoi(count) : 0;
}

/** contain_env_add_setting - Give git the setting @key = @value as number @at; -1 out of memory. */
static int contain_env_add_setting(char **vec, size_t *n, int at, const char *key, const char *value)
{
 if (contain_env_set_made(vec, n, wpe_fmt_dup(CONTAIN_GIT_SETTING_KEY "%d=%s", at, key)) != 0)
  return -1;
 return contain_env_set_made(vec, n, wpe_fmt_dup(CONTAIN_GIT_SETTING_VALUE "%d=%s", at, value));
}

/** contain_env_add_hook_off - Switch the hook or the event @name off, as the setting number @at. */
static int contain_env_add_hook_off(char **vec, size_t *n, int at, const char *name)
{
 char *key = wpe_fmt_dup(CONTAIN_HOOK_OFF_KEY, name);
 const int rc = key ? contain_env_add_setting(vec, n, at, key, CONTAIN_HOOK_OFF_VALUE) : -1;

 free(key);
 return rc;
}

/**
 * contain_env_add_hooks_off - Tell git to run no hook a settings file names, beside the settings it is told already.
 * @vec, @n: the vector under construction.  Return: 0, or -1 out of memory.
 */
static int contain_env_add_hooks_off(char **vec, size_t *n)
{
 int at = contain_env_settings(vec);
 size_t i;

 for (i = 0; i < CONTAIN_GIT_EVENTS; i++)
  if (contain_env_add_hook_off(vec, n, at++, contain_git_events[i]) != 0)
   return -1;
 for (i = 0; i < contain_hook_names_n; i++)
  if (contain_env_add_hook_off(vec, n, at++, contain_hook_names[i]) != 0)
   return -1;
 return contain_env_set_made(vec, n, wpe_fmt_dup(CONTAIN_GIT_SETTING_COUNT "=%d", at));
}

/** contain_runs_no_hooks - Is the git of @p one that runs no hook: the editor's own, or git work in namespaces? */
static int contain_runs_no_hooks(const WpeContainProfile *p, int in_sandbox)
{
 if (p->view == WPE_CONTAIN_VIEW_GIT)
  return !p->facts && p->git_form != WPE_CONTAIN_FORM_HOOKS;
 return in_sandbox && p->with_git;
}

/**
 * The settings of git the user exported, while they are read in git's order.
 * @last: the value that wins so far, one slot a key of the identity; @vec, @n: the vector under construction;
 * @at: the number of the next setting; @facts: they are for the git that is asked what the user's own git reads.
 */
typedef struct {
 char *last[WPE_GIT_IDENTITY_VALUES];
 char **vec;
 size_t *n;
 int at, facts;
} ContainExported;

/** contain_exported_give - Hand git the values that win so far, and start afresh; -1 out of memory. */
static int contain_exported_give(ContainExported *e)
{
 int i, rc = 0;

 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  if (rc == 0 && e->last[i])
   rc = contain_env_add_setting(e->vec, e->n, e->at++, wpe_git_identity_keys[i], e->last[i]);
  free(e->last[i]);
  e->last[i] = NULL;
 }
 return rc;
}

/**
 * contain_exported_include - The user exported a setting that includes a file: @key names the condition, @value the file.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a name and an address they keep in a file of their own are the commit's.  The git that is
 * asked reads the file where it stands among the settings, and its answer is the identity handed to the commit.
 * The git that commits is never told of the file, which could name a program: what was exported before it gives
 * way to what was handed.
 */
static int contain_exported_include(ContainExported *e, const char *key, const char *value)
{
 int i;

 if (e->facts)
  return contain_exported_give(e) != 0 ? -1 : contain_env_add_setting(e->vec, e->n, e->at++, key, value);
 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++)
  if (contain_identity[i]) {
   free(e->last[i]);
   e->last[i] = NULL;
  }
 return 0;
}

/**
 * contain_exported_keep - Keep @value for @key when it is one of the identity's keys; a later one replaces it.
 * @e: the settings read so far; @value: NULL for a key written alone, which only a switch takes.
 * Return: 0, or -1 out of memory.
 *
 * Only these keys pass, and to the git that is asked the file a setting includes: every other one is left behind,
 * so none that names a program gets through.
 */
static int contain_exported_keep(ContainExported *e, const char *key, const char *value)
{
 int i;

 for (i = 0; i < WPE_GIT_IDENTITY_VALUES && strcasecmp(key, wpe_git_identity_keys[i]) != 0; i++)
  ;
 if (i == WPE_GIT_IDENTITY_VALUES && value && wpe_git_key_is_include(key))
  return contain_exported_include(e, key, value);
 if (i == WPE_GIT_IDENTITY_VALUES || (!value && i != WPE_GIT_USER_CONFIG_ONLY))
  return 0;
 free(e->last[i]);
 e->last[i] = strdup(value ? value : CONTAIN_GIT_SWITCH_ON);
 return e->last[i] ? 0 : -1;
}

/** contain_exported_counted - The identity's keys among the GIT_CONFIG_KEY_n of @from, as far as git reads them. */
static int contain_exported_counted(char *const *from, ContainExported *e)
{
 const char *count = contain_env_value(from, CONTAIN_GIT_SETTING_COUNT), *key, *value;
 char name[CONTAIN_VARNAME_LIMIT], *end;
 unsigned long i, total;

 if (!count)
  return 0;
 total = strtoul(count, &end, 10);
 if (*end || total > INT_MAX)
  return 0;                             /* his git refuses such a count: it names no identity */
 for (i = 0; i < total; i++) {
  if (WPE_FMT_WHOLE(name, CONTAIN_GIT_SETTING_KEY "%lu", i) != WPE_FMT_OK)
   break;
  key = contain_env_value(from, name);
  if (WPE_FMT_WHOLE(name, CONTAIN_GIT_SETTING_VALUE "%lu", i) != WPE_FMT_OK)
   break;
  value = contain_env_value(from, name);
  if (!key || !value)
   break;
  if (contain_exported_keep(e, key, value) != 0)
   return -1;
 }
 return 0;
}

/**
 * contain_sq_word - Read one word in git's single quotes at *@at into @word, which is as long as the text.
 * Return: 1 and *@at behind the word, or 0 when the text is not quoted so.
 *
 * A quote or an exclamation mark inside the word is written as '\'' or '\!'.
 */
static int contain_sq_word(const char **at, char *word)
{
 const char *in = *at;

 if (*in++ != '\'')
  return 0;
 for (;;) {
  while (*in && *in != '\'')
   *word++ = *in++;
  if (!*in++)
   return 0;
  if (in[0] != '\\' || (in[1] != '\'' && in[1] != '!') || in[2] != '\'')
   break;
  *word++ = in[1];
  in += 3;
 }
 *word = '\0';
 *at = in;
 return 1;
}

/** contain_word_ends - Is @c where a setting of GIT_CONFIG_PARAMETERS ends? */
static int contain_word_ends(char c)
{
 return !c || isspace((unsigned char)c);
}

/**
 * contain_parameter_next - Read one setting at *@at: 'key'='value', 'key'= or the older 'key=value'.
 * @key, @value: as long as the text; @value_at: receives the value, or NULL for a key written alone.
 * Return: 1, or 0 when the text is not git's.
 */
static int contain_parameter_next(const char **at, char *key, char *value, const char **value_at)
{
 char *equals;

 if (!contain_sq_word(at, key))
  return 0;
 if (contain_word_ends(**at)) {
  equals = strchr(key, '=');
  if (equals)
   *equals++ = '\0';
  *value_at = equals;
  return 1;
 }
 if (*(*at)++ != '=')
  return 0;
 *value_at = NULL;
 if (contain_word_ends(**at))
  return 1;
 *value_at = value;
 return contain_sq_word(at, value) && contain_word_ends(**at);
}

/** contain_exported_parameters - The identity's keys among what `git -c` exported in GIT_CONFIG_PARAMETERS. */
static int contain_exported_parameters(const char *text, ContainExported *e)
{
 const char *value_at;
 char *key, *value;
 int rc = 0;

 if (!text)
  return 0;
 key = malloc(strlen(text) + 1);
 value = malloc(strlen(text) + 1);
 if (!key || !value)
  rc = -1;
 while (rc == 0) {
  while (isspace((unsigned char)*text))
   text++;
  if (!*text || !contain_parameter_next(&text, key, value, &value_at))
   break;
  rc = contain_exported_keep(e, key, value_at);
 }
 free(key);
 free(value);
 return rc;
}

/**
 * contain_exported_room - The entries that what `git -c` exported in @from can become: a key and a value for each setting.
 * Those of GIT_CONFIG_COUNT are entries of @from already.
 */
static size_t contain_exported_room(char *const *from)
{
 const char *text = contain_env_value(from, CONTAIN_GIT_PARAMETERS);
 size_t quotes = 0;

 for (; text && *text; text++)
  quotes += *text == '\'';
 return quotes;                          /* no setting is written with fewer than two */
}

/**
 * contain_env_add_exported_identity - The identity among the settings of git the user exported.
 * @vec, @n: the vector, the sandbox's and the handed settings in it already; @from: the editor's environment;
 * @facts: they are for the git that is asked what the user's own git reads.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: with GIT_CONFIG_COUNT or `git -c` exported, a commit of the assistant or of the review
 * names who their own git would name, and the editor says the same.  They come after the handed identity,
 * GIT_CONFIG_PARAMETERS after GIT_CONFIG_COUNT, so what wins in their terminal wins here.  An empty value is
 * passed as it is: it sends git back to user.*.
 */
static int contain_env_add_exported_identity(char **vec, size_t *n, char *const *from, int facts)
{
 const int settings = contain_env_settings(vec);
 ContainExported e = { { NULL }, vec, n, settings, facts };
 int i, rc;

 rc = contain_exported_counted(from, &e);
 if (rc == 0)
  rc = contain_exported_parameters(contain_env_value(from, CONTAIN_GIT_PARAMETERS), &e);
 if (rc == 0)
  rc = contain_exported_give(&e);
 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++)
  free(e.last[i]);
 if (rc != 0 || e.at == settings)
  return rc;
 return contain_env_set_made(vec, n, wpe_fmt_dup(CONTAIN_GIT_SETTING_COUNT "=%d", e.at));
}

/** contain_commits - Is @p a git that commits for the user: git work of the assistant, or the review's own commit and its hooks? */
static int contain_commits(const WpeContainProfile *p)
{
 if (p->view != WPE_CONTAIN_VIEW_GIT)
  return p->with_git;
 return p->git_form == WPE_CONTAIN_FORM_COMMIT || p->git_form == WPE_CONTAIN_FORM_HOOKS;
}

/**
 * contain_env_add_identity - The identity git would commit as, for a git that commits and nothing else.
 * @vec, @n: the vector, git's settings in it already; @p: the profile; @in_sandbox: the command runs in namespaces.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a commit the assistant makes in a repository, and the one the review makes at `c`, carry
 * the name and address their own git uses there, even though the sandbox's home is empty and shows none of the
 * files ~/.gitconfig includes.  A plain command, a hook of the editor's, an engine and the editor's other git
 * starts get nothing, and neither does a command that is not in the sandbox: its home is the
 * user's own and git reads their configuration by itself, repository by repository.  An exported value
 * that is not empty is kept, each name on its own.  They are handed as settings after those the
 * sandbox gives git and not as GIT_AUTHOR_* and GIT_COMMITTER_*, so what a command itself says
 * (git -c user.email=...) wins as it does in the user's terminal.
 */
static int contain_env_add_identity(char **vec, size_t *n, const WpeContainProfile *p, int in_sandbox)
{
 int i, settings = contain_env_settings(vec), handed = 0;

 if (!in_sandbox || !contain_commits(p))
  return 0;
 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++) {
  if (!contain_identity[i])
   continue;
  if (contain_env_add_setting(vec, n, settings + handed, wpe_git_identity_keys[i], contain_identity[i]) != 0)
   return -1;
  handed++;
 }
 if (handed == 0)
  return 0;
 contain_env_drop_empty_identity(vec, n);
 return contain_env_set_made(vec, n, wpe_fmt_dup(CONTAIN_GIT_SETTING_COUNT "=%d", settings + handed));
}

/** contain_list_len - The entries of a NULL-terminated list. */
static size_t contain_list_len(const char *const *list)
{
 size_t i = 0;

 while (list[i])
  i++;
 return i;
}

/**
 * contain_env_room - The entries the owner adds to the environment of @p, counted from what it adds.
 * @p: the profile.  Return: the room to keep beside the editor's own entries, with the end of the vector.
 *
 * The count is the sum of every list the extras can give (the sandbox's, git work's, the editor's git's
 * and the facts' lists) and of the owner's own entries, so a list that grows is room that grows with it.
 */
static size_t contain_env_room(const WpeContainProfile *p)
{
 return CONTAIN_ENV_OWN_ENTRIES + CONTAIN_ENV_REPO_ENTRIES + CONTAIN_ENV_IDENTITY_ENTRIES + CONTAIN_ENV_END_ENTRY +
        contain_list_len(contain_sandbox_env) + contain_list_len(contain_git_work_env) +
        contain_list_len(contain_git_facts_env) + contain_list_len(contain_git_view_env(p)) +
        2 * (CONTAIN_GIT_EVENTS + contain_hook_names_n);        /* a key and a value for each switch */
}

/** wpe_contain_test_env_make - The environment of @p as a command in namespaces (@in_sandbox) or not has it, for the unit tests. */
char **wpe_contain_test_env_make(const WpeContainProfile *p, char *const *from, const char *workspace, int in_sandbox)
{
 return contain_env_build(p, from, workspace, in_sandbox);
}

/** wpe_contain_test_env_room - contain_env_room for the unit tests. */
size_t wpe_contain_test_env_room(const WpeContainProfile *p)
{
 return contain_env_room(p);
}

/**
 * contain_env_add_extras - The entries the owner makes up for a profile.
 * @vec, @n: the vector under construction; @p: the profile; @from: the editor's
 * environment; @workspace: where the command works; @in_sandbox: it runs in namespaces.
 * Return: 0, or -1 out of memory.
 */
static int contain_env_add_extras(char **vec, size_t *n, const WpeContainProfile *p,
                                  char *const *from, const char *workspace, int in_sandbox)
{
 if (in_sandbox && contain_env_append_list(vec, n, contain_sandbox_env) != 0)
  return -1;
 if (in_sandbox && p->with_git && p->view != WPE_CONTAIN_VIEW_GIT &&
     contain_env_append_list(vec, n, contain_git_work_env) != 0)
  return -1;
 if (p->view == WPE_CONTAIN_VIEW_GIT &&
     contain_env_append_list(vec, n, p->facts ? contain_git_facts_env : contain_git_view_env(p)) != 0)
  return -1;
 if (contain_env_add_identity(vec, n, p, in_sandbox) != 0)
  return -1;
 if ((p->facts || contain_commits(p)) && contain_env_add_exported_identity(vec, n, from, p->facts) != 0)
  return -1;
 if (contain_runs_no_hooks(p, in_sandbox) && contain_env_add_hooks_off(vec, n) != 0)   /* after the settings above */
  return -1;
 if (p->view != WPE_CONTAIN_VIEW_GIT)
  return 0;
 return in_sandbox ? contain_env_add_repo(vec, n, workspace) : 0;
}

/* ---- the report ----------------------------------------------------------- */

/* What a list entry needs besides its own bytes: the comma before it. */
#define CONTAIN_LIST_SEPARATOR_ROOM 1

/**
 * contain_list_add - Add one prefix to a comma list for the report.
 * @list: the list being built; @tok: the prefix.
 *
 * A prefix that does not fit is left out whole, so the report never shows a
 * name that is not the one the user wrote; the entries before it stay.
 */
static void contain_list_add(WpeFmtText *list, const char *tok)
{
 if (wpe_fmt_room(list) < strlen(tok) + CONTAIN_LIST_SEPARATOR_ROOM)
  return;
 if (wpe_fmt_len(list) > 0)
  (void) wpe_fmt_add_block(list, ",%s", tok);
 else
  (void) wpe_fmt_add_block(list, "%s", tok);
}

/**
 * contain_collect_pass - Which test-seam prefixes are in force and which were refused.
 * @r: the report to fill.
 */
static void contain_collect_pass(WpeContainReport *r)
{
 const char *c = getenv(WPE_CONTAIN_ENV_PASS);
 char tok[CONTAIN_VARNAME_LIMIT];
 WpeFmtText pass, refused;
 int rc;

 wpe_fmt_begin_block(&pass, r->pass, sizeof r->pass);
 wpe_fmt_begin_block(&refused, r->refused, sizeof r->refused);
 while (c && (rc = contain_word_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END) {
  if (rc == CONTAIN_WORD_TOO_LONG)
   continue;
  if (contain_pass_prefix_refused(tok))
   contain_list_add(&refused, tok);
  else
   contain_list_add(&pass, tok);
 }
}

/**
 * contain_pasta_ready - Can this system give @p a network of its own that reaches something?
 * @p: the profile; @sys: what the system gives.
 * Return: 1 when pasta is there and, for a command of the assistant's tools, the helper
 * (which sets no_new_privs on the command, as pasta cannot start one that has it) is too.
 * An engine runs without the helper: its prompt is its standard input, which the helper's
 * channel takes, and bubblewrap sets no_new_privs on it itself.
 */
static int contain_pasta_ready(const WpeContainProfile *p, const WpeContainSystem *sys)
{
 if (p->view == WPE_CONTAIN_VIEW_HOST)
  return sys->pasta;
 return sys->pasta && sys->supervised;
}

/* The user said, in a question that named it, that the hooks run on his own files: the hooks form is then
   started with no copy.  Set by the review's commit for the one start it asked about. */
static int contain_hooks_real;

/**
 * contain_in_namespaces - Does @p's command run in namespaces on this system?
 * @p: the profile; @sys: what the system gives.
 * Return: 1 when the profile has a view, the mode allows it and bwrap works.
 * Off is the environment and the limits alone.  The hooks he agreed to run on
 * his own files have no view: the one they have is the private copy.
 */
static int contain_in_namespaces(const WpeContainProfile *p, const WpeContainSystem *sys)
{
 if (p->git_form == WPE_CONTAIN_FORM_HOOKS && contain_hooks_real)
  return 0;
 if (p->view == WPE_CONTAIN_VIEW_NONE || contain_mode_of(p) == WPE_CONTAIN_MODE_OFF || !sys->namespaces)
  return 0;
 if (contain_net_in_force(p, sys) == WPE_CONTAIN_NET_USER)
  return 1;                             /* no network is made for it: bubblewrap alone holds its files */
 if (p->view == WPE_CONTAIN_VIEW_HOST)
  return contain_pasta_ready(p, sys);   /* an engine whose network cannot be made (no pasta) runs as it did, and the report says so: with none it would have no network at all */
 return 1;
}

/**
 * contain_net_in_force - The network a profile really gets: the open network
 * and the endpoint need pasta and the helper (pasta cannot start its command
 * once no_new_privs is set on it, so the helper sets the flag on the command
 * instead), and without them the command gets none (loopback only), never the
 * host's.  Only the user's own hosted command has the host's, because its
 * profile says so.
 */
static int contain_net_in_force(const WpeContainProfile *p, const WpeContainSystem *sys)
{
 if (p->net == WPE_CONTAIN_NET_USER)
  return WPE_CONTAIN_NET_USER;
 if (p->net == WPE_CONTAIN_NET_OPEN && contain_pasta_ready(p, sys))
  return WPE_CONTAIN_NET_OPEN;
 if (p->net == WPE_CONTAIN_NET_ENDPOINT && contain_pasta_ready(p, sys))
  return WPE_CONTAIN_NET_ENDPOINT;
 return WPE_CONTAIN_NET_OFF;
}

#define CONTAIN_RESOLV_KEY  "nameserver"

/* ---- names on the open network ---------------------------------------------------- */

#define CONTAIN_DNS_SUB       "ai-names"
#define CONTAIN_DNS_FILE_FORWARD "forward"
#define CONTAIN_DNS_FILE_EMPTY   "empty"
#define CONTAIN_DNS_TEXT_FORWARD "nameserver " CONTAIN_DNS_ADDR "\n"
#define CONTAIN_DNS_TEXT_EMPTY   "# no name server: a name is not looked up here, an address is used as it is\n"
#define CONTAIN_DNS_OWN_TEMPLATE "xwpe-names-XXXXXX"
#define CONTAIN_DNS_PRIVATE    "/run"
#define CONTAIN_DNS_FILE_MAX   256     /* the room a resolver file of ours is read in: it is shorter */
#define CONTAIN_DNS_PROBE_HOST "127.0.0.1"
#define CONTAIN_DNS_LINKS_MAX  8
/* What the walk of the resolver file ends in. */
#define CONTAIN_DNS_BIND       0       /* a file to bind our own over */
#define CONTAIN_DNS_NOTHING    1       /* nothing there: the command reads no file */
#define CONTAIN_DNS_CANNOT    (-1)     /* a folder, a device, too many links: the network cannot stay open */
#define CONTAIN_DNS_UNTRUSTED (-2)     /* the walk ends or passes where a command can write: its text is not the system's */
#define CONTAIN_DNS_LINE_MAX   256
#define CONTAIN_DNS_TOKEN_MAX  64      /* a word of a resolver line: "%63s" with its end; one that fills it is no address */
#define CONTAIN_DNS_WORD_MAX   80
#define CONTAIN_WORD_WEB          "web"
#define CONTAIN_WORD_WEB_ADDRESSES "web(addresses)"
#define CONTAIN_WORD_WEB_NONE     "web(no network)"

/** contain_dns_first_ipv4 - The first IPv4 "nameserver" of the file @resolv, as text, or none.
 * Return: 1 when there is one (@out holds it).  A line that is not a plain IPv4 address (an IPv6
 * server, a comment, 0.0.0.0) is not one: the sandbox has only IPv4. */
static int contain_dns_first_ipv4(const char *resolv, char *out, size_t n)
{
 FILE *fp = fopen(resolv, "r");
 char line[CONTAIN_DNS_LINE_MAX];
 int found = 0, tail = 0;

 if (!fp)
  return 0;
 while (!found && fgets(line, sizeof line, fp)) {
  size_t len = strlen(line);
  int whole = (len > 0 && line[len - 1] == '\n') || feof(fp);
  char key[32], addr[CONTAIN_DNS_TOKEN_MAX];
  struct in_addr in;

  if (tail) {              /* the rest of a line longer than the buffer: never read as a line of its own */
   tail = !whole;
   continue;
  }
  tail = !whole;
  if (tail || line[strspn(line, " \t")] == '#' || line[strspn(line, " \t")] == ';')
   continue;               /* a comment, or a line too long to be a server's */
  if (sscanf(line, "%31s %63s", key, addr) != 2 || strcmp(key, CONTAIN_RESOLV_KEY) != 0)
   continue;
  if (inet_pton(AF_INET, addr, &in) == 1 && in.s_addr != 0)
   found = wpe_fmt_whole(out, n, "%s", addr) == WPE_FMT_OK;
 }
 fclose(fp);
 return found;
}

/**
 * contain_dns_in_private - Does @path lie in /run, the folder the sandbox makes empty for the system's runtime files?
 *
 * Only /run: a resolver file that a link sends there (systemd-resolved's, resolvconf's) is made in the sandbox
 * where nothing is.  /tmp and /var/tmp are empty too, but the user's workspace may be shown there, and a file
 * bound at a path that is not there would be made in it; a link that ends there is bound only where the file is.
 */
static int contain_dns_in_private(const char *path)
{
 return strcmp(path, CONTAIN_DNS_PRIVATE) != 0 && contain_inside(path, CONTAIN_DNS_PRIVATE);
}

static char contain_dns_trust_seam[WPE_PATH_SIZE];     /* the tests: the one folder that counts as the system's, "" for none */

/**
 * contain_dns_plain - Write @path without its "." and ".." components, as text only (no link is followed).
 * @path: an absolute path; @out, @n: receive it.  Return: 0, or -1 when it does not fit or is not absolute.
 *
 * The system's own links climb ("../run/systemd/resolve/stub-resolv.conf"): the place they name is the one the
 * text says once the climb is made, and the real place is judged on its own as the walk goes on.
 */
static int contain_dns_plain(const char *path, char *out, size_t n)
{
 size_t len = 0;
 const char *p = path;

 if (path[0] != '/' || n < 2)
  return -1;
 out[0] = '\0';
 while (*p) {
  size_t part;

  while (*p == '/')
   p++;
  part = strcspn(p, "/");
  if (part == 0)
   break;
  if (part == 1 && p[0] == '.') {
   p += part;
   continue;
  }
  if (part == 2 && p[0] == '.' && p[1] == '.') {
   while (len > 0 && out[len - 1] != '/')
    len--;
   if (len > 0)
    len--;
   out[len] = '\0';
   p += part;
   continue;
  }
  if (len + 1 + part >= n)
   return -1;
  out[len++] = '/';
  memcpy(out + len, p, part);
  len += part;
  out[len] = '\0';
  p += part;
 }
 if (len == 0) {
  out[0] = '/';
  out[1] = '\0';
 }
 return 0;
}

/** contain_dns_in_a_grant - Does @path lie in a folder the user granted? */
static int contain_dns_in_a_grant(const char *path)
{
 char **dirs;
 int n, i, found = 0;

 if (!contain_grants_fn)
  return 0;
 n = contain_grants_fn(&dirs);
 for (i = 0; i < n; i++) {
  if (contain_inside(path, dirs[i]))
   found = 1;
  free(dirs[i]);
 }
 free(dirs);
 return found;
}

/**
 * contain_dns_command_writes - Is @path in a place the view shows a command writable?
 * @path: a plain absolute path.
 *
 * The workspace, the editor's rooms, the folders the user granted and those a lane gives to write.
 */
static int contain_dns_command_writes(const char *path)
{
 char here[WPE_PATH_SIZE];
 const char *workspace = contain_dns_start[0] ? contain_dns_start : getcwd(here, sizeof here);
 char given[WPE_PATH_SIZE];
 size_t i;

 if (contain_writable_place_holds(path, workspace) || contain_dns_in_a_grant(path))
  return 1;
 for (i = 0; contain_lane && i < contain_lane->rw.n; i++)
  if (contain_real(contain_lane->rw.v[i], given, sizeof given) == 0 && contain_inside(path, given))
   return 1;
 return 0;
}

/**
 * contain_dns_trusted_place - May the text of a resolver file at @path be taken as the system's?
 * @path: a place the walk of the file passes or ends in.
 *
 * What a command can have written is not trusted, whether the file is there or not, since the address read
 * from it decides where the next start forwards names.  Judged by what is true of the place, never by its
 * name (WSL keeps the file in /mnt/wsl, Guix in /gnu/store): it is not the workspace, the editor's rooms or a
 * folder the user granted (the places a view shows writable), and the user of the editor can change no part
 * of it (no file or folder of theirs, none they may write, from the root down), so a service that is not root
 * (systemd-resolved's folder in /run) is as good as root's.  When the editor itself runs as root every
 * place is writable by it, and only the exclusion of the places a view shows writable decides.
 */
static int contain_dns_trusted_place(const char *path)
{
 char plain[WPE_PATH_SIZE];

 if (contain_dns_plain(path, plain, sizeof plain) != 0)
  return 0;
 if (contain_dns_trust_seam[0])
  return contain_inside(plain, contain_dns_trust_seam);
 if (contain_dns_command_writes(plain))
  return 0;
 if (geteuid() == 0)
  return 1;
 return wpe_places_user_cannot_write(plain);
}

/**
 * contain_dns_step - Take one link of the resolver file: where its text leads, with the folder it lies
 * in made real (so a "/var/run" or a climb out of /etc is the folder the sandbox will make).
 * @link: the link; @out, @n: receive the path.
 * Return: 0, or -1 when the link cannot be read, its folder does not exist or the path does not fit.
 */
static int contain_dns_step(const char *link, char *out, size_t n)
{
 char text[WPE_PATH_SIZE], joined[WPE_PATH_SIZE], real[WPE_PATH_SIZE], folder[WPE_PATH_SIZE];
 ssize_t len = readlink(link, text, sizeof text - 1);
 char *slash;
 int made;

 if (len <= 0)
  return -1;
 text[len] = '\0';
 made = WPE_FMT_WHOLE(folder, "%s", link);
 slash = strrchr(folder, '/');
 if (made != WPE_FMT_OK || !slash)
  return -1;
 *slash = '\0';
 if (text[0] == '/')
  made = WPE_FMT_WHOLE(joined, "%s", text);
 else
  made = WPE_FMT_WHOLE(joined, "%s/%s", folder, text);
 if (made != WPE_FMT_OK)
  return -1;
 slash = strrchr(joined, '/');
 if (!slash)
  return -1;
 *slash = '\0';
 if (!contain_dns_trusted_place(joined[0] ? joined : "/"))
  return CONTAIN_DNS_UNTRUSTED;      /* the link leads through a place a command can write, whatever it leads to now */
 if (!realpath(joined[0] ? joined : "/", real))
  return errno == ENOENT ? CONTAIN_DNS_NOTHING : -1;
 if (strcmp(real, "/") == 0)
  real[0] = '\0';
 return wpe_fmt_whole(out, n, "%s/%s", real, slash + 1) == WPE_FMT_OK ? 0 : -1;
}

/**
 * contain_dns_target - Where the resolver file is bound inside, as the sandbox will see /etc/resolv.conf.
 * @resolv: the path the command reads it at; @out, @n: receive the place.
 * Return: CONTAIN_DNS_BIND (our file is bound at @out), CONTAIN_DNS_NOTHING (the path ends at nothing:
 * no file there, so the command reads none), or CONTAIN_DNS_CANNOT (it ends in something we cannot
 * put our file over: the network cannot stay open).
 *
 * A regular file is bound over itself, wherever it is.  A link is followed (at most CONTAIN_DNS_LINKS_MAX,
 * relative ones against their folder) to its end: a regular file there is bound over, and a place in a
 * folder the sandbox empties is bound even where nothing is yet (never on a link: bubblewrap refuses one).
 * A path that ends where nothing exists, or a folder or a device, or one link more than the limit, ends
 * the walk with the answer its kind gives.
 */
static int contain_dns_target(const char *resolv, char *out, size_t n)
{
 char here[WPE_PATH_SIZE], next[WPE_PATH_SIZE];
 struct stat st;
 int followed = 0, rc;

 if (WPE_FMT_WHOLE(here, "%s", resolv) != WPE_FMT_OK)
  return CONTAIN_DNS_CANNOT;
 for (;;) {
  if (!contain_dns_trusted_place(here))
   return CONTAIN_DNS_UNTRUSTED;
  if (followed > 0 && contain_dns_in_private(here))
   break;
  if (lstat(here, &st) != 0)
   return errno == ENOENT || errno == ENOTDIR ? CONTAIN_DNS_NOTHING : CONTAIN_DNS_CANNOT;
  if (S_ISREG(st.st_mode))
   break;
  if (!S_ISLNK(st.st_mode) || followed == CONTAIN_DNS_LINKS_MAX)
   return CONTAIN_DNS_CANNOT;
  rc = contain_dns_step(here, next, sizeof next);
  if (rc != 0)
   return rc == -1 ? CONTAIN_DNS_CANNOT : rc;
  followed++;
  memcpy(here, next, sizeof here);
 }
 if (wpe_fmt_whole(out, n, "%s", here) != WPE_FMT_OK)
  return CONTAIN_DNS_CANNOT;
 return CONTAIN_DNS_BIND;
}

/* The folder of this process the resolver file is kept in when the editor has no state folder (a lane, the
   face of xwpe-contain): made below the temporary folder on first use, taken away at the end. */
static char contain_dns_own[WPE_PATH_SIZE];
static pid_t contain_dns_own_maker;      /* the process that made it: only that one takes it away */

/* The paths the end of the process takes away, kept as text so a signal's end can do it too: first the files
   (the two resolver files and the git note), then the folders that hold them. */
#define CONTAIN_DNS_OWN_FILES 3
#define CONTAIN_DNS_OWN_PATHS 5
#define CONTAIN_GIT_NOTE_SUB "bin"
#define CONTAIN_GIT_NOTE_NAME "git"
static char contain_dns_own_paths[CONTAIN_DNS_OWN_PATHS][WPE_PATH_SIZE];

/** contain_dns_own_name_paths - Write down the paths of the files and the folder the end takes away. */
static void contain_dns_own_name_paths(void)
{
 char dir[WPE_PATH_SIZE];

 if (wpe_path_join(dir, sizeof dir, contain_dns_own, CONTAIN_DNS_SUB) != 0)
  return;
 if (wpe_path_join(contain_dns_own_paths[0], WPE_PATH_SIZE, dir, CONTAIN_DNS_FILE_FORWARD) != 0)
  contain_dns_own_paths[0][0] = '\0';
 if (wpe_path_join(contain_dns_own_paths[1], WPE_PATH_SIZE, dir, CONTAIN_DNS_FILE_EMPTY) != 0)
  contain_dns_own_paths[1][0] = '\0';
 if (wpe_path_copy(contain_dns_own_paths[3], WPE_PATH_SIZE, dir) != 0)
  contain_dns_own_paths[3][0] = '\0';
 if (wpe_path_join(dir, sizeof dir, contain_dns_own, CONTAIN_GIT_NOTE_SUB) != 0)
  return;
 if (wpe_path_join(contain_dns_own_paths[2], WPE_PATH_SIZE, dir, CONTAIN_GIT_NOTE_NAME) != 0)
  contain_dns_own_paths[2][0] = '\0';
 if (wpe_path_copy(contain_dns_own_paths[4], WPE_PATH_SIZE, dir) != 0)
  contain_dns_own_paths[4][0] = '\0';
}

/** contain_dns_own_signal - An end by a signal: take the folder away as the ordinary end does, then die of the signal. */
static void contain_dns_own_signal(int sig)
{
 contain_dns_own_drop();
 signal(sig, SIG_DFL);
 raise(sig);
}

/**
 * contain_dns_own_register - See to the end of the folder just made: at the process's ordinary end, and at
 * the end a signal brings where the process has no handler of its own for it (the editor has; a lane has not).
 */
static void contain_dns_own_register(void)
{
 static const int signals[] = { SIGTERM, SIGINT, SIGHUP };
 static int registered;
 struct sigaction have, ours;
 size_t i;

 if (registered)
  return;                        /* a folder made anew: its end is seen to already */
 registered = 1;
 atexit(contain_dns_own_drop);
 memset(&ours, 0, sizeof ours);
 ours.sa_handler = contain_dns_own_signal;
 sigemptyset(&ours.sa_mask);
 for (i = 0; i < sizeof signals / sizeof signals[0]; i++)
  if (sigaction(signals[i], NULL, &have) == 0 && have.sa_handler == SIG_DFL)
   sigaction(signals[i], &ours, NULL);
}

/**
 * contain_dns_own_base - The folder the private folder of this process is made in.
 * @out, @n: receive it.  Return: 1 when there is one, else 0.
 *
 * The user's temporary folder, or where a command could write in that one (a project that keeps $TMPDIR
 * inside itself) the first of the system's that no command can: what lies in our folder is shown to the
 * command to read, and the end of the process follows its path to take it away.
 */
static int contain_dns_own_base(char *out, size_t n)
{
 size_t i;

 if (wpe_tmp_base(out, n) < 0)
  return 0;
 for (i = 0; contain_dns_command_writes(out) && contain_lock_scratch[i]; i++)
  if (wpe_path_copy(out, n, contain_lock_scratch[i]) != 0)
   return 0;
 return !contain_dns_command_writes(out);
}

/**
 * contain_dns_own_folder - The private folder of this process for the resolver file, made on first use.
 * @out, @n: receive it.  Return: 1 when there is one, else 0.
 */
static int contain_dns_own_folder(char *out, size_t n)
{
 char base[WPE_PATH_SIZE], tpl[WPE_PATH_SIZE];

 if (contain_dns_own[0] && contain_dns_command_writes(contain_dns_own))
  contain_dns_own_drop();        /* made before this start's places were known: they hold it, so another is made */
 if (!contain_dns_own[0]) {
  if (!contain_dns_own_base(base, sizeof base) || wpe_path_join(tpl, sizeof tpl, base, CONTAIN_DNS_OWN_TEMPLATE) != 0 ||
      !mkdtemp(tpl) || wpe_path_copy(contain_dns_own, sizeof contain_dns_own, tpl) != 0)
   return 0;
  contain_dns_own_maker = getpid();
  contain_dns_own_name_paths();
  contain_dns_own_register();    /* whoever makes the folder sees to its end, with a tracked run or without */
 }
 return wpe_path_copy(out, n, contain_dns_own) == 0;
}

/**
 * contain_dns_own_drop - Take away the files and the folders of contain_dns_own_folder, at the end of the
 * process (and at a signal's end: only calls a signal may make).
 */
static void contain_dns_own_drop(void)
{
 int i;

 if (!contain_dns_own[0] || getpid() != contain_dns_own_maker)
  return;     /* a child of the process that made the folder inherits this handler and must leave the folder to its parent */
 for (i = 0; i < CONTAIN_DNS_OWN_PATHS; i++)
  if (contain_dns_own_paths[i][0]) {
   if (i < CONTAIN_DNS_OWN_FILES)
    unlink(contain_dns_own_paths[i]);
   else
    rmdir(contain_dns_own_paths[i]);
  }
 rmdir(contain_dns_own);
 contain_dns_own[0] = '\0';
}

/* What the command's git says where the repository is shown read-only.  Git's exit code is kept.

   First the program takes its own folder off the PATH, however an entry spells it, and leaves every
   other entry as it was (an empty one stays the current folder).  The git it runs may be the user's
   own shim, which drops its folder and runs the next git: with this folder still there, that is this
   program again, without end.  A hook or an alias that runs git gets the real one, which is fine.
   Every variable of the program has a name of its own, so a variable the user exported reaches
   aliases and hooks unchanged.

   The sentence is printed only when it is true: git was asked for one of the commands below, which
   change the repository, that repository cannot be written, and git failed.  In every other case git
   takes the program's place: whoever ends it by its process id ends git itself, and it gets the
   signals and descriptors it would have had.  The program stays only for a command that cannot
   change anything, with git in the foreground: no background job, which a shell starts with the
   interrupt and quit signals ignored, and no descriptor of the command's taken.

   Where git work runs in a folder below the top of its repository, the files outside the folder are
   read-only: a checkout or a switch to a commit that differs from HEAD there would move HEAD, leave
   those files old and end with 0.  Such a call starts nothing.  A word is a commit when git says so,
   or when a remote's branch of that name would be taken for it.  Three more start nothing, since what
   they leave cannot be put right by the command that undoes them: a stash that takes or brings changes
   outside (the folder's part goes into it, and pop then refuses), files outside taken from a commit
   (they stay staged), and a bisect (it changes from commit to commit).  An alias is read as the words
   it stands for; one that starts a shell reaches git's own folder first and is not seen here: the
   editor looks at HEAD after the command. */
#define CONTAIN_GIT_GUARD_TEXT \
 /* git with the call's own options before the command, asked in silence */ \
 "xwpe_ask() { eval \"git $xwpe_pre --no-literal-pathspecs \\\"\\$@\\\"\" </dev/null 2>/dev/null; }\n" \
 "xwpe_commit() {\n" /* the commit a word names, in xwpe_s */ \
 " xwpe_w=$1; [ \"$1\" = - ] && xwpe_w='@{-1}'\n" \
 " case $xwpe_w in\n" \
 "  *...*) xwpe_l=${xwpe_w%%...*} xwpe_r=${xwpe_w#*...}\n" \
 "   xwpe_s=$(xwpe_ask merge-base \"${xwpe_l:-HEAD}\" \"${xwpe_r:-HEAD}\") ;;\n" \
 "  *) xwpe_s=$(xwpe_ask rev-parse -q --verify \"$xwpe_w\") &&\n" \
 "   xwpe_s=$(xwpe_ask rev-parse -q --verify \"$xwpe_s^{commit}\") ;;\n" \
 " esac\n" \
 "}\n" \
 "xwpe_differs() {\n" /* does the commit the word names differ from HEAD outside the folder? */ \
 " xwpe_commit \"$1\" || xwpe_s=$(xwpe_ask for-each-ref '--format=%(objectname)' \"refs/remotes/*/$1\")\n" \
 " for xwpe_c in $xwpe_s; do\n" \
 "  xwpe_ask diff --no-ext-diff --no-relative --quiet HEAD \"$xwpe_c\" -- ':(top)' \":(top,exclude,literal)$xwpe_sub\" " \
 ">/dev/null || return 0\n" \
 " done\n" \
 " return 1\n" \
 "}\n" \
 "xwpe_beyond() {\n" /* is one of the names read a file outside the folder? */ \
 " while IFS= read -r xwpe_l; do\n" \
 "  case $xwpe_l in \"$xwpe_sub\"/*|\\\"\"$xwpe_sub\"/*) ;; *) return 0 ;; esac\n" \
 " done\n" \
 " return 1\n" \
 "}\n" \
 "xwpe_reach() {\n" /* does a file outside the folder differ, for this diff? */ \
 " xwpe_ask -c core.quotePath=false diff --no-ext-diff --no-relative --name-only \"$@\" | xwpe_beyond\n" \
 "}\n" \
 "xwpe_file() { eval \"xwpe_f$xwpe_i=\\$1\"; xwpe_files=\"$xwpe_files \\\"\\$xwpe_f$xwpe_i\\\"\"; }\n" \
 "xwpe_checkout() {\n" \
 " xwpe_i=0 xwpe_word= xwpe_files= xwpe_take= xwpe_dash= xwpe_odd= xwpe_orphan=\n" \
 " for xwpe_a do\n" \
 "  xwpe_i=$((xwpe_i+1))\n" \
 "  [ -n \"$xwpe_dash\" ] && { xwpe_file \"$xwpe_a\"; continue; }\n" \
 "  [ -n \"$xwpe_take\" ] && { xwpe_take=; continue; }\n" /* the new branch's name */ \
 "  case $xwpe_a in\n" \
 "   --) [ $xwpe_name = switch ] || xwpe_dash=1 ;;\n" \
 "   --ours|--theirs|--pathspec-from-file*|--patch|--help|-h) return 1 ;;\n" /* HEAD stays */ \
 "   --quiet|--force|--merge|--progress|--no-progress|--guess|--no-guess|--detach) ;;\n" \
 "   --track|--track=*|--no-track|--conflict=*|--discard-changes|--ignore-other-worktrees) ;;\n" \
 "   --overwrite-ignore|--no-overwrite-ignore|--recurse-submodules|--no-recurse-submodules) ;;\n" \
 "   --create=*|--force-create=*) ;;\n" \
 "   --create|--force-create) xwpe_take=1 ;;\n" \
 "   --orphan=*) xwpe_orphan=1 ;;\n" \
 "   --orphan) xwpe_orphan=1 xwpe_take=1 ;;\n" \
 "   --*) xwpe_odd=1 ;;\n" \
 "   -?*) xwpe_rest=${xwpe_a#-}\n" \
 "    while [ -n \"$xwpe_rest\" ]; do\n" \
 "     xwpe_c=${xwpe_rest%\"${xwpe_rest#?}\"}; xwpe_rest=${xwpe_rest#?}\n" \
 "     case $xwpe_c in\n" \
 "      q|f|m|t|d|l) ;;\n" \
 "      p) return 1 ;;\n" \
 "      b|B|c|C) [ -n \"$xwpe_rest\" ] || xwpe_take=1; xwpe_rest= ;;\n" \
 "      *) xwpe_odd=1 ;;\n" \
 "     esac\n" \
 "    done ;;\n" \
 "   *) if [ -z \"$xwpe_word\" ]; then xwpe_word=$xwpe_a; else xwpe_file \"$xwpe_a\"; fi ;;\n" \
 "  esac\n" \
 " done\n" \
 " if [ $xwpe_name = switch ] && [ -n \"$xwpe_orphan\" ]; then\n" /* it takes every file away */ \
 "  xwpe_ask ls-files -- ':(top)' \":(top,exclude,literal)$xwpe_sub\" | read -r xwpe_l; return\n" \
 " fi\n" \
 " [ -n \"$xwpe_word\" ] || return 1\n" \
 " if [ -n \"$xwpe_odd\" ]; then\n" /* an option not known here may take a word: any of them can be the commit */ \
 "  eval \"set -- \\\"\\$xwpe_word\\\" $xwpe_files\"\n" \
 "  for xwpe_a do xwpe_differs \"$xwpe_a\" && return 0; done\n" \
 "  return 1\n" \
 " fi\n" \
 " [ -n \"$xwpe_files\" ] || { xwpe_differs \"$xwpe_word\"; return; }\n" \
 " xwpe_commit \"$xwpe_word\" && eval \"xwpe_reach \\\"\\$xwpe_s\\\" -- $xwpe_files\" || return 1\n" \
 " xwpe_why=\"files outside the opened folder can only be read here; open $xwpe_top to change them\"\n" \
 "}\n" \
 "xwpe_stash() {\n" \
 " xwpe_i=0 xwpe_word= xwpe_files= xwpe_take= xwpe_dash= xwpe_new= xwpe_known=--exclude-standard xwpe_c=push\n" \
 " case ${1-} in\n" \
 "  pop|apply) shift\n" \
 "   for xwpe_a do case $xwpe_a in -*) ;; *) xwpe_word=$xwpe_a ;; esac; done\n" \
 "   case $xwpe_word in '') xwpe_word='stash@{0}' ;; *[!0-9]*) ;; *) xwpe_word=\"stash@{$xwpe_word}\" ;; esac\n" \
 "   xwpe_reach \"$xwpe_word^1\" \"$xwpe_word\" -- ':(top)' || return 1\n" \
 "   xwpe_why=\"this stash changes files outside the opened folder; open $xwpe_top to take it back\"\n" \
 "   return 0 ;;\n" \
 "  push|save) xwpe_c=$1; shift ;;\n" \
 "  ''|-*) ;;\n" \
 "  *) return 1 ;;\n" \
 " esac\n" \
 " for xwpe_a do\n" \
 "  xwpe_i=$((xwpe_i+1))\n" \
 "  [ -n \"$xwpe_dash\" ] && { xwpe_file \"$xwpe_a\"; continue; }\n" \
 "  [ -n \"$xwpe_take\" ] && { xwpe_take=; continue; }\n" /* the message */ \
 "  case $xwpe_a in\n" \
 "   --) xwpe_dash=1 ;;\n" \
 "   -p|--patch|-h|--help|--pathspec-from-file*) return 1 ;;\n" \
 "   --message) xwpe_take=1 ;;\n" \
 "   --include-untracked) xwpe_new=1 ;;\n" \
 "   --all) xwpe_new=1 xwpe_known= ;;\n" \
 "   --*|-m?*) ;;\n" \
 "   -*) case $xwpe_a in *u*) xwpe_new=1 ;; esac\n" \
 "    case $xwpe_a in *a*) xwpe_new=1 xwpe_known= ;; esac\n" \
 "    case $xwpe_a in *m) xwpe_take=1 ;; esac ;;\n" \
 "   *) [ $xwpe_c = save ] || xwpe_file \"$xwpe_a\" ;;\n" /* the words of save are its message */ \
 "  esac\n" \
 " done\n" \
 " [ -n \"$xwpe_files\" ] || xwpe_files=\"':(top)'\"\n" \
 " eval \"xwpe_reach HEAD -- $xwpe_files\" || { [ -n \"$xwpe_new\" ] &&\n" \
 "  eval \"xwpe_ask ls-files --others $xwpe_known --full-name -- $xwpe_files\" | xwpe_beyond; } || return 1\n" \
 " xwpe_why=\"this stash would take changes outside the opened folder, which can only be read here; \"\n" \
 " xwpe_why=\"${xwpe_why}stash this folder alone with git stash push -- . or open $xwpe_top\"\n" \
 "}\n" \
 "xwpe_bisect() {\n" \
 " case ${1-} in ''|log|view|visualize|terms|help|-h|--help) return 1 ;; esac\n" \
 " xwpe_why=\"git bisect changes to commits that can differ outside the opened folder; open $xwpe_top to run it\"\n" \
 "}\n" \
 "xwpe_outside() {\n" /* would this call leave files outside the folder half changed? */ \
 " xwpe_find \"$@\"\n" \
 " shift $xwpe_n\n" \
 " case $xwpe_name in\n" \
 "  ''|add|commit|diff|log|ls-files|rev-parse|show|status) return 1 ;;\n" \
 "  checkout|switch|stash|bisect) ;;\n" \
 "  *) [ $xwpe_deep -lt 5 ] && xwpe_c=$(xwpe_ask config --get \"alias.$xwpe_name\") || return 1\n" \
 "   case $xwpe_c in ''|!*) return 1 ;; esac\n" \
 "   xwpe_deep=$((xwpe_deep+1))\n" \
 "   set -f; eval \"set -- $xwpe_pre \\$xwpe_c \\\"\\$@\\\"\"; set +f\n" \
 "   xwpe_outside \"$@\"; return ;;\n" \
 " esac\n" \
 " [ \"$(xwpe_ask rev-parse --absolute-git-dir)\" -ef \"$xwpe_top/.git\" ] || return 1\n" /* another repository */ \
 " xwpe_why=\"" CONTAIN_GIT_OUTSIDE_WORDS "; open $xwpe_top to change to it\"\n" \
 " case $xwpe_name in stash|bisect) xwpe_$xwpe_name \"$@\" ;; *) xwpe_checkout \"$@\" ;; esac\n" \
 "}\n"
#define CONTAIN_GIT_NOTE_FMT \
 "#!/bin/sh\n" \
 "xwpe_keep= xwpe_sep= xwpe_rest=$PATH:\n" \
 "while [ -n \"$xwpe_rest\" ]; do\n" \
 " xwpe_e=${xwpe_rest%%%%:*}\n" \
 " xwpe_rest=${xwpe_rest#*:}\n" \
 " [ \"${xwpe_e:-.}\" -ef '%s' ] || { xwpe_keep=$xwpe_keep$xwpe_sep$xwpe_e; xwpe_sep=:; }\n" \
 "done\n" \
 "PATH=$xwpe_keep\n" \
 "xwpe_top='%s' xwpe_sub='%s'\n" /* where git work may not change files outside: the top and the folder */ \
 "xwpe_find() {\n" /* which git command is this? */ \
 " xwpe_name= xwpe_arg= xwpe_skip= xwpe_n=0 xwpe_pre=\n" /* xwpe_pre: the words before it, quoted for eval */ \
 " for xwpe_a do\n" \
 "  [ -n \"$xwpe_name\" ] && { xwpe_arg=$xwpe_a; break; }\n" \
 "  xwpe_n=$((xwpe_n+1))\n" \
 "  if [ -n \"$xwpe_skip\" ]; then xwpe_skip=\n" \
 "  else case $xwpe_a in\n" \
 "   -C|-c|--git-dir|--work-tree|--namespace|--config-env|--attr-source) xwpe_skip=1 ;;\n" \
 "   -h|--help|-v|--version|--exec-path|--html-path|--man-path|--info-path) break ;;\n" \
 "   -*) ;;\n" \
 "   *) xwpe_name=$xwpe_a; continue ;;\n" \
 "  esac; fi\n" \
 "  eval \"xwpe_p$xwpe_n=\\$xwpe_a\"; xwpe_pre=\"$xwpe_pre \\\"\\$xwpe_p$xwpe_n\\\"\"\n" \
 " done\n" \
 "}\n" \
 "%s" /* the guard of a branch change */ \
 "xwpe_locked() {\n" /* is this a command that changes a repository it cannot write? */ \
 " case $xwpe_name in\n" \
 "  add|am|checkout|cherry-pick|commit|fetch|gc|merge|mv|pull|rebase|reset|restore|revert|rm|switch) ;;\n" \
 "  update-index|update-ref) ;;\n" \
 "  stash) case $xwpe_arg in list|show) return 1 ;; esac ;;\n" \
 "  branch|tag) case $xwpe_arg in -d|-D|-m|-M|-a|-s|-f|-q|--delete|--move) ;; ''|-*) return 1 ;; esac ;;\n" \
 "  *) return 1 ;;\n" \
 " esac\n" \
 " xwpe_i=1 xwpe_total=$#\n" \
 " for xwpe_a do\n" /* keep the options before the name, which say which repository it is */ \
 "  [ $xwpe_i -lt $xwpe_n ] && set -- \"$@\" \"$xwpe_a\"\n" \
 "  xwpe_i=$((xwpe_i+1))\n" \
 " done\n" \
 " shift $xwpe_total\n" \
 " xwpe_d=$('%s' \"$@\" rev-parse --path-format=absolute --git-common-dir </dev/null 2>/dev/null) &&\n" \
 "  [ -d \"$xwpe_d\" ] && [ ! -w \"$xwpe_d/objects\" ]\n" \
 "}\n" \
 "xwpe_deep=0\n" \
 "[ -n \"$xwpe_top\" ] && xwpe_outside \"$@\" && { printf 'xwpe: %%s\\n' \"$xwpe_why\" >&2; exit 1; }\n" \
 "xwpe_find \"$@\"\n" \
 "xwpe_locked \"$@\" || exec '%s' \"$@\"\n" \
 "'%s' \"$@\"; xwpe_rc=$?\n" \
 "[ $xwpe_rc -ge 1 ] && [ $xwpe_rc -le 128 ] &&\n" /* 129 up: a usage error or a signal, nothing was tried */ \
 " echo 'xwpe: this repository is outside the workspace and is read-only here; commit in your own terminal.' >&2\n" \
 "exit $xwpe_rc\n"
#define CONTAIN_GIT_NOTE_MOST (6 * WPE_PATH_SIZE + 3072 + sizeof CONTAIN_GIT_GUARD_TEXT)

/**
 * contain_git_note_write - Make @file, a program that runs @git and says why a change did not happen.
 * @top, @sub: the repository above the opened folder and the folder's path in it where git work
 * may run there, else "".  Return: 0 made.
 */
static int contain_git_note_write(const char *file, const char *folder, const char *git, const char *top,
                                  const char *sub)
{
 char text[CONTAIN_GIT_NOTE_MOST];
 WpeFileOpOutcome mode;
 WpeSeen shown;               /* the program as just written: the change of mode is for that file only */

 if (strchr(git, '\'') || strchr(folder, '\'') || strchr(top, '\'') || strchr(sub, '\'') ||
     WPE_FMT_WHOLE(text, CONTAIN_GIT_NOTE_FMT, folder, top, sub, CONTAIN_GIT_GUARD_TEXT, git, git, git) != WPE_FMT_OK)
  return -1;
 if (contain_dns_file_holds(file, text))
  return 0;
 if (wpe_write_record_folder(folder) != 0 || wpe_journal_write_whole(file, text, strlen(text)) != 0 ||
     wpe_seen_look_name(file, 1, &shown) != 0)
  return -1;
 return wpe_fileop_chmod_shown(file, &shown, NULL, S_IRWXU, &mode) == 0 ? 0 : -1;
}

/**
 * contain_git_note_place - The program that stands before git on the PATH of a command whose repository
 * is read-only, made for this process.
 * @path: the command's PATH; @folder, @n: receive the folder to put first; @file, @fn: the program.
 * @top, @sub: as contain_git_note_write takes them.
 * Return: 1 when it is made, else 0 (git then fails with its own words).
 */
static int contain_git_note_place(const char *path, char *folder, size_t n, char *file, size_t fn,
                                  const char *top, const char *sub)
{
 char own[WPE_PATH_SIZE];
 char *git = path ? wpe_contain_resolve(CONTAIN_GIT_NOTE_NAME, path) : NULL;
 int made;

 made = git && contain_dns_own_folder(own, sizeof own) &&
        wpe_path_join(folder, n, own, CONTAIN_GIT_NOTE_SUB) == 0 &&
        wpe_path_join(file, fn, folder, CONTAIN_GIT_NOTE_NAME) == 0 &&
        contain_git_note_write(file, folder, git, top, sub) == 0;
 free(git);
 return made;
}

/**
 * contain_plan_git_note - Put the folder of the view's git note first on the command's PATH.
 * Return: 0, or -1 out of memory.
 */
static int contain_plan_git_note(WpeContainPlan *plan, const WpeContainView *v)
{
 const char *path = contain_env_value(plan->vec, "PATH");
 int folder = (int)(strrchr(v->git_note, '/') - v->git_note);
 size_t count = contain_argv_count(plan->vec), room;
 char *entry;
 int rc;

 if (!path)
  return 0;
 room = sizeof "PATH=:" + (size_t)folder + strlen(path);
 entry = malloc(room);
 if (!entry)
  return -1;
 rc = wpe_fmt_whole(entry, room, "PATH=%.*s:%s", folder, v->git_note, path) == WPE_FMT_OK
       ? contain_env_set(plan->vec, &count, entry) : -1;
 free(entry);
 return rc;
}

/**
 * contain_dns_place - The folder the resolver file is made in: the editor's state folder, else a private
 * one of this process.  Return: 1 and the folder in @out, or 0 when there is none.
 */
static int contain_dns_place(char *out, size_t n)
{
 if (contain_state[0])
  return wpe_path_copy(out, n, contain_state) == 0;
 return contain_dns_own_folder(out, n);
}

/** contain_dns_file_path - The path of the resolver file made for a mode, in the folder @place ("" for none). */
static void contain_dns_file_path(WpeContainDns *n, const char *place)
{
 char dir[WPE_PATH_SIZE];
 const char *leaf = CONTAIN_DNS_FILE_EMPTY;

 if (n->mode == WPE_CONTAIN_DNS_FORWARD)
  leaf = CONTAIN_DNS_FILE_FORWARD;
 n->file[0] = '\0';
 if (!place[0] || wpe_path_join(dir, sizeof dir, place, CONTAIN_DNS_SUB) != 0)
  return;
 if (wpe_path_join(n->file, sizeof n->file, dir, leaf) != 0)
  n->file[0] = '\0';
}

/**
 * contain_dns_decide - What the open network gives a command for names: the one decision.
 * @n: receives it; @resolv: the system's resolver file; @state: the editor's state folder, where the
 * file the command is shown is made ("" for none); @lookups_on: the setting.
 * Return: the mode.
 *
 * What the user gets: with lookups on, names resolve on every machine that lists an IPv4 resolver,
 * wherever it is (a loopback stub, the router, a VPN's, a public one), by one forwarded address and
 * nothing else of the machine reachable.  With lookups off, or with nothing to forward, a command asks
 * the empty file it is shown, is refused at once, and a numeric address still works.
 */
static int contain_dns_decide(WpeContainDns *n, const char *resolv, const char *place, int lookups_on,
                              int can_forward)
{
 int status;

 memset(n, 0, sizeof *n);
 n->mode = WPE_CONTAIN_DNS_NONE;
 status = contain_dns_target(resolv, n->target, sizeof n->target);
 n->sealed = status != CONTAIN_DNS_CANNOT && status != CONTAIN_DNS_UNTRUSTED;
 if (status != CONTAIN_DNS_BIND || !place[0]) {
  n->target[0] = '\0';
  n->why = CONTAIN_DNS_WHY_NO_FILE;
  if (status == CONTAIN_DNS_CANNOT)
   n->why = CONTAIN_DNS_WHY_LINK;
  else if (status == CONTAIN_DNS_UNTRUSTED)
   n->why = CONTAIN_DNS_WHY_WRITABLE;
  else if (status == CONTAIN_DNS_BIND) {
   n->sealed = 0;                       /* a file to cover and no place to make ours in */
   n->why = CONTAIN_DNS_WHY_NO_PLACE;
  }
  return n->mode;
 }
 if (!lookups_on)
  n->mode = WPE_CONTAIN_DNS_OFF;
 else if (!can_forward)
  n->why = CONTAIN_DNS_WHY_OLD_PASTA;
 else if (!contain_dns_first_ipv4(resolv, n->host, sizeof n->host))
  n->why = CONTAIN_DNS_WHY_NO_SERVER;
 else
  n->mode = WPE_CONTAIN_DNS_FORWARD;
 if (n->mode != WPE_CONTAIN_DNS_FORWARD)
  n->host[0] = '\0';
 contain_dns_file_path(n, place);
 return n->mode;
}

/** contain_dns_file_holds - Does the file at @path hold exactly @text? */
static int contain_dns_file_holds(const char *path, const char *text)
{
 FILE *fp = fopen(path, "r");
 char seen[CONTAIN_DNS_FILE_MAX];
 size_t want = strlen(text), got;

 if (!fp)
  return 0;
 got = fread(seen, 1, sizeof seen, fp);
 fclose(fp);
 return got == want && memcmp(seen, text, want) == 0;
}

/**
 * contain_dns_file_ensure - Have the resolver file the command is shown, with its text, in its place.
 * @n: the decision.  Return: 0, or -1 when it cannot be had (the caller then gives no open network).
 *
 * The file is read first and written only when its text is not there, so a start that finds it made
 * (by an earlier start, or by another editor at the same moment) writes nothing, and two editors never
 * make each other fail: a write that loses to the other's whole file counts as done.  It is written whole
 * under a temporary name and renamed, so none is ever bound half made.  No `search` and no `options`:
 * the system's search list names the user's networks.
 */
static int contain_dns_file_ensure(const WpeContainDns *n)
{
 WpeWriteOutcome o;
 char dir[WPE_PATH_SIZE], *slash;
 const char *text = CONTAIN_DNS_TEXT_EMPTY;

 if (!n->file[0])
  return 0;
 if (n->mode == WPE_CONTAIN_DNS_FORWARD)
  text = CONTAIN_DNS_TEXT_FORWARD;
 if (contain_dns_file_holds(n->file, text))
  return 0;
 if (WPE_FMT_WHOLE(dir, "%s", n->file) != WPE_FMT_OK)
  return -1;
 slash = strrchr(dir, '/');
 if (!slash)
  return -1;
 *slash = '\0';
 if (wpe_write_record_folder(dir) != 0)
  return -1;
 if (wpe_write_record(n->file, text, strlen(text), &o) == 0)
  return 0;
 return contain_dns_file_holds(n->file, text) ? 0 : -1;
}

/** contain_dns_is_system - Is @path the system's resolver file by the name programs open? */
static int contain_dns_is_system(const char *path)
{
 return strcmp(path, CONTAIN_RESOLV_FILE) == 0;
}

/**
 * contain_dns_system_in_run - The system's resolver file, when it really lies in the /run the sandbox empties.
 * @out, @n: receive its real path, "" when it is there without help.
 *
 * What the user gets: a program with his own network looks names up as his terminal does also where the file is a
 * link to one that systemd-resolved or NetworkManager keeps in /run.
 */
static void contain_dns_system_in_run(char *out, size_t n)
{
 char real[WPE_PATH_SIZE];

 out[0] = '\0';
 if (realpath(CONTAIN_RESOLV_FILE, real) && strncmp(real, "/run/", 5) == 0 && wpe_path_copy(out, n, real) != 0)
  out[0] = '\0';
}

/**
 * contain_dns_system - contain_dns_decide for this system: its resolver file and the place ours is made in.
 * @n: receives it; @lookups_on: the setting; @can_forward: this system's pasta takes the forward options.
 * The one place the system's resolver file is named.
 */
static int contain_dns_system(WpeContainDns *n, int lookups_on, int can_forward)
{
 char place[WPE_PATH_SIZE];

 if (!contain_dns_place(place, sizeof place))
  place[0] = '\0';
 return contain_dns_decide(n, CONTAIN_RESOLV_FILE, place, lookups_on, can_forward);
}

/**
 * contain_network_in_force - What the open network is, once the names are judged: the one decision.
 * @p: the profile; @sys: what the system gives; @d: receives what the names are (d->applies: the network
 * of the profile is the open one).  Return: the network in force: the profile's own, or none when the
 * command would read a resolver file that is not ours.
 *
 * The view, the report, the pane's notice and the header all ask here, so none of them judges for itself.
 * The obligation is one: with the network open, /etc/resolv.conf as the command sees it ends at our file
 * or at nothing.  Where it cannot (a link we cannot walk, nowhere to make our file, a file that fails to
 * be made), the network is not given and d says why; the command still runs, with no network.
 */
static int contain_network_in_force(const WpeContainProfile *p, const WpeContainSystem *sys, WpeContainDns *d)
{
 int net = contain_net_in_force(p, sys);

 memset(d, 0, sizeof *d);
 if (net != WPE_CONTAIN_NET_OPEN || !contain_in_namespaces(p, sys))
  return net;       /* the network is not the sandbox's own: the command uses the machine's resolver, nothing to judge */
 contain_dns_system(d, wpe_contain_lookups(), sys->pasta_forward);
 d->applies = 1;
 if (d->sealed && contain_dns_file_ensure(d) != 0) {
  d->sealed = 0;
  d->mode = WPE_CONTAIN_DNS_NONE;
  d->why = CONTAIN_DNS_WHY_NO_PLACE;
  d->host[0] = d->file[0] = d->target[0] = '\0';
 }
 if (!d->sealed)
  return WPE_CONTAIN_NET_OFF;
 return net;
}

/**
 * contain_dns_probe - The names of the probe's view: the forward when @forward, else addresses only.
 * @n: receives them; @forward: try the forward options (to a resolver that is never asked).
 */
static void contain_dns_probe(WpeContainDns *n, int forward)
{
 char place[WPE_PATH_SIZE];

 if (!contain_dns_place(place, sizeof place))
  place[0] = '\0';
 contain_dns_system(n, 0, 1);
 if (forward) {
  n->mode = WPE_CONTAIN_DNS_FORWARD;
  WPE_FMT_SHOWN(n->host, "%s", CONTAIN_DNS_PROBE_HOST);
  contain_dns_file_path(n, place);
 }
 if (contain_dns_file_ensure(n) != 0)
  n->file[0] = n->target[0] = '\0';
}

/**
 * contain_dns_word - The report's word for a decision: "" when names resolve, "off", or "none(<why>)".
 * @n: the decision; @out, @size: receive it.  Return: @out.
 */
static const char *contain_dns_word(const WpeContainDns *n, char *out, size_t size)
{
 out[0] = '\0';
 if (n->mode == WPE_CONTAIN_DNS_OFF)
  wpe_fmt_shown(out, size, "off");
 else if (n->mode == WPE_CONTAIN_DNS_NONE)
  wpe_fmt_shown(out, size, "none(%s)", n->why);
 return out;
}

/** wpe_contain_test_dns_decide - contain_dns_decide for the unit tests. */
int wpe_contain_test_dns_decide(WpeContainDns *n, const char *resolv, const char *place, int lookups_on,
                                int can_forward)
{
 return contain_dns_decide(n, resolv, place, lookups_on, can_forward);
}

/** wpe_contain_test_dns_trust - The unit tests: the one folder whose resolver files count as the system's ("" or NULL: the real list). */
void wpe_contain_test_dns_trust(const char *folder)
{
 if (!folder || wpe_path_copy(contain_dns_trust_seam, sizeof contain_dns_trust_seam, folder) != 0)
  contain_dns_trust_seam[0] = '\0';
}

/** wpe_contain_test_dns_target - contain_dns_target for the unit tests: 0 bind, 1 nothing, -1 cannot, -2 where a command can write. */
int wpe_contain_test_dns_target(const char *resolv, char *out, size_t n)
{
 return contain_dns_target(resolv, out, n);
}

/** wpe_contain_test_dns_own_folder - contain_dns_own_folder for the unit tests. */
int wpe_contain_test_dns_own_folder(char *out, size_t n)
{
 return contain_dns_own_folder(out, n);
}

/** wpe_contain_test_dns_own_drop - contain_dns_own_drop for the unit tests (the end of the process that made it). */
void wpe_contain_test_dns_own_drop(void)
{
 contain_dns_own_drop();
}

/** wpe_contain_test_dns_ensure - contain_dns_file_ensure for the unit tests. */
int wpe_contain_test_dns_ensure(const WpeContainDns *n)
{
 return contain_dns_file_ensure(n);
}

/** wpe_contain_test_check_dns - contain_check_dns for the unit tests. */
int wpe_contain_test_check_dns(const WpeContainView *v)
{
 return contain_check_dns(v);
}

/** wpe_contain_test_masked - contain_masked for the unit tests. */
int wpe_contain_test_masked(const WpeContainView *v, const char *path)
{
 return contain_masked(v, path);
}

/** wpe_contain_test_dns_word - contain_dns_word for the unit tests. */
const char *wpe_contain_test_dns_word(const WpeContainDns *n, char *out, size_t size)
{
 return contain_dns_word(n, out, size);
}

/** ContainGitFacts - What one scan of the workspace says about git work there. */
typedef struct { int outer, partial, reftable; } ContainGitFacts;

/** contain_git_facts - Scan the workspace once: is it inside a bigger repository, was the scan partial, does a repository keep refs in reftable? */
static ContainGitFacts contain_git_facts(const char *workspace)
{
 char here[WPE_PATH_SIZE];
 ContainGitFacts f = { 0, 0, 0 };
 WpeGitScan s;
 size_t i;

 if (!workspace && !(workspace = getcwd(here, sizeof here)))
  return f;
 if (wpe_git_scan(workspace, &s) != 0)
  return f;
 f.partial = s.partial;
 for (i = 0; i < s.n; i++) {
  if (s.v[i].outside && s.v[i].kind != WPE_GIT_LINK)
   f.outer = 1;
  if (s.v[i].reftable)
   f.reftable = 1;
 }
 wpe_git_scan_free(&s);
 return f;
}

/**
 * wpe_contain_in_outer_repo - Is the workspace inside a bigger repository?
 * @workspace: the folder, or NULL for the editor's own.
 *
 * Such a workspace is shown without the files of the repository outside it,
 * so a `git add -A`, `commit -a` or `stash` there would record them as
 * deleted.  Git work is refused until the user allows the top to be read.
 * Return: 1 when the repository git would use lies above the workspace.
 */
int wpe_contain_in_outer_repo(const char *workspace)
{
 return contain_git_facts(workspace).outer;
}

/** contain_name_has_control - Does @name hold a control byte, a line break among them? */
static int contain_name_has_control(const char *name)
{
 for (; *name; name++)
  if (iscntrl((unsigned char)*name))
   return 1;
 return 0;
}

/** wpe_contain_outer_repo_top - See we_contain.h. */
int wpe_contain_outer_repo_top(char *buf, size_t n)
{
 char here[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 char top[WPE_PATH_SIZE], gitdir[WPE_PATH_SIZE], common[WPE_PATH_SIZE];

 if (!getcwd(here, sizeof here) || !realpath(here, real))
  return 0;
 if (!contain_git_repo_find(real, top, gitdir, common, sizeof top) || strcmp(top, real) == 0)
  return 0;
 if (contain_name_has_control(top) || strlen(top) >= n)
  return 0;
 memcpy(buf, top, strlen(top) + 1);
 return 1;
}

/** wpe_contain_outer_git_may_run - See we_contain.h. */
int wpe_contain_outer_git_may_run(void)
{
 char here[WPE_PATH_SIZE], top[WPE_PATH_SIZE], sub[WPE_PATH_SIZE];
 int state = contain_outer_state(getcwd(here, sizeof here), top, sub);

 return state == CONTAIN_OUTER_UNREAD || state == CONTAIN_OUTER_SHOWN;
}

/** wpe_contain_outer_top_shown - See we_contain.h. */
int wpe_contain_outer_top_shown(void)
{
 char top[WPE_PATH_SIZE];
 WpeContainReport r;

 if (!wpe_contain_outer_repo_top(top, sizeof top))
  return 0;
 if (contain_top_granted(top) || contain_top_listed(top))
  return 1;
 wpe_contain_report(&wpe_contain_tool, &r);
 return strcmp(r.fs, "none") == 0;
}

static const char *contain_outer_refusal(const char *workspace);

/** wpe_contain_git_work_refusal - See we_contain.h. */
const char *wpe_contain_git_work_refusal(const char *workspace)
{
 ContainGitFacts f;

 if (!contain_state[0])
  return WPE_CONTAIN_NO_STATE_REFUSAL;    /* the record of the command, and what is set aside, have no place to go */
 f = contain_git_facts(workspace);
 if (f.partial)
  return WPE_CONTAIN_PARTIAL_REFUSAL;
 if (f.reftable)
  return WPE_CONTAIN_REFTABLE_REFUSAL;
 return f.outer ? contain_outer_refusal(workspace) : NULL;
}

/** contain_outer_refusal - What git work below the top of a repository is told, NULL when it may run. */
static const char *contain_outer_refusal(const char *workspace)
{
 char here[WPE_PATH_SIZE], top[WPE_PATH_SIZE], sub[WPE_PATH_SIZE];
 int state;

 state = contain_outer_state(workspace ? workspace : getcwd(here, sizeof here), top, sub);
 if (state == CONTAIN_OUTER_SHOWN)
  return NULL;
 return state == CONTAIN_OUTER_UNREAD ? WPE_CONTAIN_OUTER_REPO_REFUSAL : WPE_CONTAIN_OUTER_SHUT_REFUSAL;
}

/** wpe_contain_git_scan_partial - See we_contain.h. */
int wpe_contain_git_scan_partial(const char *workspace)
{
 return contain_git_facts(workspace).partial;
}

/** wpe_contain_dns_line - See we_contain.h. */
const char *wpe_contain_dns_line(char *buf, size_t n)
{
 WpeContainDns d;
 WpeContainSystem sys;
 int net;

 wpe_contain_system(&sys);
 net = contain_network_in_force(&wpe_contain_tool_web, &sys, &d);
 if (!d.applies || d.mode != WPE_CONTAIN_DNS_NONE)
  return NULL;
 if (net == WPE_CONTAIN_NET_OFF)
  wpe_fmt_shown(buf, n, "[AI] web is on, but commands get no network (%s).", d.why);
 else
  wpe_fmt_shown(buf, n, "[AI] web is on, but names cannot be looked up inside commands (%s): "
                "numeric addresses work.", d.why);
 return buf;
}

/**
 * contain_report_git - What the report says about git: rw (git work), ro (a
 * repository is read-only as a whole), or protected(partial) when the scan
 * could not look at everything, so repositories beyond what it saw are not
 * protected and git work is refused.
 */
static void contain_report_git(const WpeContainProfile *p, WpeContainReport *r)
{
 if (wpe_contain_git_work_refusal(NULL) != NULL)
  r->git = wpe_contain_git_scan_partial(NULL) ? "protected(partial)" : "ro";
 else
  r->git = p->with_git ? "rw" : "ro";
}

/**
 * contain_report_unchecked - What a sandbox that is held still cannot do for want of its helper.
 * @sys: what the system gives; @r: the report.
 *
 * What the user gets: the folders a command sees are the ones bubblewrap bound, and the helper is what
 * looks at them again inside before the command runs.  Without it the sandbox still holds, and the
 * report and the honesty line say which check is not made, instead of leaving a broken install looking
 * like a complete one.
 */
static void contain_report_unchecked(const WpeContainSystem *sys, WpeContainReport *r)
{
 if (sys->supervised)
  return;
 if (sys->helper_refusal[0])
  WPE_FMT_SHOWN(r->unchecked, "%s", WPE_CONTAIN_UNCHECKED_COPY);
 else
  WPE_FMT_SHOWN(r->unchecked, "%s", WPE_CONTAIN_UNCHECKED_NO_HELPER);
}

/**
 * contain_report_dns - What the report says of names: nothing when they resolve, "off" when the user
 * turned lookups off, "none(<why>)" when no resolver can be forwarded.
 * @r: the report, its network already set; only an open network has names to say.
 */
static void contain_report_dns(WpeContainReport *r, const WpeContainDns *d)
{
 char word[CONTAIN_DNS_WORD_MAX];

 if (!d->applies)
  return;
 contain_dns_word(d, word, sizeof word);
 WPE_FMT_SHOWN(r->dns, "%s", word);
}

/** wpe_contain_web_word - See we_contain.h. */
const char *wpe_contain_web_word(void)
{
 WpeContainDns d;
 WpeContainSystem sys;
 int net;

 wpe_contain_system(&sys);
 net = contain_network_in_force(&wpe_contain_tool_web, &sys, &d);
 if (!d.applies || d.mode == WPE_CONTAIN_DNS_FORWARD)
  return CONTAIN_WORD_WEB;
 if (net == WPE_CONTAIN_NET_OFF)
  return CONTAIN_WORD_WEB_NONE;
 return CONTAIN_WORD_WEB_ADDRESSES;
}

/** wpe_contain_net_open - See we_contain.h. */
int wpe_contain_net_open(const WpeContainProfile *p)
{
 WpeContainDns d;
 WpeContainSystem sys;

 wpe_contain_system(&sys);
 if (contain_in_namespaces(p, &sys))
  return contain_network_in_force(p, &sys, &d) == WPE_CONTAIN_NET_OPEN;
 /* The lock alone, or nothing at all (forced none, off, macOS, a BSD): no network of the sandbox's making, so it is
    the machine's, and a command asks after a read as it does where nothing holds the network. */
 return 1;
}

/** wpe_contain_net_can_close - See we_contain.h. */
int wpe_contain_net_can_close(void)
{
 WpeContainSystem sys;

 wpe_contain_system(&sys);
 return contain_in_namespaces(&wpe_contain_tool, &sys) || contain_in_landlock(&wpe_contain_tool, &sys);
}

/** contain_report_namespaces - The report of a command held in namespaces. */
static void contain_report_namespaces(const WpeContainProfile *p, const WpeContainSystem *sys,
                                      WpeContainReport *r)
{
 WpeContainDns d;
 int net = contain_network_in_force(p, sys, &d);

 r->fs = "namespaces";
 r->net = "off";
 if (net == WPE_CONTAIN_NET_OPEN)
  r->net = "open";
 else if (net == WPE_CONTAIN_NET_ENDPOINT)
  r->net = "endpoint";
 r->ipc = "netns";
 r->signal = "ns";
 r->dev = "own";
 r->pid = sys->supervised ? "ns" : WPE_CONTAIN_PID_UNSUPERVISED;
 r->credentials = "none";
 r->held = 1;
 contain_report_unchecked(sys, r);
 contain_report_git(p, r);
 contain_report_dns(r, &d);
}

/**
 * contain_report_host_files - The report of an engine in a network of its own, its files as they are.
 * @p: the profile; @sys: the system; @r: the report.
 *
 * Says what is held (the network, the processes it sees, the devices) and what is not.  The user's own
 * hosted command has an empty home and its names laid by the owner, so its files are held: `held` is 1.
 * An engine with its login in the user's home has the user's own files, so `held` stays 0 and a Strict
 * start is refused until it has a view of its own.  The network is the endpoint (the editor's proxy
 * and nothing else), or the open one while the web switch is on.
 */
static void contain_report_host_files(const WpeContainProfile *p, const WpeContainSystem *sys, WpeContainReport *r)
{
 WpeContainDns d;
 int net;

 r->fs = "namespaces";
 if (p->engine == WPE_CONTAIN_ENGINE_CLAUDE)
  r->credentials = "inside(login)";          /* its own login; the user's keys and logins are not there */
 net = contain_network_in_force(p, sys, &d);
 if (net == WPE_CONTAIN_NET_OPEN)
  r->net = "open";
 else if (net == WPE_CONTAIN_NET_OFF)
  r->net = "off";
 else if (net == WPE_CONTAIN_NET_USER)
  r->net = "yours";
 else
  r->net = "endpoint";
 contain_report_dns(r, &d);
 r->ipc = "netns";
 if (net == WPE_CONTAIN_NET_USER)           /* the helper keeps the desktop's abstract sockets out where it measured that it can */
  r->ipc = sys->supervised && (sys->lock_held & WPE_HOLD_HOST_IPC) ? "scope" : "none";
 r->signal = "ns";
 r->dev = "own";
 r->pid = WPE_CONTAIN_PID_UNSUPERVISED;      /* no helper: bubblewrap's own first process */
 r->held = 1;                               /* every program the editor hosts starts in an empty home */
}

/**
 * contain_seam_add - Add one seam that is set to the text of the report.
 * @text: the text being built; @name: the variable.
 */
static void contain_seam_add(WpeFmtText *text, const char *name)
{
 const char *value = getenv(name);

 if (!value || !*value)
  return;
 if (wpe_fmt_len(text) > 0)
  wpe_fmt_add(text, " ");
 wpe_fmt_add(text, "%s=%s", name, value);
}

/**
 * contain_collect_egress_seam - Say in the report which test seams of the egress proxy are in force.
 * @r: the report.
 *
 * What the user gets: a run that sends a listed host to a listener of the test's own, or shortens
 * the proxy's limits, says so in its report, so nobody reads such a run as the real network.
 */
static void contain_collect_egress_seam(WpeContainReport *r)
{
 WpeFmtText text;

 wpe_fmt_begin_shown(&text, r->egress_seam, sizeof r->egress_seam);
 contain_seam_add(&text, WPE_CONTAIN_ENV_EGRESS_SEAM);
 contain_seam_add(&text, WPE_CONTAIN_ENV_EGRESS_IDLE_MS);
 contain_seam_add(&text, WPE_CONTAIN_ENV_EGRESS_SETUP_MS);
 contain_seam_add(&text, WPE_CONTAIN_ENV_ENDPOINT);
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED)
  r->egress_seam[0] = '\0';
}

/**
 * contain_in_landlock - Is the helper alone the step of @p's command on this
 * system (no namespace can be made, and the helper is there)?
 * @p: the profile; @sys: what the system gives.
 * Return: 1 for a command of the assistant's tools or hook when the mode
 * allows containment and bubblewrap cannot give a namespace.  Whether that
 * step holds its floor is a separate question (contain_floor_missing): a start
 * in this step either holds it or is refused, it never runs lower.  The
 * editor's own git and the engines keep their views for the namespaces only.
 */
static int contain_in_landlock(const WpeContainProfile *p, const WpeContainSystem *sys)
{
 if (!contain_lock_has_places(p))
  return 0;
 if (wpe_contain_mode() == WPE_CONTAIN_MODE_OFF || sys->namespaces)
  return 0;
 return sys->supervised && sys->lock;
}

/**
 * contain_floor_missing - The holds the step without bubblewrap lacks here.
 * @sys: the system, with what the helper measured; @out, @n: receive them as words.
 * Return: the missing holds as a set, 0 when the step may be offered.
 *
 * The one reader of the judge in the editor: the gate of the step, the
 * report and the refusal row all ask here, so none of them can say "held" for
 * what the helper did not measure.
 */
static unsigned contain_floor_missing(const WpeContainSystem *sys, char *out, size_t n)
{
 return wpe_contain_floor_missing(WPE_STEP_NOBWRAP, WPE_HOLD_NET_OFF, sys->lock_held, out, n);
}

#define CONTAIN_NO_LANDLOCK "0"     /* what the probe prints for a kernel with no Landlock */

/* The sentence for a start the step without bubblewrap cannot hold. */
#define CONTAIN_FLOOR_REFUSAL \
 "[AI] not started: without bubblewrap this system cannot hold %s for a command (Landlock %s, seccomp %s). " \
 "Install bubblewrap or allow user namespaces; until then the assistant's commands are not run."

/**
 * contain_floor_refusal - The row the user and the model read when the step cannot be held.
 * @sys: the system; @missing: the words of the missing holds; @out, @n: where it goes.
 */
static void contain_floor_refusal(const WpeContainSystem *sys, const char *missing, char *out, size_t n)
{
 WpeFmtText text;
 const char *landlock = sys->lock_landlock[0] ? sys->lock_landlock : "none";
 const char *seccomp = sys->lock_seccomp[0] ? sys->lock_seccomp : "none";

 wpe_fmt_begin_shown(&text, out, n);
 wpe_fmt_add(&text, CONTAIN_FLOOR_REFUSAL, missing, landlock, seccomp);
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED && n)
  out[0] = '\0';
}

/**
 * contain_report_lock - What the helper's own restrictions add to the report.
 * @sys: the system; @net_off: the profile's network rights are Landlock's
 * (no namespace holds it); @r: the report.
 *
 * Names the Landlock version and the filter the helper reported, and the
 * rights an older version lacks, so a kernel that gives less says so instead of
 * claiming the version number alone.
 */
static void contain_report_lock(const WpeContainSystem *sys, int net_off, WpeContainReport *r)
{
 const char *lost = net_off ? sys->lock_lacks : sys->lock_lacks_ns;

 if (!sys->lock)
  return;
 if (strcmp(sys->lock_seccomp, WPE_LOCK_SECCOMP_LIB) == 0)
  r->seccomp = WPE_LOCK_SECCOMP_LIB;
 else if (strcmp(sys->lock_seccomp, WPE_LOCK_SECCOMP_TABLE) == 0)
  r->seccomp = WPE_LOCK_SECCOMP_TABLE;
 if (strcmp(sys->lock_landlock, CONTAIN_NO_LANDLOCK) == 0)
  return;
 if (lost[0])
  WPE_FMT_SHOWN(r->landlock_buf, "%s(lacks %s)", sys->lock_landlock, lost);
 else
  WPE_FMT_SHOWN(r->landlock_buf, "%s", sys->lock_landlock);
 r->landlock = r->landlock_buf;
}

/**
 * contain_report_landlock - The report of a command held by the helper alone.
 * @sys: the system; @r: the report.
 *
 * Says only what the helper measured on itself: a step whose floor is not held
 * reports nothing as held (and the reason, as the refusal row).  What a
 * namespace gave that this does not is said: no process hiding, and a folder
 * inside the workspace (a repository's own) is read-only as a whole, which the
 * command can read but not change.
 */
static void contain_report_landlock(const WpeContainSystem *sys, WpeContainReport *r)
{
 char missing[WPE_HOLDS_TEXT_MAX];

 if (contain_floor_missing(sys, missing, sizeof missing)) {
  contain_floor_refusal(sys, missing, r->why, sizeof r->why);
  contain_report_lock(sys, 1, r);
  return;
 }
 r->fs = "landlock";
 WPE_FMT_SHOWN(r->net_buf, "%s", sys->lock_net);
 r->net = r->net_buf;
 WPE_FMT_SHOWN(r->ipc_buf, "%s", sys->lock_ipc);
 r->ipc = r->ipc_buf;
 r->signal = "landlock-scope";
 r->dev = "minimal";
 r->pid = "none";
 r->credentials = "none";
 r->git = "ro";
 r->held = 1;
 wpe_contain_holds_text(sys->lock_held, r->holds, sizeof r->holds);
 contain_report_lock(sys, 1, r);
}

/**
 * wpe_contain_report - What @p holds on this system.
 * @p: the profile; @r: receives it.
 *
 * A tool, hook or git command in namespaces: its files are the system, the
 * workspace and what the user granted, its home is empty, its processes and
 * its sockets are its own, and its network is off or the open one with the
 * host and the LAN refused.  Anything else (an engine, a system without
 * bwrap, the mode Off) holds the environment, the file-size limit and, where
 * the system has it, no_new_privs, and the report says what is not held.
 */
void wpe_contain_report(const WpeContainProfile *p, WpeContainReport *r)
{
 WpeContainSystem sys;
 const char *forced = getenv(WPE_CONTAIN_ENV_FORCE);

 memset(r, 0, sizeof *r);
 contain_system_for(p, &sys);
 r->fs = "none";
 r->net = "uncontrolled";
 r->ipc = "none";
 r->pid = "none";
 r->signal = "none";
 r->dev = "host";
 r->landlock = "none";
 r->seccomp = "none";
 r->privs = "none";
#if WPE_HAS_NO_NEW_PRIVS
 if (contain_mode_of(p) != WPE_CONTAIN_MODE_OFF)
  r->privs = "nonewprivs";
#endif
 r->credentials = (p->engine == WPE_CONTAIN_ENGINE_NONE) ? "reachable(files)" : "inside(env)";
 if (contain_endpoint_of(p) == WPE_CONTAIN_ENDPOINT_OLLAMA)
  r->credentials = "none(local model)";
 if (contain_in_namespaces(p, &sys) && p->view == WPE_CONTAIN_VIEW_HOST) {
  contain_report_host_files(p, &sys, r);
 } else if (contain_in_namespaces(p, &sys)) {
  contain_report_namespaces(p, &sys, r);
  contain_report_lock(&sys, 0, r);
 } else if (contain_in_landlock(p, &sys))
  contain_report_landlock(&sys, r);
 else if (p->view != WPE_CONTAIN_VIEW_NONE && contain_mode_of(p) != WPE_CONTAIN_MODE_OFF)
  WPE_FMT_SHOWN(r->why, "%s", sys.why);
 if (forced && *forced && (p->view != WPE_CONTAIN_VIEW_HOST || wpe_test_seams_on()))
  WPE_FMT_SHOWN(r->forced, "%s", forced);
 contain_collect_egress_seam(r);
 contain_collect_pass(r);
}

/**
 * wpe_contain_report_line - The report as one line.
 * @p: the profile; @buf, @n: where the line goes.
 */
void wpe_contain_report_line(const WpeContainProfile *p, char *buf, size_t n)
{
 WpeContainReport r;

 wpe_contain_report(p, &r);
 contain_report_text(&r, buf, n);
}

/** contain_report_text - The words of a report, as one line in @buf of @n bytes. */
static void contain_report_text(const WpeContainReport *rep, char *buf, size_t n)
{
 const WpeContainReport r = *rep;
 char env[200];

 snprintf(env, sizeof env, "whitelist%s%s%s%s%s", r.pass[0] ? "+pass:" : "", r.pass,
          r.refused[0] ? " (refused:" : "", r.refused, r.refused[0] ? ")" : "");
 snprintf(buf, n, "fs=%s net=%s ipc=%s pid=%s signal=%s dev=%s env=%s privs=%s landlock=%s seccomp=%s credentials=%s%s%s%s%s%s%s%s%s",
          r.fs, r.net, r.ipc, r.pid, r.signal, r.dev, env, r.privs, r.landlock, r.seccomp, r.credentials,
          r.git && r.git[0] ? " git=" : "", r.git ? r.git : "",
          r.dns[0] ? " dns=" : "", r.dns, r.forced[0] ? " forced=" : "", r.forced,
          r.egress_seam[0] ? " egress-seam=" : "", r.egress_seam);
}

/**
 * contain_engine_profile - The profile of the engine in use, for what the header and the notice say of it.
 * @engine: WPE_CONTAIN_IN_USE_ENGINE or WPE_CONTAIN_IN_USE_COMMAND.
 */
static const WpeContainProfile *contain_engine_profile(int engine)
{
 return engine == WPE_CONTAIN_IN_USE_COMMAND ? wpe_contain_host_command_now() : &wpe_contain_cli_text;
}

/**
 * contain_engine_net_said - The network the pane says an engine gets, the web switch counted.
 * @cli: the report of the engine's profile; @engine: as for contain_engine_profile; @web: the web switch is on.
 *
 * What the user gets: what the pane says of the engine's network is what the start gives it.  The claude
 * engine's start takes the open network while the switch is on (no proxy, so no egress line), and the sentence
 * read the endpoint whatever the switch said.  The profile is picked where the engine is started; only its
 * word is said here.
 * Return: the report's net word, "open" in place of "endpoint" when the switch is on.
 */
static const char *contain_engine_net_said(const WpeContainReport *cli, int engine, int web)
{
 if (web && engine != WPE_CONTAIN_IN_USE_COMMAND && strcmp(cli->net, "endpoint") == 0)
  return "open";
 return cli->net;
}

/**
 * contain_hosted_bare - Does the hosted agent in use run with no sandbox here?
 * @engine: as for wpe_contain_word.
 *
 * What the user gets: a hosted agent that runs as it does in his terminal is said so in a plain word; the
 * alarm is for the commands xwpe itself runs, which it promised to hold.  The user's own command is judged by
 * its profile, as the built-in one is.
 * Return: 1 when the hosted agent is not held.
 */
static int contain_hosted_bare(int engine)
{
 WpeContainReport r;

 if (engine == WPE_CONTAIN_IN_USE_HOSTED) {
  wpe_contain_report(contain_engine_profile(engine), &r);
  return !r.held;
 }
 if (engine != WPE_CONTAIN_IN_USE_COMMAND)
  return 0;
 wpe_contain_report(wpe_contain_host_command_now(), &r);
 return !r.held;
}

/**
 * wpe_contain_word - The word the pane header carries for the containment.
 * @engine: WPE_CONTAIN_IN_USE_ENGINE when the backend in use starts an engine with its login in the
 * user's home (the claude CLI), whose files are not held, WPE_CONTAIN_IN_USE_HOSTED when that engine is the
 * agent itself; WPE_CONTAIN_IN_USE_COMMAND for the user's own hosted command, held where it is sandboxed.
 *
 * "not sandboxed" for a hosted agent where this system cannot
 * sandbox it: it runs as it would in a terminal, which is what the user asked
 * for, so the word is plain and not the alarm.  "UNCONTAINED" while the
 * commands the assistant runs can still read the user's files and use the
 * network (and under the mode Off); "contained (no helper)" when they are held
 * but the helper that ends them as they should is missing; "contained (engine:
 * as in your terminal)" when they are held and this system cannot hold the
 * engine in use; "contained" when everything in use is held.
 */
const char *wpe_contain_word(int engine)
{
 WpeContainReport r;

 if (contain_hosted_bare(engine))
  return WPE_CONTAIN_WORD_BARE;
 wpe_contain_report(&wpe_contain_tool, &r);
 if (!r.held)
  return WPE_CONTAIN_WORD_NOT;
 if (strcmp(r.pid, WPE_CONTAIN_PID_UNSUPERVISED) == 0)
  return WPE_CONTAIN_WORD_NO_HELPER;
 if (!engine)
  return "contained";
 wpe_contain_report(contain_engine_profile(engine), &r);
 if (r.held)
  return strcmp(r.net, "yours") == 0 ? WPE_CONTAIN_WORD_FILES : "contained";
 return WPE_CONTAIN_WORD_ENGINE_FREE;
}

/* The words of the line Options > AI shows under the Containment radio. */
#define CONTAIN_PROBE_LEAD      "this system: "
#define CONTAIN_PROBE_NONE      "none (%s): environment and limits only"
#define CONTAIN_PROBE_SEP       ", "
#define CONTAIN_PROBE_HINT_BWRAP "; install bubblewrap"
#define CONTAIN_PROBE_HINT_PASTA "; install passt"
#define CONTAIN_PROBE_HINT_PASTA_FAILS "; passt fails here"
#define CONTAIN_PROBE_HINT_HELPER "; no helper"
#define CONTAIN_PROBE_OS_UNKNOWN "this system"
#define CONTAIN_PROBE_WORD_MAX   48     /* one word: "seccomp (libseccomp)", "landlock 6" */
#define CONTAIN_PROBE_PART_MAX   160    /* the held words, or the hints, of one line */
/* The shorter form the line takes when the full one does not fit its row. */
#define CONTAIN_PROBE_LEAD_COMPACT "system: "
#define CONTAIN_PROBE_NONE_COMPACT "none (%s)"
/* The system whose missing tools and helper the line names (bubblewrap, passt
   and the helper are Linux's; nothing is said of them elsewhere). */
#define CONTAIN_PROBE_OS_LINUX     "Linux"

/**
 * contain_probe_add - Add one held thing to the probe line, comma separated.
 * @t: the line being built; @first: 1 until a word is in; @word: the word.
 */
static void contain_probe_add(WpeFmtText *t, int *first, const char *word)
{
 if (!*first)
  wpe_fmt_add(t, "%s", CONTAIN_PROBE_SEP);
 wpe_fmt_add(t, "%s", word);
 *first = 0;
}

/**
 * contain_probe_held_words - Say what this system gives, one word each.
 * @sys: what the probe measured; @t: the line being built; @compact: 1 to
 * leave out where the seccomp filter comes from.
 * Return: 1 when at least one word went in.
 */
static int contain_probe_held_words(const WpeContainSystem *sys, WpeFmtText *t, int compact)
{
 int first = 1;
 char word[CONTAIN_PROBE_WORD_MAX];

 if (sys->namespaces)
  contain_probe_add(t, &first, "namespaces");
 if (sys->lock && sys->lock_landlock[0] && strcmp(sys->lock_landlock, CONTAIN_NO_LANDLOCK) != 0) {
  (void) WPE_FMT_SHOWN(word, "landlock %s", sys->lock_landlock);
  contain_probe_add(t, &first, word);
 }
 if (sys->lock && (strcmp(sys->lock_seccomp, WPE_LOCK_SECCOMP_LIB) == 0 ||
                   strcmp(sys->lock_seccomp, WPE_LOCK_SECCOMP_TABLE) == 0)) {
  if (compact)
   (void) WPE_FMT_SHOWN(word, "seccomp");
  else
   (void) WPE_FMT_SHOWN(word, "seccomp (%s)", sys->lock_seccomp);
  contain_probe_add(t, &first, word);
 }
 if (sys->pasta)
  contain_probe_add(t, &first, "pasta");
 return !first;
}

/**
 * contain_probe_hints - Name the package that would give the user more.
 * @sys: what the probe measured; @os: the system's name; @t: the part being built.
 *
 * A tool the system lacks is named by the package that has it, and a helper
 * that is not there is said, so the user reads what to install and not only
 * what is missing.  Only Linux has these tools; on another system nothing is
 * said of them, since there is nothing to install.
 */
static void contain_probe_hints(const WpeContainSystem *sys, const char *os, WpeFmtText *t)
{
 if (!os || strcmp(os, CONTAIN_PROBE_OS_LINUX) != 0)
  return;
 if (!sys->namespaces && !sys->bwrap[0])
  wpe_fmt_add(t, "%s", CONTAIN_PROBE_HINT_BWRAP);
 else if (sys->namespaces && !sys->pasta && !sys->pasta_path[0])
  wpe_fmt_add(t, "%s", CONTAIN_PROBE_HINT_PASTA);
 else if (sys->namespaces && !sys->pasta)
  wpe_fmt_add(t, "%s", CONTAIN_PROBE_HINT_PASTA_FAILS);
 if (!sys->supervised)
  wpe_fmt_add(t, "%s", CONTAIN_PROBE_HINT_HELPER);
}

/**
 * contain_probe_words_text - What the system holds, as the words of the line.
 * @sys: what the probe measured; @os: the system's name; @compact: the short form;
 * @out, @n: where the words go ("none (<os>)..." when nothing is held).
 */
static void contain_probe_words_text(const WpeContainSystem *sys, const char *os, int compact,
                                     char *out, size_t n)
{
 WpeFmtText t;

 wpe_fmt_begin_shown(&t, out, n);
 if (!contain_probe_held_words(sys, &t, compact))
  wpe_fmt_add(&t, compact ? CONTAIN_PROBE_NONE_COMPACT : CONTAIN_PROBE_NONE,
              (os && *os) ? os : CONTAIN_PROBE_OS_UNKNOWN);
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED)
  out[0] = '\0';
}

/**
 * contain_probe_hints_text - The package to install and the helper, as the end of the line.
 * @sys: what the probe measured; @os: the system's name; @out, @n: where they go
 * (empty when there is nothing to say).
 */
static void contain_probe_hints_text(const WpeContainSystem *sys, const char *os, char *out, size_t n)
{
 WpeFmtText t;

 wpe_fmt_begin_shown(&t, out, n);
 contain_probe_hints(sys, os, &t);
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED)
  out[0] = '\0';
}

/**
 * wpe_contain_probe_text - The line Options > AI shows under the Containment radio.
 * @sys: what the system gave (wpe_contain_system); @os: the system's name
 * (uname), for a system that gives nothing; @buf, @n: where the line goes.
 *
 * Before choosing Strict, Standard or Off the user reads what this machine can
 * hold: "this system: namespaces, landlock 6, seccomp (libseccomp), pasta", or
 * "this system: none (FreeBSD): environment and limits only", with the package
 * to install after a semicolon when a tool is missing.  It reports the
 * probe's answer and starts nothing.  A line too long for its row first takes
 * its shorter form ("system: ...", no seccomp source), and then loses the end
 * of what is held and not the package to install: the hint is what the user
 * has to act on, so it is never the part that is cut.
 */
void wpe_contain_probe_text(const WpeContainSystem *sys, const char *os, char *buf, size_t n)
{
 char words[CONTAIN_PROBE_PART_MAX], hints[CONTAIN_PROBE_PART_MAX];
 const char *lead;
 size_t room;
 int compact;

 if (!n)
  return;
 for (compact = 0; compact <= 1; compact++) {
  lead = compact ? CONTAIN_PROBE_LEAD_COMPACT : CONTAIN_PROBE_LEAD;
  contain_probe_words_text(sys, os, compact, words, sizeof words);
  contain_probe_hints_text(sys, os, hints, sizeof hints);
  if (strlen(lead) + strlen(words) + strlen(hints) < n)
   break;
 }
 if (strlen(lead) + strlen(words) + strlen(hints) < n) {
  (void) wpe_fmt_shown(buf, n, "%s%s%s", lead, words, hints);
  return;
 }
 room = n - 1;
 if (strlen(lead) + strlen(hints) + strlen(WPE_FMT_CUT_MARK) >= room) {
  (void) wpe_fmt_shown(buf, n, "%s%s%s", lead, words, hints);
  return;
 }
 room -= strlen(lead) + strlen(hints) + strlen(WPE_FMT_CUT_MARK);
 words[room] = '\0';
 (void) wpe_fmt_shown(buf, n, "%s%s%s%s", lead, words, WPE_FMT_CUT_MARK, hints);
}

/**
 * wpe_contain_probe_line - The probe line of the machine the editor runs on.
 * @buf, @n: where the line goes.
 *
 * It starts no assistant command, but the first call of a session runs the
 * system probe (bwrap and pasta are started to see that they work, each
 * bounded by CONTAIN_PROBE_MS), and the answer is kept.  Opening Options > AI
 * does this synchronously, also with the assistant disabled, so the dialog can
 * wait for it once.
 */
void wpe_contain_probe_line(char *buf, size_t n)
{
 WpeContainSystem sys;
 struct utsname un;

 wpe_contain_system(&sys);
 if (uname(&un) != 0)
  un.sysname[0] = '\0';
 wpe_contain_probe_text(&sys, un.sysname, buf, n);
}

#define CONTAIN_CHECKING_LINE "checking the sandbox..."

/**
 * wpe_contain_probe_line_now - The probe line without waiting for the probe.
 * @buf, @n: where the line goes; @done, @data: told from the loop when the answer came.
 * Return: 1 when the answer was there (the line is the probe line), 0 when it is
 * not: the line says "checking the sandbox..." and the probe runs beside the editor.
 *
 * What the user gets: Options > AI and the Containment info row open at once, and
 * the line is written when the probe's end comes, not before the screen opens.
 */
int wpe_contain_probe_line_now(char *buf, size_t n, void (*done)(void *), void *data)
{
 if (!wpe_contain_system_ready() && wpe_contain_system_begin(done, data)) {
  (void) wpe_fmt_shown(buf, n, "%s", CONTAIN_CHECKING_LINE);
  return 0;
 }
 wpe_contain_probe_line(buf, n);
 return 1;
}

/* The lines of the report the Containment info row prints, in order. */
enum {
 CONTAIN_INFO_MODE,
 CONTAIN_INFO_SYSTEM,
 CONTAIN_INFO_COMMANDS,
 CONTAIN_INFO_COMMANDS_WEB,
 CONTAIN_INFO_ENGINES,
 CONTAIN_INFO_SEAM,
 CONTAIN_INFO_LINES
};

/**
 * contain_info_profile_line - One profile's report as a labelled line.
 * @label: what the profile is for; @p: the profile; @buf, @n: where it goes.
 */
static void contain_info_profile_line(const char *label, const WpeContainProfile *p, char *buf, size_t n)
{
 char report[400];

 wpe_contain_report_line(p, report, sizeof report);
 wpe_fmt_shown(buf, n, "[AI] %s: %s", label, report);
}

/**
 * wpe_contain_info_line - One line of what the Containment info row prints.
 * @index: 0, 1, 2 ... until the call returns 0; @buf, @n: where the line goes.
 * Return: 1 when @index is a line (written into @buf), 0 past the last one.
 *
 * What the user gets from the row: the mode in force and where it came from,
 * what this system can hold, what each kind of command is held in (with the
 * web off and on) and the engines, and the test seam when one is set, all as
 * the words the manual uses.
 */
int wpe_contain_info_line(int index, char *buf, size_t n)
{
 const char *env = getenv(WPE_CONTAIN_ENV_MODE);
 const char *forced = getenv(WPE_CONTAIN_ENV_FORCE);
 char probe[CONTAIN_PROBE_LINE_MAX];

 buf[0] = '\0';
 switch (index) {
 case CONTAIN_INFO_MODE:
  if (env && *env)
   wpe_fmt_shown(buf, n, "[AI] containment: %s (set by %s)",
                 wpe_contain_mode_name(wpe_contain_mode()), WPE_CONTAIN_ENV_MODE);
  else
   wpe_fmt_shown(buf, n, "[AI] containment: %s (Options > AI, AIContain)",
                 wpe_contain_mode_name(wpe_contain_mode()));
  return 1;
 case CONTAIN_INFO_SYSTEM:
  wpe_contain_probe_line(probe, sizeof probe);
  wpe_fmt_shown(buf, n, "[AI] %s", probe);
  return 1;
 case CONTAIN_INFO_COMMANDS:
  contain_info_profile_line("commands", &wpe_contain_tool, buf, n);
  return 1;
 case CONTAIN_INFO_COMMANDS_WEB:
  contain_info_profile_line("commands, web on", &wpe_contain_tool_web, buf, n);
  return 1;
 case CONTAIN_INFO_ENGINES:
  contain_info_profile_line("engines", &wpe_contain_cli_text, buf, n);
  return 1;
 case CONTAIN_INFO_SEAM:
  if (!forced || !*forced)
   return 0;
  wpe_fmt_shown(buf, n, "[AI] test seam: %s=%s", WPE_CONTAIN_ENV_FORCE, forced);
  return 1;
 default:
  return 0;
 }
}

/* The honest sentence for a system whose commands are not held: what is held
   and what is not.  A system that says why (no bubblewrap, a refused user
   namespace) says it after. */
#define CONTAIN_NOTICE_TAIL \
 "; held today: the environment and the limits; NOT held: the files you can read, the network, " \
 "other processes, the desktop"
#define CONTAIN_NOTICE_WHY " (%s)"
/* The sentences for an engine on a system whose commands are held: the engine in a sandbox of its own, or
   one this system cannot hold. */
#define CONTAIN_NOTICE_ENGINE_LEAD \
 "[AI] containment on this system: your commands run in a sandbox (%s); the engine itself " \
 "(the claude CLI or the hosted engine) "
#define CONTAIN_NOTICE_ENGINE_HELD  CONTAIN_NOTICE_ENGINE_LEAD "starts in an empty home with its own folder%s"
#define CONTAIN_NOTICE_ENGINE_FREE  CONTAIN_NOTICE_ENGINE_LEAD "is NOT held here: it runs with the files you can read%s"
/* What the engine's network is, said after that. */
#define CONTAIN_NOTICE_ENGINE_NET_FREE     " and your network"
#define CONTAIN_NOTICE_ENGINE_NET_ENDPOINT ", and its network reaches only its provider, through the editor's proxy"
#define CONTAIN_NOTICE_ENGINE_NET_OPEN     ", and the web (the web switch is on; your machine and LAN stay blocked)"

/**
 * contain_notice_engine_net - How the engine's network is said in the notice.
 * @net: the engine's net word (contain_engine_net_said).
 * Return: the words that end the engine's sentence.
 */
static const char *contain_notice_engine_net(const char *net)
{
 if (strcmp(net, "endpoint") == 0)
  return CONTAIN_NOTICE_ENGINE_NET_ENDPOINT;
 if (strcmp(net, "open") == 0)
  return CONTAIN_NOTICE_ENGINE_NET_OPEN;
 return CONTAIN_NOTICE_ENGINE_NET_FREE;
}

/**
 * contain_notice_for_commands - The honest line for commands that are not held.
 * @buf, @n: where it goes.
 */
static void contain_notice_for_commands(char *buf, size_t n)
{
 char line[400];
 WpeContainReport r;
 WpeFmtText text;

 wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
 wpe_contain_report(&wpe_contain_tool, &r);
 wpe_fmt_begin_shown(&text, buf, n);
 wpe_fmt_add(&text, "[AI] containment on this system: %s%s", line, CONTAIN_NOTICE_TAIL);
 if (r.why[0])
  wpe_fmt_add(&text, CONTAIN_NOTICE_WHY, r.why);
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED && n)
  buf[0] = '\0';
}

/**
 * contain_notice_engine_said - Does the notice say what the built-in engine in use has?
 * @tool: the report of the assistant's commands; @engine: as for wpe_contain_word.
 * Return: 1 when the engine's own line is the one to say: it tells the user what the program that answers
 * them reaches, its network above all, which the web switch turns.
 */
static int contain_notice_engine_said(const WpeContainReport *tool, int engine)
{
 return tool->held && (engine == WPE_CONTAIN_IN_USE_ENGINE || engine == WPE_CONTAIN_IN_USE_HOSTED);
}

/**
 * contain_notice_unchecked - The line for commands that are held but whose places the sandbox cannot check.
 * @tool: the report of the assistant's commands; @buf, @n: where it goes.
 *
 * What the user gets: a broken install does not look like a complete one.  The line says what is held,
 * as the report line does, and then the one check that needs the helper and is not made, once, before
 * the first command of the session.
 */
static void contain_notice_unchecked(const WpeContainReport *tool, char *buf, size_t n)
{
 char line[400];

 wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
 wpe_fmt_shown(buf, n, "[AI] containment on this system: your commands run in a sandbox (%s), but %s",
               line, tool->unchecked);
}

/**
 * wpe_contain_notice_once - The sentence for the first command of a session.
 * @buf, @n: where it goes; @engine: the backend in use starts an engine.
 *
 * Says what the assistant's commands, or its engine, still reach on this
 * system, in the words the user needs before trusting the dial: it is the
 * honest line the containment owes.  Nothing is said when everything in use is
 * held (the status flash says what is held then), except that a sandbox whose
 * helper is not there says which check that leaves out.  Returned once per session, and again for an engine
 * when the network its next start gets is not the one last said (wpe_contain_notice_web_once).
 * Return: @buf, or NULL when the session already said it or there is nothing to say.
 */
const char *wpe_contain_notice_once(char *buf, size_t n, int engine)
{
 return wpe_contain_notice_web_once(buf, n, engine, 0);
}

/** wpe_contain_notice_web_once - See we_contain.h. */
const char *wpe_contain_notice_web_once(char *buf, size_t n, int engine, int web)
{
 char line[400];
 const char *net;
 WpeContainReport tool, cli;

 wpe_contain_report(&wpe_contain_tool, &tool);
 wpe_contain_report(contain_engine_profile(engine), &cli);
 net = contain_engine_net_said(&cli, engine, web);
 /* Said once, and again only when the network the next engine gets is not the one last said: a switch turned
    between two questions changes it, and the sentence of the first start would be untrue of the second. */
 if (contain_notice_said &&
     !(contain_notice_engine_said(&tool, engine) && strcmp(net, contain_notice_net) != 0))
  return NULL;
 if (tool.held && !tool.unchecked[0] && !contain_notice_engine_said(&tool, engine))
  return NULL;                 /* the user's own command not held is said by the note for a hosted program */
 contain_notice_said = 1;
 if (!tool.held) {
  contain_notice_for_commands(buf, n);
  return buf;
 }
 if (contain_notice_engine_said(&tool, engine)) {
  WPE_FMT_SHOWN(contain_notice_net, "%s", net);
  wpe_contain_report_line(&wpe_contain_tool, line, sizeof line);
  snprintf(buf, n, cli.held ? CONTAIN_NOTICE_ENGINE_HELD : CONTAIN_NOTICE_ENGINE_FREE, line,
           contain_notice_engine_net(net));
  return buf;
 }
 contain_notice_unchecked(&tool, buf, n);
 return buf;
}

/**
 * wpe_contain_flash_line - What the status row says at the first command of a
 * session whose commands are held.
 * @buf, @n: where it goes; @web: the web switch is on, so the commands get the
 * open network; @engine: as for wpe_contain_word.
 * Return: @buf ("contained: namespaces, net off"), or NULL when they are not held.  With an engine or a hosted
 * command in use the bar is about that program, not about the assistant's own commands: it carries the
 * header's words ("not sandboxed", "contained (files; your network)").
 */
const char *wpe_contain_flash_line(char *buf, size_t n, int web, int engine)
{
 WpeContainReport r;

 if (engine != WPE_CONTAIN_IN_USE_NONE) {
  const char *word = wpe_contain_word(engine);

  if (strcmp(word, WPE_CONTAIN_WORD_NOT) == 0)
   return NULL;
  wpe_fmt_shown(buf, n, "%s", word);
  return buf;
 }
 wpe_contain_report(web ? &wpe_contain_tool_web : &wpe_contain_tool, &r);
 if (!r.held)
  return NULL;
 wpe_fmt_shown(buf, n, "contained: %s, net %s", r.fs, r.net);
 return buf;
}

/* The note for a hosted program that no sandbox holds here (see wpe_contain_hosted_note_text). */
#define CONTAIN_HOSTED_NOTE \
 "[AI] the hosted program is NOT sandboxed here: it runs as it would in a terminal, with your files and your network"
#define CONTAIN_HOSTED_INSTALL "%s; install %s to sandbox it"
#define CONTAIN_HOSTED_BOTH    "bubblewrap and passt"
#define CONTAIN_HOSTED_BWRAP   "bubblewrap"
#define CONTAIN_HOSTED_PASTA   "passt"

static int contain_hosted_said;       /* the note was said in this session */

/**
 * contain_hosted_missing - Which package would give a hosted program a sandbox on this system.
 * @sys: what the probe measured.
 * Return: the words that name it, or NULL when nothing the user can install would help (the system
 * refused a user namespace, say).  bubblewrap is the first need; passt is asked after it works.
 */
static const char *contain_hosted_missing(const WpeContainSystem *sys)
{
 int no_bwrap = !sys->namespaces && !sys->bwrap[0];
 int no_pasta = sys->namespaces && !sys->pasta && !sys->pasta_path[0];

 if (no_bwrap)
  return CONTAIN_HOSTED_BOTH;           /* passt is only looked for once bubblewrap works: both are wanted */
 if (no_pasta)
  return CONTAIN_HOSTED_PASTA;
 return NULL;
}

/** wpe_contain_hosted_note_text - See we_contain.h. */
int wpe_contain_hosted_note_text(const WpeContainSystem *sys, const char *os, char *buf, size_t n)
{
 const char *missing;

 if (sys->namespaces && sys->pasta)
  return 0;
 missing = (os && strcmp(os, CONTAIN_PROBE_OS_LINUX) == 0) ? contain_hosted_missing(sys) : NULL;
 if (missing)
  wpe_fmt_shown(buf, n, CONTAIN_HOSTED_INSTALL, CONTAIN_HOSTED_NOTE, missing);
 else
  wpe_fmt_shown(buf, n, "%s", CONTAIN_HOSTED_NOTE);
 return 1;
}

#define CONTAIN_CANNOT_NOTE \
 "[AI] The engine cannot use your ssh keys or logins: git push, gh and npm publish do not work from inside it. " \
 "Run them in a terminal, or set AIContain : off in your own config file."
static int contain_cannot_said;       /* the note was said in this session */

/** wpe_contain_engine_is_held - See we_contain.h. */
int wpe_contain_engine_is_held(const WpeContainProfile *p)
{
 WpeContainSystem sys;

 if (!p || p->view != WPE_CONTAIN_VIEW_HOST || p->engine != WPE_CONTAIN_ENGINE_CLAUDE ||
     contain_mode_of(p) == WPE_CONTAIN_MODE_OFF)
  return 0;
 contain_system_for(p, &sys);
 return contain_in_namespaces(p, &sys);
}

/** wpe_contain_engine_cannot_note_once - See we_contain.h. */
int wpe_contain_engine_cannot_note_once(const WpeContainProfile *p, char *buf, size_t n)
{
 if (contain_cannot_said || !wpe_contain_engine_is_held(p))
  return 0;                             /* not held: it has what a terminal gives it */
 wpe_fmt_shown(buf, n, "%s", CONTAIN_CANNOT_NOTE);
 contain_cannot_said = 1;
 return 1;
}

/** wpe_contain_hosted_note_once - See we_contain.h. */
int wpe_contain_hosted_note_once(const WpeContainProfile *p, char *buf, size_t n)
{
 WpeContainSystem sys;
 struct utsname un;

 if (contain_hosted_said || !p || p->view != WPE_CONTAIN_VIEW_HOST || p->engine == WPE_CONTAIN_ENGINE_NONE ||
     contain_mode_of(p) == WPE_CONTAIN_MODE_OFF)
  return 0;
 contain_system_for(p, &sys);
 if (contain_net_in_force(p, &sys) == WPE_CONTAIN_NET_USER && contain_in_namespaces(p, &sys))
  return 0;                             /* it needs no passt: bubblewrap alone holds its files */
 if (uname(&un) != 0)
  un.sysname[0] = '\0';
 if (!wpe_contain_hosted_note_text(&sys, un.sysname, buf, n))
  return 0;
 contain_hosted_said = 1;
 return 1;
}

/* The note for a home the user listed to read: what is shown, and what is not. */
#define CONTAIN_HOME_NOTE_HEAD "[AI] your home is shown read-only; the places that keep credentials stay hidden: "
#define CONTAIN_HOME_NOTE_TAIL ", and the editor's own settings"

static int contain_home_said;         /* the note was said in this session */
static int contain_credential_said;   /* the note about listed credential places was said in this session */

/**
 * contain_list_names_home - Does one colon separated folder list name the home?
 * @list: the list (NULL for none); @home: the home's real path.
 */
static int contain_list_names_home(const char *list, const char *home)
{
 char tok[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 const char *c = list;
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && tok[0] == '/' && realpath(tok, real) && strcmp(real, home) == 0)
   return 1;
 return 0;
}

/** contain_grants_name_home - Is the home among the folders the user granted for reading? */
static int contain_grants_name_home(const char *home)
{
 char **dirs = NULL, real[WPE_PATH_SIZE];
 int n, i, found = 0;

 if (!contain_grants_fn)
  return 0;
 n = contain_grants_fn(&dirs);
 for (i = 0; i < n; i++) {
  if (realpath(dirs[i], real) && strcmp(real, home) == 0)
   found = 1;
  free(dirs[i]);
 }
 free(dirs);
 return found;
}

/**
 * contain_home_note_text - The note's words: the places the masks keep hidden in a shown home.
 * @buf, @n: where they go.
 */
static void contain_home_note_text(char *buf, size_t n)
{
 WpeFmtText t;
 int i;

 wpe_fmt_begin_shown(&t, buf, n);
 wpe_fmt_add(&t, "%s", CONTAIN_HOME_NOTE_HEAD);
 for (i = 0; contain_mask_home[i]; i++)
  wpe_fmt_add(&t, "%s~/%s", i ? CONTAIN_PROBE_SEP : "", contain_mask_home[i]);
 wpe_fmt_add(&t, "%s", CONTAIN_HOME_NOTE_TAIL);
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED)
  buf[0] = '\0';
}

/** wpe_contain_home_note_once - See we_contain.h. */
int wpe_contain_home_note_once(int engine, char *buf, size_t n)
{
 char home[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int named;

 if (contain_home_said || wpe_user_home(home, sizeof home) != 0 || !realpath(home, real))
  return 0;
 if (engine == WPE_CONTAIN_IN_USE_COMMAND)
  named = contain_list_names_home(contain_names_in_force(WPE_CONTAIN_ENV_HOST_READ, contain_host_read_folders), real);
 else
  named = contain_list_names_home(contain_names_in_force(WPE_CONTAIN_ENV_READ, contain_read_folders), real) ||
          contain_grants_name_home(real);
 if (!named)
  return 0;
 contain_home_note_text(buf, n);
 contain_home_said = 1;
 return buf[0] != '\0';
}

#define CONTAIN_CREDENTIAL_NOTE_HEAD "[AI] shown to the command because you listed it: "
#define CONTAIN_CREDENTIAL_NOTE_TAIL " (a place where credentials are kept)."

/**
 * contain_credential_listed_names - The credential places the user's own place lists name.
 * @list: AIContainRead, or NULL; @out: receives them (real paths).  Return: 0, or -1 out of memory.
 */
static int contain_credential_listed_names(const char *list, WpeContainView *out)
{
 char tok[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 const char *c = list;
 int rc;

 while (c && (rc = contain_folder_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END)
  if (rc == CONTAIN_WORD_READ && tok[0] == '/' && realpath(tok, real) && contain_credential_listed_note(out, real))
   return -1;
 return 0;
}

/** contain_credential_listed_grants - The credential places among the folders the user granted for reading. */
static int contain_credential_listed_grants(WpeContainView *out)
{
 char **dirs = NULL, real[WPE_PATH_SIZE];
 int n, i, rc = 0;

 if (!contain_grants_fn)
  return 0;
 n = contain_grants_fn(&dirs);
 for (i = 0; i < n; i++) {
  if (rc == 0 && realpath(dirs[i], real))
   rc = contain_credential_listed_note(out, real);
  free(dirs[i]);
 }
 free(dirs);
 return rc;
}

/** contain_credential_note_text - The note's words: the places listed, in one line. */
static void contain_credential_note_text(const WpeContainView *v, char *buf, size_t n)
{
 WpeFmtText t;
 size_t i;

 wpe_fmt_begin_shown(&t, buf, n);
 wpe_fmt_add(&t, "%s", CONTAIN_CREDENTIAL_NOTE_HEAD);
 for (i = 0; i < v->credential_listed.n; i++)
  wpe_fmt_add(&t, "%s%s", i ? CONTAIN_PROBE_SEP : "", v->credential_listed.v[i]);
 wpe_fmt_add(&t, "%s", CONTAIN_CREDENTIAL_NOTE_TAIL);
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED)
  buf[0] = '\0';
}

#define CONTAIN_ENV_NOTE_HEAD "[AI] not given to the command: "
#define CONTAIN_ENV_NOTE_TAIL " (what the loader, a shell or an interpreter reads to load or run code: no list gives it)."
#define CONTAIN_ENV_NOTE_NAMES 6        /* the names a pane line holds; the rest are counted */
#define CONTAIN_ENV_NOTE_MORE " and %zu more"

/**
 * contain_env_refused_add - Add to @t the names of the list @csv that the class refuses.
 * @csv: a list the user wrote (AIContainEnv or AIHostEnv); @t: the line; @count: the names so far.
 * LD_LIBRARY_PATH is the one name of the class a list may keep.
 */
static void contain_env_refused_add(const char *csv, WpeFmtText *t, size_t *count)
{
 const char *c = csv;
 char tok[CONTAIN_VARNAME_LIMIT];
 int rc;

 while (c && (rc = contain_word_next(&c, tok, sizeof tok)) != CONTAIN_WORD_END) {
  if (rc != CONTAIN_WORD_READ || !contain_name_loads_code(tok) || strcmp(tok, CONTAIN_LOADER_PATH) == 0)
   continue;
  if (!getenv(tok))
   continue;                     /* a name that is not set has nothing to leave out: it is not told */
  if (*count < CONTAIN_ENV_NOTE_NAMES)
   wpe_fmt_add(t, "%s%s", *count ? CONTAIN_PROBE_SEP : "", tok);
  (*count)++;
 }
}

/**
 * wpe_contain_env_refused_note - The line that says which names of the user's own lists are not given.
 * @buf, @n: receive it.  Return: 1 when a name the user listed is of the class that is never given, else 0.
 *
 * What the user gets: AIContainEnv or AIHostEnv naming GLIBC_TUNABLES, PERL5OPT and the like is not silent:
 * the pane and the command line of a lane say at the start which names were left out, and why.
 */
int wpe_contain_env_refused_note(char *buf, size_t n)
{
 WpeFmtText t;
 size_t count = 0;

 buf[0] = '\0';
 wpe_fmt_begin_shown(&t, buf, n);
 wpe_fmt_add(&t, "%s", CONTAIN_ENV_NOTE_HEAD);
 contain_env_refused_add(contain_names_in_force(WPE_CONTAIN_ENV_KEEP, contain_keep_names), &t, &count);
 contain_env_refused_add(contain_names_in_force(WPE_CONTAIN_ENV_HOST, contain_host_names), &t, &count);
 if (count > CONTAIN_ENV_NOTE_NAMES)
  wpe_fmt_add(&t, CONTAIN_ENV_NOTE_MORE, count - CONTAIN_ENV_NOTE_NAMES);
 wpe_fmt_add(&t, "%s", CONTAIN_ENV_NOTE_TAIL);
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED || count == 0) {
  buf[0] = '\0';
  return 0;
 }
 return 1;
}

static int contain_env_refused_said;   /* the note about listed names left out was said in this session */

/** wpe_contain_env_refused_note_once - See we_contain.h. */
int wpe_contain_env_refused_note_once(char *buf, size_t n)
{
 if (contain_env_refused_said || !wpe_contain_env_refused_note(buf, n))
  return 0;
 contain_env_refused_said = 1;
 return 1;
}

/** wpe_contain_credential_note_once - See we_contain.h. */
int wpe_contain_credential_note_once(int engine, char *buf, size_t n)
{
 WpeContainView v;
 int said = 0;

 if (contain_credential_said || engine == WPE_CONTAIN_IN_USE_COMMAND)
  return 0;
 memset(&v, 0, sizeof v);
 contain_home_real(v.home, sizeof v.home);
 if (contain_credential_listed_names(contain_names_in_force(WPE_CONTAIN_ENV_READ, contain_read_folders), &v) == 0 &&
     contain_credential_listed_grants(&v) == 0 && v.credential_listed.n) {
  contain_credential_note_text(&v, buf, n);
  contain_credential_said = 1;
  said = buf[0] != '\0';
 }
 wpe_contain_view_free(&v);
 return said;
}

/**
 * contain_swap_source_real - The real path of the source of a lane's --swap "SRC:DST".
 * @pair: the option's value; @out, @n: receive it.  Return: 1 when SRC is there, else 0.
 */
static int contain_swap_source_real(const char *pair, char *out, size_t n)
{
 char src[WPE_PATH_SIZE];
 const char *colon = strchr(pair, ':');

 if (!colon || (size_t)(colon - pair) >= sizeof src)
  return 0;
 memcpy(src, pair, (size_t)(colon - pair));
 src[colon - pair] = '\0';
 return realpath(src, out) != NULL && strlen(out) < n;
}

/** contain_credential_listed_lane - The credential places among a lane's --rw and --ro folders and --swap sources. */
static int contain_credential_listed_lane(const WpeContainLane *lane, WpeContainView *out)
{
 const WpeContainList *lists[2] = { &lane->rw, &lane->ro };
 char real[WPE_PATH_SIZE];
 size_t i, k;

 for (k = 0; k < 2; k++)
  for (i = 0; i < lists[k]->n; i++)
   if (realpath(lists[k]->v[i], real) && contain_credential_listed_note(out, real))
    return -1;
 for (i = 0; i < lane->swap.n; i++)
  if (contain_swap_source_real(lane->swap.v[i], real, sizeof real) && contain_credential_listed_note(out, real))
   return -1;
 return 0;
}

/** wpe_contain_lane_credential_note - See we_contain.h. */
int wpe_contain_lane_credential_note(const WpeContainLane *lane, char *buf, size_t n)
{
 WpeContainView v;
 int said = 0;

 buf[0] = '\0';
 memset(&v, 0, sizeof v);
 contain_home_real(v.home, sizeof v.home);
 if (contain_credential_listed_lane(lane, &v) == 0 && v.credential_listed.n) {
  contain_credential_note_text(&v, buf, n);
  said = buf[0] != '\0';
 }
 wpe_contain_view_free(&v);
 return said;
}

#define CONTAIN_LINK_NOTE_HEAD  "[AI] not shown to the command: "
#define CONTAIN_LINK_NOTE_ITEM  "%s%s (PATH link %s)"
#define CONTAIN_LINK_NOTE_MORE  " and %zu more"
#define CONTAIN_LINK_NOTE_TAIL  ". List the folder in %s to show it."
#define CONTAIN_LINK_NOTE_NAMES 2        /* the folders the line names (a pane line holds two long paths); the rest are counted */

/* Whose starts left links out.  The editor's own git and hook runs have a PATH of their own. */
enum { CONTAIN_LINKS_OF_COMMANDS, CONTAIN_LINKS_OF_HOSTED, CONTAIN_LINKS_OF_EDITOR, CONTAIN_LINKS_OF_MOST };

typedef struct {
 WpeContainList dirs;                     /* the folders PATH links led to that a start did not show ... */
 WpeContainList froms;                    /* ... the links, same order */
} ContainLinksUnshown;

static ContainLinksUnshown contain_links_out[CONTAIN_LINKS_OF_MOST];
static WpeContainList contain_links_missed;    /* the programs the user was told are behind such a link */
static int contain_link_said;              /* the note was said in this session */

/** contain_links_unshown_of - Whose links a start of the profile @p leaves out. */
static int contain_links_unshown_of(const WpeContainProfile *p)
{
 if (p->view == WPE_CONTAIN_VIEW_HOST)
  return CONTAIN_LINKS_OF_HOSTED;
 return p->view == WPE_CONTAIN_VIEW_TOOL ? CONTAIN_LINKS_OF_COMMANDS : CONTAIN_LINKS_OF_EDITOR;
}

/** contain_links_unshown_key - The setting whose folders the starts of @whose are shown. */
static const char *contain_links_unshown_key(int whose)
{
 return whose == CONTAIN_LINKS_OF_HOSTED ? CONTAIN_KEY_HOST_READ : CONTAIN_KEY_READ;
}

/** contain_links_unshown_free - Forget the links @out. */
static void contain_links_unshown_free(ContainLinksUnshown *out)
{
 wpe_contain_list_free(&out->dirs);
 wpe_contain_list_free(&out->froms);
}

/**
 * contain_links_unshown_keep - Keep what the view @v of a start of @whose left out of the PATH links.
 *
 * A start that left nothing out changes nothing: a link kept too long is spoken of only when a program of its
 * name is not found.
 */
static void contain_links_unshown_keep(const WpeContainView *v, int whose)
{
 ContainLinksUnshown *out = &contain_links_out[whose];
 size_t i;

 if (!v->links_unshown.n)
  return;
 contain_links_unshown_free(out);
 for (i = 0; i < v->links_unshown.n; i++)
  if (contain_list_push(&out->froms, v->links_unshown_from.v[i]) ||
      contain_list_push(&out->dirs, v->links_unshown.v[i]))
   return;
}

/** wpe_contain_test_links_unshown_keep - See we_contain.h. */
void wpe_contain_test_links_unshown_keep(const WpeContainView *v)
{
 contain_links_unshown_keep(v, v->host_files ? CONTAIN_LINKS_OF_HOSTED : CONTAIN_LINKS_OF_COMMANDS);
}

/** contain_link_name_of - The program name of a PATH link (its last component), as the user types it. */
static const char *contain_link_name_of(const char *link)
{
 const char *slash = strrchr(link, '/');

 return slash ? slash + 1 : link;
}

/**
 * contain_link_note_text - The note's words: folders left out, the links, the key.
 * @whose: whose starts left them out; @from, @to: the first one named and the one after the last; the rest of
 * the list is counted when @from is the first of all.
 */
static void contain_link_note_text(char *buf, size_t n, int whose, size_t from, size_t to)
{
 const ContainLinksUnshown *out = &contain_links_out[whose];
 WpeFmtText t;
 size_t i;

 wpe_fmt_begin_shown(&t, buf, n);
 wpe_fmt_add(&t, "%s", CONTAIN_LINK_NOTE_HEAD);
 for (i = from; i < to; i++)
  wpe_fmt_add(&t, CONTAIN_LINK_NOTE_ITEM, i > from ? CONTAIN_PROBE_SEP : "", out->dirs.v[i],
              contain_link_name_of(out->froms.v[i]));
 if (to - from == CONTAIN_LINK_NOTE_NAMES && out->dirs.n > to)
  wpe_fmt_add(&t, CONTAIN_LINK_NOTE_MORE, out->dirs.n - to);
 wpe_fmt_add(&t, CONTAIN_LINK_NOTE_TAIL, contain_links_unshown_key(whose));
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED)
  buf[0] = '\0';
}

/** wpe_contain_link_note_once - See we_contain.h. */
int wpe_contain_link_note_once(char *buf, size_t n)
{
 int whose = contain_links_out[CONTAIN_LINKS_OF_COMMANDS].dirs.n ? CONTAIN_LINKS_OF_COMMANDS : CONTAIN_LINKS_OF_HOSTED;
 size_t most = contain_links_out[whose].dirs.n;

 if (contain_link_said || !most)
  return 0;
 contain_link_note_text(buf, n, whose, 0, most < CONTAIN_LINK_NOTE_NAMES ? most : CONTAIN_LINK_NOTE_NAMES);
 contain_link_said = 1;
 return buf[0] != '\0';
}

/* The sentences in which a shell, git, make and the like say that they did not find a program.  Its name stands
   between @before and @after; no @before: behind the last ": ", or at the line's start; no @after: one word.
   @lead: what the sentence leaves out of the name.  "No such file or directory" alone is not here: a program says
   that of the files it was given. */
static const struct {
 const char *before, *after, *lead;
} contain_missed_says[] = {
 { NULL, ": not found", "" },                                       /* dash, ksh, busybox; type */
 { NULL, ": command not found", "" },                               /* bash */
 { "command not found: ", NULL, "" },                               /* zsh */
 { "Unknown command: ", NULL, "" },                                 /* fish */
 { "cannot run ", ": No such file or directory", "" },              /* git */
 { "git: ", " is not a git command", "git-" },                      /* git lfs, where git-lfs is the program */
 { "env: ", ": No such file or directory", "" },
 { "failed to run command ", ": No such file or directory", "" },   /* timeout, nohup, nice */
 { "xargs: ", ": No such file or directory", "" },
 { "make: ", ": No such file or directory", "" },
 { "]: ", ": No such file or directory", "" },                      /* make[1]: */
 { "exec: ", ": executable file not found", "" }                    /* programs written in Go */
};
#define CONTAIN_MISSED_LINE_MAX 1024      /* of a line's words, as far as such a sentence is looked for */
#define CONTAIN_MISSED_STATUS 127         /* what a shell ends with when it did not find the program */
#define CONTAIN_MISSED_QUOTES "'\"`"
#define CONTAIN_MISSED_GIT "git"
#define CONTAIN_MISSED_GIT_LEAD "git-"    /* git's command X is the program git-X */
#define CONTAIN_MISSED_MAKE "make"        /* how make's line on a failed recipe begins ... */
#define CONTAIN_MISSED_MAKE_TAIL " 127"   /* ... and ends, in every language */
#define CONTAIN_COMMAND_BLANKS " \t"
#define CONTAIN_COMMAND_ENDS ";|&()`\n"   /* behind one of these a shell reads the next program's name */

/** contain_missed_quote - How many bytes of a quotation mark begin @s, as programs put it around a name; 0 for none. */
static size_t contain_missed_quote(const char *s)
{
 static const char *const curled[] = { "\xe2\x80\x98", "\xe2\x80\x99", "\xe2\x80\x9c", "\xe2\x80\x9d",
                                       "\xe2\x80\x9e", "\xc2\xab", "\xc2\xbb" };   /* German and Polish; Spanish, French, Russian */
 size_t i;

 if (*s && strchr(CONTAIN_MISSED_QUOTES, *s))
  return 1;
 for (i = 0; i < sizeof curled / sizeof curled[0]; i++)
  if (strncmp(s, curled[i], strlen(curled[i])) == 0)
   return strlen(curled[i]);
 return 0;
}

/**
 * contain_missed_name - The program the sentence @k of contain_missed_says calls missing in @line.
 * @name: receives it, without its quotation marks.  Return: 1, or 0 when the line does not say that.
 */
static int contain_missed_name(const char *line, size_t k, char *name, size_t n)
{
 const char *before = contain_missed_says[k].before, *after = contain_missed_says[k].after;
 const char *from = before ? strstr(line, before) : line, *to, *colon;
 size_t len = 0;

 if (!from)
  return 0;
 from += before ? strlen(before) : 0;
 to = after ? strstr(from, after) : from + strcspn(from, " \t");
 if (!to)
  return 0;
 while (!before && (colon = strstr(from, ": ")) != NULL && colon < to)
  from = colon + 2;
 len = contain_missed_quote(from);
 if (len)
  from += len;
 for (len = 0; from + len < to && !contain_missed_quote(from + len); len++)
  ;
 return len && wpe_fmt_whole(name, n, "%s%.*s",contain_missed_says[k].lead, (int)len, from) == WPE_FMT_OK;
}

/** contain_missed_was_told - Was the user told in this session that the program behind @link is not shown? */
static int contain_missed_was_told(const char *link)
{
 size_t i;

 for (i = 0; i < contain_links_missed.n; i++)
  if (strcmp(contain_links_missed.v[i], link) == 0)
   return 1;
 return 0;
}

/**
 * contain_missed_link - The link of @out that is the program @name, one the user was not told of yet.
 * @name: as typed, or a whole path.  Return: its place in the list and 1 in @found, or 0 there.
 */
static size_t contain_missed_link(const ContainLinksUnshown *out, const char *name, int *found)
{
 size_t i;

 *found = 0;
 for (i = 0; i < out->dirs.n; i++)
  if (strcmp(strchr(name, '/') ? out->froms.v[i] : contain_link_name_of(out->froms.v[i]), name) == 0) {
   *found = !contain_missed_was_told(out->froms.v[i]);
   return i;
  }
 return 0;
}

/** contain_missed_program - Where the next program's name begins in the shell line @command; its end when there is none. */
static const char *contain_missed_program(const char *command)
{
 size_t len;

 for (;;) {
  command += strspn(command, CONTAIN_COMMAND_BLANKS CONTAIN_COMMAND_ENDS);
  len = strcspn(command, CONTAIN_COMMAND_BLANKS CONTAIN_COMMAND_ENDS);
  if (!memchr(command, '=', len))
   return command;
  command += len;                          /* VAR=value before the program */
 }
}

/** contain_missed_at - The link of @out that the word at @program is, also as git's command: "git lfs" is git-lfs. */
static size_t contain_missed_at(const ContainLinksUnshown *out, const char *program, int *found)
{
 char name[WPE_PATH_SIZE];
 size_t at, len = strcspn(program, CONTAIN_COMMAND_BLANKS CONTAIN_COMMAND_ENDS);

 *found = 0;
 if (WPE_FMT_WHOLE(name, "%.*s", (int)(len < sizeof name ? len : sizeof name), program) != WPE_FMT_OK)
  return 0;
 at = contain_missed_link(out, name, found);
 if (*found || strcmp(name, CONTAIN_MISSED_GIT) != 0)
  return at;
 program += len + strspn(program + len, CONTAIN_COMMAND_BLANKS);
 len = strcspn(program, CONTAIN_COMMAND_BLANKS CONTAIN_COMMAND_ENDS);
 if (WPE_FMT_WHOLE(name, CONTAIN_MISSED_GIT_LEAD "%.*s", (int)(len < sizeof name ? len : sizeof name), program) != WPE_FMT_OK)
  return 0;
 return contain_missed_link(out, name, found);
}

/** contain_missed_in_command - The first link of @out that stands where the shell line @command names a program. */
static size_t contain_missed_in_command(const ContainLinksUnshown *out, const char *command, int *found)
{
 size_t at;

 *found = 0;
 for (command = contain_missed_program(command); *command; command = contain_missed_program(command)) {
  at = contain_missed_at(out, command, found);
  if (*found)
   return at;
  command += strcspn(command, CONTAIN_COMMAND_ENDS);
 }
 return 0;
}

/** contain_missed_asked - Does the shell line @command itself name the program that is the link @link of @out? */
static int contain_missed_asked(const ContainLinksUnshown *out, const char *command, size_t link)
{
 int found;

 for (command = contain_missed_program(command); *command; command = contain_missed_program(command)) {
  if (contain_missed_at(out, command, &found) == link && found)
   return 1;
  command += strcspn(command, CONTAIN_COMMAND_ENDS);
 }
 return 0;
}

/**
 * contain_missed_in_words - The first link of @out that a sentence of @words calls missing.
 * @command: NULL, or the line of a command that did its work: a text it printed may hold such a sentence, so
 * only a program that line names counts.  @any: receives whether any program at all is called missing.
 */
static size_t contain_missed_in_words(const ContainLinksUnshown *out, const char *words, const char *command,
                                      int *found, int *any)
{
 char line[CONTAIN_MISSED_LINE_MAX], name[CONTAIN_MISSED_LINE_MAX];
 size_t k, at, len;

 *found = *any = 0;
 for (; *words; words += len + (words[len] == '\n')) {
  len = strcspn(words, "\n");
  (void)WPE_FMT_SHOWN(line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), words);
  for (k = 0; k < sizeof contain_missed_says / sizeof contain_missed_says[0]; k++) {
   if (!contain_missed_name(line, k, name, sizeof name))
    continue;
   *any = 1;
   at = contain_missed_link(out, name, found);
   *found = *found && (!command || contain_missed_asked(out, command, at));
   if (*found)
    return at;
  }
 }
 return 0;
}

/** contain_missed_colon - How many bytes of a colon begin @s, as the languages write it; 0 for none. */
static size_t contain_missed_colon(const char *s)
{
 static const char wide[] = "\xef\xbc\x9a";

 if (*s == ':')
  return 1;
 return strncmp(s, wide, strlen(wide)) == 0 ? strlen(wide) : 0;
}

/** contain_missed_marks - How many bytes of blanks and quotation marks begin @s. */
static size_t contain_missed_marks(const char *s)
{
 static const char *const blanks[] = { " ", "\xc2\xa0", "\xe2\x80\xaf" };   /* French has one between a mark and the name */
 size_t i, step, n = 0;

 do {
  step = contain_missed_quote(s + n);
  for (i = 0; !step && i < sizeof blanks / sizeof blanks[0]; i++)
   if (strncmp(s + n, blanks[i], strlen(blanks[i])) == 0)
    step = strlen(blanks[i]);
  n += step;
 } while (step);
 return n;
}

/**
 * contain_missed_stands - Does @name stand in @line where a shell, env or make puts the program it speaks of?
 *
 * That place is the same in every language: behind a colon or a quotation mark, and a colon follows.
 */
static int contain_missed_stands(const char *line, const char *name)
{
 size_t step, len = strlen(name);

 for (; *line; line++) {
  const char *at;

  step = contain_missed_colon(line);
  if (!step)
   step = contain_missed_quote(line);
  if (!step)
   continue;
  at = line + step + contain_missed_marks(line + step);
  if (strncmp(at, name, len) == 0 && contain_missed_colon(at + len + contain_missed_marks(at + len)))
   return 1;
 }
 return 0;
}

/** contain_missed_git_word - Is @line git's own word, in any language, on the command that the program @name is? */
static int contain_missed_git_word(const char *line, const char *name)
{
 size_t step, git = strlen(CONTAIN_MISSED_GIT), lead = strlen(CONTAIN_MISSED_GIT_LEAD);

 if (strncmp(line, CONTAIN_MISSED_GIT, git) != 0 || strncmp(name, CONTAIN_MISSED_GIT_LEAD, lead) != 0)
  return 0;
 line += git;
 line += contain_missed_marks(line);
 step = contain_missed_colon(line);
 if (!step)
  return 0;
 line += step;
 line += contain_missed_marks(line);
 return strncmp(line, name + lead, strlen(name + lead)) == 0 && contain_missed_quote(line + strlen(name + lead));
}

/**
 * contain_missed_line_ends - Is the line before @rest the one that says why a command ended with "not found"?
 * @status: how the command ended.  That is its last line, or the one before make's own with that number.
 */
static int contain_missed_line_ends(const char *rest, int status)
{
 size_t len, tail = strlen(CONTAIN_MISSED_MAKE_TAIL);

 if (!rest[strspn(rest, " \t\r\n")])
  return status == CONTAIN_MISSED_STATUS;
 rest++;
 len = strcspn(rest, "\n");
 return strncmp(rest, CONTAIN_MISSED_MAKE, strlen(CONTAIN_MISSED_MAKE)) == 0 && len > tail &&
        strncmp(rest + len - tail, CONTAIN_MISSED_MAKE_TAIL, tail) == 0;
}

/**
 * contain_missed_by_place - The first link of @out that a failed command's @words name where a missing program stands.
 * @status: how it ended; @every: look at each line, not only at the one that says why it ended.
 *
 * What the user gets: the same help where his shell, git and make speak his language.
 */
static size_t contain_missed_by_place(const ContainLinksUnshown *out, const char *words, int status, int every, int *found)
{
 char line[CONTAIN_MISSED_LINE_MAX];
 size_t i, len;

 *found = 0;
 for (; *words; words += len + (words[len] == '\n')) {
  int ends;

  len = strcspn(words, "\n");
  ends = every || contain_missed_line_ends(words + len, status);
  (void)WPE_FMT_SHOWN(line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), words);
  for (i = 0; i < out->dirs.n; i++) {
   const char *from = out->froms.v[i], *name = contain_link_name_of(from);

   if (!contain_missed_git_word(line, name) &&
       !(ends && (contain_missed_stands(line, name) || contain_missed_stands(line, from))))
    continue;
   *found = !contain_missed_was_told(from);
   if (*found)
    return i;
  }
 }
 return 0;
}

/** wpe_contain_link_missed - See we_contain.h. */
int wpe_contain_link_missed(const WpeContainProfile *p, const char *command, const char *words, int status,
                            char *buf, size_t n)
{
 int whose = contain_links_unshown_of(p), found = 0, any = 0;
 const ContainLinksUnshown *out = &contain_links_out[whose];
 size_t at;

 if (!out->dirs.n)
  return 0;
 words = words ? words : "";
 at = contain_missed_in_words(out, words, status == 0 ? command : NULL, &found, &any);
 if (!found && !any && (!command || status != 0))
  at = contain_missed_by_place(out, words, status, !command, &found);
 if (!found && !any && command && status == CONTAIN_MISSED_STATUS)
  at = contain_missed_in_command(out, command, &found);
 if (!found || wpe_contain_list_add(&contain_links_missed, out->froms.v[at]))
  return 0;
 contain_link_note_text(buf, n, whose, at, at + 1);
 return buf[0] != '\0';
}

#define CONTAIN_CACHES_NOTE_HEAD "[AI] the caches of these build tools are read-only here: "
#define CONTAIN_CACHES_NOTE_TAIL ". A build that has to write there fails. Writing needs bubblewrap 0.11 or later " \
 "and a disk that can take a private layer."
#define CONTAIN_CACHES_NOTE_UNWATCHED ". A build that has to write there fails. The system could not watch the way " \
 "to these folders for changes, so no private layer was laid; the next command tries again."

/** wpe_contain_caches_note_once - See we_contain.h. */
int wpe_contain_caches_note_once(char *buf, size_t n)
{
 WpeFmtText t;
 const char *last = NULL;
 int i;

 if (contain_caches_said || !contain_caches_flat)
  return 0;
 contain_caches_said = 1;
 wpe_fmt_begin_shown(&t, buf, n);
 wpe_fmt_add(&t, "%s", CONTAIN_CACHES_NOTE_HEAD);
 for (i = 0; contain_tool_caches[i].tool; i++) {
  if (!(contain_caches_flat & (1u << i)) || (last && strcmp(last, contain_tool_caches[i].tool) == 0))
   continue;                    /* a tool with two folders is named once */
  wpe_fmt_add(&t, "%s%s", last ? CONTAIN_PROBE_SEP : "", contain_tool_caches[i].tool);
  last = contain_tool_caches[i].tool;
 }
 wpe_fmt_add(&t, "%s", contain_caches_unwatched ? CONTAIN_CACHES_NOTE_UNWATCHED : CONTAIN_CACHES_NOTE_TAIL);
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED)
  buf[0] = '\0';
 return buf[0] != '\0';
}

/** wpe_contain_notice_reset - Let the notice be said again (the tests). */
void wpe_contain_notice_reset(void)
{
 int whose;

 contain_credential_said = 0;
 contain_notice_said = 0;
 contain_notice_net[0] = '\0';
 contain_hosted_said = 0;
 contain_home_said = 0;
 contain_link_said = 0;
 contain_caches_said = 0;
 contain_caches_flat = 0;
 for (whose = 0; whose < CONTAIN_LINKS_OF_MOST; whose++)
  contain_links_unshown_free(&contain_links_out[whose]);
 wpe_contain_list_free(&contain_links_missed);
}

/* ---- the plan, and the one way to start ------------------------------------ */

/* The reason leads with the key's name, so it survives a status row cut at 80 columns. */
#define CONTAIN_STRICT_REFUSAL \
 "AIContain strict: not started, the files and the network are not held yet (fs=none net=uncontrolled)"

/** wpe_contain_hooks_real_files - See we_contain.h. */
void wpe_contain_hooks_real_files(int on)
{
 contain_hooks_real = on != 0;
}

/* The hooks form is a private copy of the work tree and the git folder: a start that cannot make the
   copy would run the hooks, the staging and the commit on the user's own files. */
#define CONTAIN_HOOKS_COPY_REFUSAL \
 "not started: this system cannot make the private copy the hooks run in, and they would run on your files"

/**
 * contain_workspace_of - The folder the child works in.
 * @spec: the start; @buf: storage when the editor's own folder is used.
 * Return: @spec's folder, else the editor's current one; NULL when neither is known.
 */
static const char *contain_workspace_of(const WpeChildSpec *spec, char *buf, size_t n)
{
 if (spec->cwd && *spec->cwd)
  return spec->cwd;
 return getcwd(buf, n);
}

/**
 * contain_workspace_too_long - Is the folder the child works in one the system
 * could not open?
 * @workspace: the folder, or NULL.
 *
 * Such a start is refused with the owner's sentence: the child could not
 * change into it, and a PATH judged against a cut folder would be judged
 * against the wrong one.
 * Return: 1 when it does not fit a path buffer, 0 otherwise.
 */
static int contain_workspace_too_long(const char *workspace)
{
 char real[WPE_PATH_SIZE];

 if (!workspace || !*workspace)
  return 0;
 return contain_real(workspace, real, sizeof real) < 0;
}

/**
 * contain_resolve_program - The path execve runs.
 * @p: the profile; @spec: the start; @env: the child's environment (its PATH is searched); @workspace: where it works.
 * Return: malloc'd.  A name with a '/' is used as written; a bare name is
 * looked for along the child's PATH; one that is not there, or that the
 * profile may not run, becomes "", which execve refuses with ENOENT, so a
 * program in the working folder is never run by accident.
 */
static char *contain_resolve_program(const WpeContainProfile *p, const WpeChildSpec *spec, char *const *env,
                                     const char *workspace)
{
 const char *name = spec->argv[0];
 const char *path = contain_env_value(env, "PATH");
 char *found, root[WPE_PATH_SIZE];
 int known = workspace && *workspace && contain_real(workspace, root, sizeof root) == 0;

 if (strchr(name, '/'))
  return strdup(name);
 found = path ? contain_resolve_for(p, name, path, known ? root : NULL) : NULL;
 return found ? found : strdup("");
}

/* What ends the first word of a shell line, and what makes it more than the bare name of a program. */
#define CONTAIN_LINE_BLANKS " \t\n"
#define CONTAIN_LINE_NOT_A_NAME "/=$`'\"\\;&|<>(){}*?[~#"

/**
 * contain_line_program_refused - Does the line of the user's hosted command begin with a program it may not run?
 * @p: the profile; @spec: the start, a shell with "-c" and his line; @env: the child's environment; @workspace:
 * where it works; @buf, @n: receive the sentence.
 *
 * What the user gets: his command by a bare name follows the rule of the built-in engine and gives the same reason.
 * The shell looks the name up along the PATH by itself, so a link into a project is found out here, before it runs.
 * Return: 1 with the sentence, 0 when the line may run.
 */
static int contain_line_program_refused(const WpeContainProfile *p, const WpeChildSpec *spec, char *const *env,
                                        const char *workspace, char *buf, size_t n)
{
 const char *path = contain_env_value(env, "PATH"), *line;
 char name[WPE_NAME_SIZE], root[WPE_PATH_SIZE], file[WPE_PATH_SIZE], *first, *may;
 size_t len;
 int refused = 0;

 if (p->engine != WPE_CONTAIN_ENGINE_COMMAND || !path || !spec->argv[1] || strcmp(spec->argv[1], "-c") != 0 ||
     !spec->argv[2] || !workspace || !*workspace || contain_real(workspace, root, sizeof root) < 0)
  return 0;
 line = spec->argv[2] + strspn(spec->argv[2], CONTAIN_LINE_BLANKS);
 len = strcspn(line, CONTAIN_LINE_BLANKS);
 if (len == 0 || len >= sizeof name || strcspn(line, CONTAIN_LINE_NOT_A_NAME) < len)
  return 0;
 memcpy(name, line, len);                    /* shorter than the room, judged above */
 name[len] = '\0';
 first = wpe_contain_resolve(name, path);
 may = contain_resolve_for(p, name, path, root);
 if (first && (!may || strcmp(first, may) != 0)) {
  refused = wpe_path_copy(file, sizeof file, first) == 0;
  *strrchr(first, '/') = '\0';
  contain_note_make_loose(p, name, first, file, root, buf, n);
 } else if (!first) {
  refused = wpe_contain_engine_note(p, name, workspace, buf, n);
 }
 free(first);
 free(may);
 return refused;
}

/** contain_program_refused - Is there a program this start may not run, by its name or by the user's line?  The words go into @plan. */
static int contain_program_refused(const WpeContainProfile *p, const WpeChildSpec *spec, WpeContainPlan *plan,
                                   const char *workspace)
{
 if (!plan->prog[0])
  return wpe_contain_engine_note(p, spec->argv[0], workspace, plan->refusal, sizeof plan->refusal);
 return contain_line_program_refused(p, spec, plan->vec, workspace, plan->refusal, sizeof plan->refusal);
}

/**
 * contain_strict_refuses - Must this start be refused because the user asked
 * for Strict and this system cannot hold what Strict needs?
 * @p: the profile.
 */
static int contain_strict_refuses(const WpeContainProfile *p)
{
 WpeContainReport r;

 if (wpe_contain_mode() != WPE_CONTAIN_MODE_STRICT)
  return 0;
 if (p->facts == WPE_CONTAIN_FACTS_USER)
  p = &wpe_contain_git_facts;      /* the listing of the user's own config files runs outside the sandbox on purpose (it reads data, nothing runs): Strict judges it by what the contained question next to it needs */
 wpe_contain_report(p, &r);
 return !r.held;
}

static unsigned long long contain_fsize_clamped(unsigned long long wanted);

/**
 * contain_plan_limits - Set the limits the mode allows.
 * @plan: the plan being made; @p: the profile (a hosted program keeps its limits when only the
 * environment says Off).
 *
 * Off is the environment alone.
 */
static void contain_plan_limits(WpeContainPlan *plan, const WpeContainProfile *p)
{
 if (contain_mode_of(p) == WPE_CONTAIN_MODE_OFF)
  return;
 plan->child.core_zero = 1;
 plan->child.no_new_privs = 1;
 plan->child.fsize_limit = contain_fsize_clamped(contain_fsize_in_force());
}

/**
 * contain_fsize_clamped - Keep the file-size limit within what the editor
 * itself inherited.
 * @wanted: the limit asked for in bytes (0 = none).
 *
 * A child may lower its hard limit but never raise it, so when the editor
 * runs under a smaller hard limit (a login shell's, a container's) asking for
 * more would fail every assistant command at its start.  The child gets the
 * smaller of the two.
 * Return: the limit to set; 0 when none was asked for.
 */
static unsigned long long contain_fsize_clamped(unsigned long long wanted)
{
 struct rlimit now;

 if (wanted == 0 || getrlimit(RLIMIT_FSIZE, &now) != 0)
  return wanted;
 if (now.rlim_max != RLIM_INFINITY && wanted > (unsigned long long)now.rlim_max)
  return (unsigned long long)now.rlim_max;
 return wanted;
}

/**
 * contain_program_vector - The command as the sandbox runs it: the start's
 * own words, the program as the owner resolved it.
 * @plan: the plan (its resolved program); @spec: the start.
 * Return: a NULL-terminated array whose strings are borrowed (free the array
 * only), or NULL out of memory.
 */
static char **contain_program_vector(const WpeContainPlan *plan, const WpeChildSpec *spec)
{
 size_t n = 0, i;
 char **program;

 while (spec->argv[n])
  n++;
 program = calloc(n + 1, sizeof *program);
 if (!program)
  return NULL;
 program[0] = plan->prog;
 for (i = 1; i < n; i++)
  program[i] = spec->argv[i];
 return program;
}

/** contain_wrapper_program - The program the child is exec'd as: pasta when the network is one pasta makes, else bubblewrap. */
static const char *contain_wrapper_program(const WpeContainView *v, const WpeContainSystem *sys)
{
 if (contain_net_uses_pasta(v->net))
  return sys->pasta_path;
 return sys->bwrap;
}

/** The sentence for a folder the user listed for the hosted command that the place gate refuses. */
#define CONTAIN_PLACE_REFUSAL_FMT "[AI] not started: %s lists %s, which %s."

/* The sentence for a workspace too wide to protect: what it is, and what the user does next.  The status
   row keeps the end of a long line, so the end says the verdict and the next step. */
#define CONTAIN_WORKSPACE_REFUSAL_FMT \
 "[AI] not started: the workspace %s %s. It is too wide to protect: open a project folder and start again."

/**
 * contain_plan_refuse_place - Refuse the start because a folder the user listed may not be shown.
 * @plan: the plan being made; @v: the view, which names the folder, the reason and the key.
 *
 * What the user gets: the pane says which key lists which folder and why it is not allowed (it is
 * the home, a folder above it, or one of the folders the sandbox keeps empty), instead of the
 * command starting without what was listed, or not starting and saying nothing.
 */
static void contain_plan_refuse_place(WpeContainPlan *plan, const WpeContainView *v)
{
 if (v->refused_say[0])
  WPE_FMT_SHOWN(plan->refusal, "%s", v->refused_say);
 else if (strcmp(v->refused_key, CONTAIN_KEY_WORKSPACE) == 0)
  WPE_FMT_SHOWN(plan->refusal, CONTAIN_WORKSPACE_REFUSAL_FMT, v->refused_place, v->refused_why);
 else
  WPE_FMT_SHOWN(plan->refusal, CONTAIN_PLACE_REFUSAL_FMT, v->refused_key, v->refused_place, v->refused_why);
 plan->child.refusal = plan->refusal;
}

/* The most arguments bubblewrap takes in one start (MAX_ARGS in its bubblewrap.c; the arguments of `--args FD` count too). */
#define CONTAIN_BWRAP_ARGS_MAX 9000

#define CONTAIN_ARGS_REFUSAL_FMT \
 "[AI] not started: the sandbox would need %lu arguments and bubblewrap takes at most %d. Many links of the PATH lead to " \
 "places of their own: take that folder off the PATH of the editor, or let its links lead into fewer folders."

/** contain_argv_count - How many words a NULL-ended argument vector has. */
static size_t contain_argv_count(char *const *argv)
{
 size_t n = 0;

 while (argv[n])
  n++;
 return n;
}

/**
 * contain_plan_refuse_args - Refuse a start whose command line is longer than bubblewrap takes.
 * @plan: the plan being made; @count: the words the line has.
 *
 * What the user gets: the pane says what is too many, before anything starts, and what to do about it,
 * and not an error of the sandbox's own tool that the command did not start.
 */
static void contain_plan_refuse_args(WpeContainPlan *plan, size_t count)
{
 WPE_FMT_SHOWN(plan->refusal, CONTAIN_ARGS_REFUSAL_FMT, (unsigned long)count, CONTAIN_BWRAP_ARGS_MAX);
 plan->child.refusal = plan->refusal;
 wpe_contain_env_free(plan->wrap);       /* no line is kept for a start that does not happen */
 plan->wrap = NULL;
}

/* The sentences of a start that does not happen because the refused table cannot be made. */
#define CONTAIN_SAY_TABLE_FULL \
 "[AI] not started: this computer has more addresses and networks than the sandbox can keep out of reach " \
 "(the limit is 256), and a shorter list would leave some of them open."
#define CONTAIN_SAY_TABLE_LINK \
 "[AI] not started: a network of this computer lies in 192.0.2.0/24, the range the sandbox uses for its own link."
#define CONTAIN_SAY_TABLE_UNREAD \
 "[AI] not started: the editor could not read this computer's addresses and routes, so it cannot tell what to keep out of reach."

/**
 * contain_plan_refuse_net - Turn a failed route table into a refused start with its reason.
 * @plan: the plan being made; @err: the errno wpe_contain_ns_argv left.
 *
 * What the user gets: a computer with too many networks (a host full of container bridges) or one
 * whose routes cannot be read gets a sentence that says why the command did not run, and never a
 * command that runs with part of the network left open.
 * Return: 1 when @err names a table failure and the plan now refuses the start, 0 otherwise
 * (out of memory: the caller fails the plan).
 */
static int contain_plan_refuse_net(WpeContainPlan *plan, int err)
{
 const char *say;

 if (err == E2BIG)
  say = CONTAIN_SAY_TABLE_FULL;
 else if (err == EADDRINUSE)
  say = CONTAIN_SAY_TABLE_LINK;
 else if (err == EIO)
  say = CONTAIN_SAY_TABLE_UNREAD;
 else
  return 0;
 WPE_FMT_SHOWN(plan->refusal, "%s", say);
 plan->child.refusal = plan->refusal;
 return 1;
}

/**
 * contain_plan_pins_keep - Keep the view's pins in the plan, in order.
 * @plan: the plan being made; @v: the view.
 *
 * What the user gets: the start can name a place from its number when the sandbox says that place
 * was replaced.  Return: 0, or -1 out of memory.
 */
static int contain_plan_pins_keep(WpeContainPlan *plan, const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->pins.n; i++)
  if (contain_pin_watched(v, i) && wpe_contain_list_add(&plan->pins, v->pins.v[i]) != 0)
   return -1;
 return 0;
}

/** wpe_contain_test_plan_pins - contain_plan_pins_keep for the unit tests: the plan's list of places for a view. */
int wpe_contain_test_plan_pins(WpeContainPlan *plan, const WpeContainView *v)
{
 return contain_plan_pins_keep(plan, v);
}

/**
 * contain_plan_stderr - What the owner of the child does with its descriptor 2
 * in a sandbox that makes the command's standard error as @streams says.
 * @plan: the plan being made; @streams: WPE_CONTAIN_STREAMS_*.
 *
 * The sandbox's words stay apart: on a stream of their own where the command
 * gets another, or before the mark where the caller reads this one.
 */
static void contain_plan_stderr(WpeContainPlan *plan, int streams)
{
 plan->child.words_apart = streams == WPE_CONTAIN_STREAMS_OUT ||
                           streams == WPE_CONTAIN_STREAMS_NULL;
 plan->child.errors_marked = streams == WPE_CONTAIN_STREAMS_OWN;
}

/**
 * contain_plan_wrap - Have the child run inside its sandbox.
 * @plan: the plan being made; @p: the profile; @sys: what the system gives;
 * @spec: the start.
 *
 * The program the wrapper execs is pasta (the open network) or bwrap; the
 * command is the end of its vector.  A child with a helper as its first
 * process is supervised: its polite end and its exact status travel over the
 * channel the owner of the child makes.  A machine whose refused table cannot
 * be made leaves a plan that refuses the start (contain_plan_refuse_net).
 * Return: 0, or -1 out of memory.
 */
static int contain_plan_wrap(WpeContainPlan *plan, const WpeContainProfile *p,
                             const WpeContainSystem *sys, const WpeChildSpec *spec)
{
 WpeContainView v;
 WpeContainNamesIn in;
 WpeContainDns names;
 char **program = contain_program_vector(plan, spec);
 int rc = -1, wrap_err = ENOMEM;

 if (!program)
  return -1;
 in.prog = plan->prog;
 in.path = contain_env_value(plan->vec, "PATH");
 if (contain_view_make(&v, p, sys, spec, &in) == 0) {
  if (v.refused_why) {
   contain_plan_refuse_place(plan, &v);      /* a folder the user listed that the gate refuses: no start, and the words say why */
   wpe_contain_view_free(&v);
   free(program);
   return 0;
  }
  plan->wrap = v.git_note[0] && contain_plan_git_note(plan, &v) != 0 ? NULL : wpe_contain_ns_argv(&v, program);
  wrap_err = plan->wrap ? 0 : errno;
  if (plan->wrap && contain_argv_count(plan->wrap) > CONTAIN_BWRAP_ARGS_MAX) {
   contain_plan_refuse_args(plan, contain_argv_count(plan->wrap));    /* said before the start, not by bubblewrap's error */
   wpe_contain_view_free(&v);
   free(program);
   return 0;
  }
  plan->wrapper = strdup(contain_wrapper_program(&v, sys));
  rc = (plan->wrap && plan->wrapper && contain_plan_pins_keep(plan, &v) == 0) ? 0 : -1;
  plan->child.places = plan->pins.v;
  plan->child.places_n = plan->pins.n;
  if (rc == 0 && v.hold) {                 /* the start is held: the plan carries the watch to the child's owner */
   plan->hold = v.hold;
   v.hold = NULL;
   plan->child.hold = wpe_contain_hold_look;
   plan->child.hold_ud = &plan->hold;
  }
  contain_swap_seam(WPE_CONTAIN_SWAP_AFTER_PIN, v.profile_name, v.scratch);
  contain_plan_stderr(plan, v.streams);
  plan->child.unstarted_note = v.overlay_deep ? WPE_CHILD_NOTE_OVERLAY_DEEP : WPE_CHILD_NOTE_NONE;
  contain_links_unshown_keep(&v, contain_links_unshown_of(p));
  if (rc == 0 && p->git_form == WPE_CONTAIN_FORM_HOOKS && contain_plan_env_hook_caches(plan, &v) != 0)
   rc = -1;
  if (rc == 0 && contain_plan_env_tool_caches(plan, &v) != 0)
   rc = -1;
 }
 wpe_contain_view_free(&v);
 free(program);
 if (rc != 0 && !plan->wrap && contain_plan_refuse_net(plan, wrap_err))
  return 0;
 if (rc != 0)
  return -1;
 plan->child.prog = plan->wrapper;
 plan->child.argv = plan->wrap;
 plan->child.own_pids = 1;       /* contain_argv_flags asks bubblewrap for it in every wrap */
 plan->child.supervised = sys->supervised && p->view != WPE_CONTAIN_VIEW_HOST;
 if (contain_net_uses_pasta(contain_network_in_force(p, sys, &names)))
  plan->child.no_new_privs = 0;  /* pasta cannot start its command with it; the helper sets it on the command */
 return 0;
}

/* The sentence for a command the helper alone cannot hold. */
#define CONTAIN_HOST_MASKED_REFUSAL \
 "[AI] this command is not run: a folder the assistant must not read (your credentials) lies inside " \
 "the workspace, and without bubblewrap this system cannot hide it. Install bubblewrap, or work in a folder that does not hold it."

/* The sentence for a lane's folder the helper alone cannot give whole: option, folder. */
#define CONTAIN_LANE_HELD_MASKED_FMT \
 "[AI] not started: %s lists %s, which holds a place your credentials are kept in, and without bubblewrap " \
 "this system cannot hide it. Install bubblewrap, or list a folder that does not hold it."

/**
 * contain_lane_list_masked - The first folder of a lane's list that holds a path the view hides.
 * @v: the view, its masks made; @l: the lane's folders as given; @out, @n: receive its real path.
 * Return: 1 when one does.
 */
static int contain_lane_list_masked(const WpeContainView *v, const WpeContainList *l, char *out, size_t n)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (contain_real(l->v[i], out, n) == 0 && contain_lock_holds_mask(v, out))
   return 1;
 return 0;
}

/**
 * contain_lane_held_masked - Refuse a lane's folder that holds a credential place where only the helper holds.
 * @v: the view; @plan: receives the refusal.
 * Return: 1 when the start is refused.
 *
 * What the user gets: without bubblewrap a folder is given whole or not at all, and a folder that holds
 * a credential place is not given; a lane is never run with less than it asked for, so `--ro ~` there
 * is refused with the option and the folder instead of running with the folder silently left out.
 */
static int contain_lane_held_masked(const WpeContainView *v, WpeContainPlan *plan)
{
 char real[WPE_PATH_SIZE];
 const char *key = NULL;

 if (!contain_lane)
  return 0;
 if (contain_lane_list_masked(v, &contain_lane->rw, real, sizeof real))
  key = WPE_LANE_OPT_RW;
 else if (contain_lane_list_masked(v, &contain_lane->ro, real, sizeof real))
  key = WPE_LANE_OPT_RO;
 if (!key)
  return 0;
 WPE_FMT_SHOWN(plan->refusal, CONTAIN_LANE_HELD_MASKED_FMT, key, real);
 return 1;
}

/**
 * contain_host_masked - Does a place the command may write hold a path to hide?
 * @v: the view.
 * Return: 1 when the workspace (or another writable place) holds one: Landlock
 * grants a folder whole and cannot cut a credential folder out of it.
 */
static int contain_host_masked(const WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->roots.n; i++)
  if (contain_lock_holds_mask(v, v->roots.v[i]))
   return 1;
 for (i = 0; i < v->rw.n; i++)
  if (contain_lock_holds_mask(v, v->rw.v[i]))
   return 1;
 for (i = 0; i < v->sockets.n; i++)
  if (contain_lock_holds_mask(v, v->sockets.v[i]))
   return 1;
 return 0;
}

/* ---- read-only inside a writable place, without a mount -------------------------------- */

/* Landlock only allows, and a rule on a folder covers everything below it, so
   a place inside the workspace (the repository's own folder, the programs the
   editor runs) cannot be made read-only under a writable folder.  It can be
   left out: every folder on the way from the writable place down to it is
   given read and run rights only, and each other entry of those folders is
   given the writable ones.  What the command gives up is the top of the
   workspace: it can change what is there and below it, but make no new name
   and rename nothing at that level (nor in the folder of a protected place on
   the way), and so cannot move or replace the folder that holds the place. */
#define CONTAIN_ADDITIVE_ENTRIES_MAX 4096   /* the most entries listed at the top; past it the start is refused */
#define CONTAIN_ADD_OK      0
#define CONTAIN_ADD_REFUSED 1               /* the folder cannot be opened up entry by entry */
#define CONTAIN_ADD_MEMORY  (-1)
#define CONTAIN_SCRATCH_SUB "scratch"       /* below the run's own folder */

/* The sentence for a workspace the step without bubblewrap cannot open up that way. */
#define CONTAIN_ADDITIVE_REFUSAL \
 "[AI] this command is not run: the top of the workspace is fixed on this system (no bubblewrap), " \
 "and this workspace is too large to open up around the repository's own folder (more than 4096 entries " \
 "beside it, or too many folders to look in). Install bubblewrap, or work in a smaller folder."

/** contain_protect_add - Add @path to the places that must stay unchanged when it exists. */
static int contain_protect_add(WpeContainList *prot, const char *path)
{
 struct stat st;

 if (lstat(path, &st) != 0)
  return CONTAIN_ADD_OK;
 return wpe_contain_list_add(prot, path) == 0 ? CONTAIN_ADD_OK : CONTAIN_ADD_MEMORY;
}

/**
 * contain_protect_git - The repository's own folders under @root, from the one owner of "where git is".
 * @root: a writable place; @prot: receives them.
 * Return: CONTAIN_ADD_OK, CONTAIN_ADD_REFUSED when the scan could not look at everything (a repository
 * it did not see would be left writable) or CONTAIN_ADD_MEMORY.
 *
 * The scan (we_gitscan.c) finds every git folder, git file and link below the workspace, a repository of
 * its own in a subfolder included, and the folder objects and refs are shared in.  What git runs from
 * the places the repository's configuration names (a hooks folder elsewhere in the workspace) is the
 * review's question to git (we_gitfacts.h): when its answer for this workspace is kept, the places git
 * runs are protected too.
 */
static int contain_protect_git(const char *root, WpeContainList *prot)
{
 WpeGitScan scan;
 const WpeGitFacts *facts;
 size_t i;
 int rc = CONTAIN_ADD_OK;

 if (wpe_git_scan(root, &scan) != 0) {
  wpe_git_scan_free(&scan);
  return CONTAIN_ADD_MEMORY;
 }
 if (scan.partial)
  rc = CONTAIN_ADD_REFUSED;
 for (i = 0; i < scan.n && rc == CONTAIN_ADD_OK; i++) {
  const WpeGitEntry *e = &scan.v[i];

  if (contain_inside(e->path, root) && contain_protect_add(prot, e->path) != CONTAIN_ADD_OK)
   rc = CONTAIN_ADD_MEMORY;
  if (rc == CONTAIN_ADD_OK && e->gitdir[0] && contain_inside(e->gitdir, root) &&
      contain_protect_add(prot, e->gitdir) != CONTAIN_ADD_OK)
   rc = CONTAIN_ADD_MEMORY;
  if (rc == CONTAIN_ADD_OK && e->common[0] && contain_inside(e->common, root) &&
      contain_protect_add(prot, e->common) != CONTAIN_ADD_OK)
   rc = CONTAIN_ADD_MEMORY;
 }
 wpe_git_scan_free(&scan);
 facts = wpe_gitfacts_cache_get(root);
 for (i = 0; facts && rc == CONTAIN_ADD_OK && i < facts->n; i++)
  if (facts->v[i].runs && facts->v[i].real && contain_inside(facts->v[i].real, root) &&
      strcmp(facts->v[i].real, root) != 0 && contain_protect_add(prot, facts->v[i].real) != CONTAIN_ADD_OK)
   rc = CONTAIN_ADD_MEMORY;
 return rc;
}

/**
 * contain_protect_collect - The places inside @root that must stay unchanged.
 * @v: the view; @root: a writable place; @prot: receives them.
 * Return: CONTAIN_ADD_OK, CONTAIN_ADD_REFUSED or CONTAIN_ADD_MEMORY.
 *
 * What the view names read-only inside it (the one list both steps are built
 * from), the repository's own folders (contain_protect_git), and the programs
 * of the editor itself when they are run from there (the helper falls back to
 * the editor's folder): a command that could change one of them would have the
 * next start run without the walls.
 */
static int contain_protect_collect(const WpeContainView *v, const char *root, WpeContainList *prot)
{
 char self[WPE_PATH_SIZE];
 size_t i;
 int rc;

 for (i = 0; i < v->ro.n; i++)
  if (strcmp(v->ro.v[i], root) != 0 && contain_inside(v->ro.v[i], root) &&
      contain_protect_add(prot, v->ro.v[i]) != CONTAIN_ADD_OK)
   return CONTAIN_ADD_MEMORY;
 rc = contain_protect_git(root, prot);
 if (rc != CONTAIN_ADD_OK)
  return rc;
 if (v->helper && v->helper[0] && contain_inside(v->helper, root) && contain_protect_add(prot, v->helper) != CONTAIN_ADD_OK)
  return CONTAIN_ADD_MEMORY;
 if (contain_own_program(self) && contain_inside(self, root) &&
     contain_protect_add(prot, self) != CONTAIN_ADD_OK)
  return CONTAIN_ADD_MEMORY;
 return CONTAIN_ADD_OK;
}

/** contain_protect_named - Is @path one of the protected places? */
static int contain_protect_named(const WpeContainList *prot, const char *path)
{
 size_t i;

 for (i = 0; i < prot->n; i++)
  if (strcmp(prot->v[i], path) == 0)
   return 1;
 return 0;
}

/** contain_protect_below - Does a protected place lie strictly under @dir? */
static int contain_protect_below(const WpeContainList *prot, const char *dir)
{
 size_t i;

 for (i = 0; i < prot->n; i++)
  if (strcmp(prot->v[i], dir) != 0 && contain_inside(prot->v[i], dir))
   return 1;
 return 0;
}

/**
 * contain_additive_entry - Grant one entry of an opened-up folder, if it is one a command may change.
 * @v: the view; @path: the entry; @st: what lstat said of it.
 * Return: CONTAIN_ADD_OK or CONTAIN_ADD_MEMORY.
 *
 * A link is never granted: a rule made from a path follows it, and an entry
 * that points at the repository's folder or the user's keys would hand over
 * its target.  A file with other names is not granted either: the grant is on
 * the file itself, so every other name of it (one inside a protected place)
 * would be as writable.  The entry is granted by identity (device and inode):
 * the helper opens it again without following a link and refuses one that is
 * not that file any more.  Left out, an entry is only read, which is the safe
 * side.
 */
static int contain_additive_entry(WpeContainView *v, const char *path, const struct stat *st)
{
 char id[WPE_PATH_SIZE + 2 * WPE_FMT_DIGITS(unsigned long long) + 4];

 if (S_ISLNK(st->st_mode) || (S_ISREG(st->st_mode) && st->st_nlink > 1))
  return CONTAIN_ADD_OK;
 if (WPE_FMT_WHOLE(id, "%llu:%llu:%s", (unsigned long long)st->st_dev, (unsigned long long)st->st_ino, path) !=
     WPE_FMT_OK)
  return CONTAIN_ADD_OK;
 return wpe_contain_list_add(&v->additive_rw, id) == 0 ? CONTAIN_ADD_OK : CONTAIN_ADD_MEMORY;
}

static int contain_additive_dir(WpeContainView *v, const char *dir, const WpeContainList *prot, size_t *entries);

/**
 * contain_additive_one - Judge one entry of an opened-up folder.
 * @v, @dir, @prot, @entries: as contain_additive_dir; @name: the entry.
 */
static int contain_additive_one(WpeContainView *v, const char *dir, const WpeContainList *prot, size_t *entries,
                                const char *name)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(path, sizeof path, dir, name) != 0)
  return CONTAIN_ADD_REFUSED;
 if (contain_protect_named(prot, path) || lstat(path, &st) != 0)
  return CONTAIN_ADD_OK;
 if (S_ISDIR(st.st_mode) && contain_protect_below(prot, path))
  return contain_additive_dir(v, path, prot, entries);
 return contain_additive_entry(v, path, &st);
}

/**
 * contain_additive_dir - Open @dir up entry by entry: it is read and run only, each entry is granted.
 * @v: the view; @dir: a folder with a protected place below it; @prot: the
 * protected places; @entries: how many entries were listed so far in all.
 * Return: CONTAIN_ADD_OK, CONTAIN_ADD_REFUSED (too many entries, or a folder
 * that cannot be read) or CONTAIN_ADD_MEMORY.
 */
static int contain_additive_dir(WpeContainView *v, const char *dir, const WpeContainList *prot, size_t *entries)
{
 struct dirent *e;
 DIR *d;
 int rc = CONTAIN_ADD_OK;

 if (wpe_contain_list_add(&v->additive_ro, dir) != 0)
  return CONTAIN_ADD_MEMORY;
 d = opendir(dir);
 if (!d)
  return CONTAIN_ADD_REFUSED;
 while (rc == CONTAIN_ADD_OK && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  if (++*entries > CONTAIN_ADDITIVE_ENTRIES_MAX)
   rc = CONTAIN_ADD_REFUSED;
  else
   rc = contain_additive_one(v, dir, prot, entries, e->d_name);
 }
 closedir(d);
 return rc;
}

/** contain_additive_place - Open one writable place up entry by entry when it holds a place to protect. */
static int contain_additive_place(WpeContainView *v, const char *place)
{
 WpeContainList prot;
 size_t k, entries = 0;
 int rc;

 memset(&prot, 0, sizeof prot);
 rc = contain_protect_collect(v, place, &prot);
 if (rc == CONTAIN_ADD_OK && prot.n > 0)
  rc = contain_additive_dir(v, place, &prot, &entries);
 if (rc == CONTAIN_ADD_OK && prot.n > 0 && wpe_contain_list_add(&v->additive_roots, place) != 0)
  rc = CONTAIN_ADD_MEMORY;
 for (k = 0; rc == CONTAIN_ADD_OK && k < prot.n; k++)
  if (wpe_contain_list_add(&v->protect, prot.v[k]) != 0)
   rc = CONTAIN_ADD_MEMORY;
 wpe_contain_list_free(&prot);
 return rc;
}

/**
 * contain_view_additive - Make the writable places of a view that hold a place to protect
 * into folders opened up entry by entry (the one decision, called where the
 * masks are judged).
 * @v: the view, of the helper alone.
 * Return: CONTAIN_ADD_OK, CONTAIN_ADD_REFUSED or CONTAIN_ADD_MEMORY.
 *
 * A place with nothing to protect inside it stays granted whole.  A hidden
 * place (a credential folder inside the workspace) is not this function's: it
 * is refused by contain_host_masked.
 */
static int contain_view_additive(WpeContainView *v)
{
 size_t i;
 int rc = CONTAIN_ADD_OK;

 for (i = 0; i < v->roots.n && rc == CONTAIN_ADD_OK; i++)
  if (!contain_chain_has(&v->ro, v->roots.v[i]))        /* the home is not granted itself, only its open entries are */
   rc = contain_additive_place(v, v->roots.v[i]);
 for (i = 0; i < v->rw.n && rc == CONTAIN_ADD_OK; i++)
  if (contain_under_any(&v->roots, v->rw.v[i]))
   rc = contain_additive_place(v, v->rw.v[i]);
 return rc;
}

/**
 * contain_view_scratch - Make the command's own scratch folder, instead of the host's /tmp.
 * @v: the view, of the helper alone.
 *
 * The host's /tmp holds other programs' files of the same user (ticket caches,
 * the editor's own rooms): as scratch it was a read and a write outside the
 * view.  The editor's own run folder is private to this run and goes away with it.
 */
static void contain_view_scratch(WpeContainView *v)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 char real[WPE_PATH_SIZE];

 v->scratch[0] = '\0';
 if (wpe_own_dir(WPE_OWN_RUN, CONTAIN_SCRATCH_SUB, WPE_OWN_MAKE, &d, &o) != 0 || !realpath(d.path, real))
  return;
 if (wpe_path_copy(v->scratch, sizeof v->scratch, real) != 0)
  v->scratch[0] = '\0';
}

#define CONTAIN_TMPDIR_ENTRY "TMPDIR="

/**
 * contain_plan_tmpdir - Tell the command where its scratch folder is.
 * @plan: the plan, whose environment is built; @scratch: the folder, "" for none.
 * Return: 0, or -1 out of memory.
 *
 * The user's own TMPDIR (usually /tmp) names a folder the command is not
 * given, so a program that honours it would fail on its first temporary file.
 * It is replaced by the command's own folder; with none, it is dropped.
 */
static int contain_plan_tmpdir(WpeContainPlan *plan, const char *scratch)
{
 size_t i, key = strlen(CONTAIN_TMPDIR_ENTRY);
 char *entry = NULL;

 if (scratch[0]) {
  entry = malloc(key + strlen(scratch) + 1);
  if (!entry)
   return -1;
  memcpy(entry, CONTAIN_TMPDIR_ENTRY, key);
  memcpy(entry + key, scratch, strlen(scratch) + 1);
 }
 for (i = 0; plan->vec[i]; i++) {
  if (strncmp(plan->vec[i], CONTAIN_TMPDIR_ENTRY, key) != 0)
   continue;
  free(plan->vec[i]);
  if (entry) {
   plan->vec[i] = entry;
   return 0;
  }
  for (; plan->vec[i]; i++)
   plan->vec[i] = plan->vec[i + 1];
  return 0;
 }
 if (entry) {
  plan->vec[i] = entry;
  plan->vec[i + 1] = NULL;
 }
 return 0;
}

/**
 * contain_host_prepare - Decide whether the view can be held, and finish it.
 * @v: the view; @sys: what the system gives; @plan: receives the refusal row.
 * Return: CONTAIN_ADD_OK (go on), CONTAIN_ADD_REFUSED (@plan has the row) or CONTAIN_ADD_MEMORY.
 *
 * In this order: the step's floor (the judge: the helper measured that it
 * holds what a command needs here, or the start is refused), a credential
 * folder that cannot be hidden, then the scratch folder and the opened-up
 * places.  A start is refused with a row that names why; it is never run with less.
 */
static int contain_host_prepare(WpeContainView *v, const WpeContainSystem *sys, WpeContainPlan *plan)
{
 char missing[WPE_HOLDS_TEXT_MAX];
 int rc;

 if (v->refused_why) {
  contain_plan_refuse_place(plan, v);        /* a folder the gate refuses (a workspace too wide to protect): no start, and the words say why */
  return CONTAIN_ADD_REFUSED;
 }
 if (contain_floor_missing(sys, missing, sizeof missing)) {
  contain_floor_refusal(sys, missing, plan->refusal, sizeof plan->refusal);
  return CONTAIN_ADD_REFUSED;
 }
 if (contain_lane_held_masked(v, plan))
  return CONTAIN_ADD_REFUSED;
 if (contain_host_masked(v)) {
  WPE_FMT_SHOWN(plan->refusal, "%s", CONTAIN_HOST_MASKED_REFUSAL);
  return CONTAIN_ADD_REFUSED;
 }
 contain_view_scratch(v);
 rc = contain_pin_floor(v);
 if (rc == CONTAIN_PIN_MEMORY)
  return CONTAIN_ADD_MEMORY;
 if (rc == CONTAIN_PIN_CHANGED) {
  contain_plan_refuse_place(plan, v);
  return CONTAIN_ADD_REFUSED;
 }
 rc = contain_view_additive(v);
 if (rc == CONTAIN_ADD_REFUSED)
  WPE_FMT_SHOWN(plan->refusal, "%s", CONTAIN_ADDITIVE_REFUSAL);
 return rc;
}

/**
 * contain_plan_host - Have the child run under the helper alone, no namespace.
 * @plan: the plan being made; @p: the profile; @sys: what the system gives;
 * @spec: the start.
 *
 * The program the editor execs is the helper; the command is the end of its
 * vector.  A start the helper cannot hold is refused (said in the plan): the
 * floor missing here, a credential folder inside the workspace, a workspace
 * too large to open up; never run with less.
 * Return: 0, or -1 out of memory.
 */
static int contain_plan_host(WpeContainPlan *plan, const WpeContainProfile *p,
                             const WpeContainSystem *sys, const WpeChildSpec *spec)
{
 WpeContainView v;
 char **program = contain_program_vector(plan, spec);
 int rc = -1, prepared;

 if (!program)
  return -1;
 if (contain_view_make(&v, p, sys, spec, NULL) == 0) {
  prepared = contain_host_prepare(&v, sys, plan);
  if (prepared == CONTAIN_ADD_REFUSED) {
   plan->child.refusal = plan->refusal;
   plan->host_refused = 1;
  }
  if (prepared != CONTAIN_ADD_MEMORY) {
   plan->wrap = wpe_contain_host_argv(&v, program);
   plan->wrapper = strdup(sys->helper);
   rc = (plan->wrap && plan->wrapper && contain_plan_pins_keep(plan, &v) == 0) ? 0 : -1;
   plan->child.places = plan->pins.v;
   plan->child.places_n = plan->pins.n;
   contain_swap_seam(WPE_CONTAIN_SWAP_AFTER_PIN, v.profile_name, v.scratch);
   contain_plan_stderr(plan, v.streams);
  }
  if (rc == 0)
   rc = contain_plan_tmpdir(plan, v.scratch);
 }
 wpe_contain_view_free(&v);
 free(program);
 if (rc != 0)
  return -1;
 plan->child.prog = plan->wrapper;
 plan->child.argv = plan->wrap;
 plan->child.supervised = 1;
 return 0;
}

#define CONTAIN_TRACE_REFUSED "contain helper refused"

/**
 * contain_on_helper_refused - The helper itself said it would not run a command.
 * @missing: the holds it lacked.
 *
 * What the editor learned about this system (what the helper holds) was
 * wrong for this start, so it asks again at the next one, and the next start
 * is judged on what the helper measures now.  Only the helper's own message on
 * the channel arrives here: a command that exits 126 does not.
 */
static void contain_on_helper_refused(unsigned missing)
{
 char words[WPE_HOLDS_TEXT_MAX], line[WPE_HOLDS_TEXT_MAX + sizeof CONTAIN_TRACE_REFUSED];

 wpe_contain_holds_text(missing, words, sizeof words);
 if (WPE_FMT_SHOWN(line, "%s %s", CONTAIN_TRACE_REFUSED, words) == WPE_FMT_OK)
  wpe_child_trace_note(line);
 wpe_contain_system_forget();
}

#define CONTAIN_TRACE_NORUN "contain start norun errno="
#define CONTAIN_TRACE_UNSTARTED "contain start unstarted"
#define CONTAIN_TRACE_UNSTARTED_DEEP "contain start unstarted: overlay options past the mount page"
#define CONTAIN_TRACE_LOST "contain end word missing"
#define CONTAIN_TRACE_CHANGED "contain start changed place="
#define CONTAIN_PLACE_UNNAMED "a folder of the sandbox"   /* the place a replaced-folder sentence names when the child kept no list */
#define CONTAIN_SAY_UNSTARTED "[AI] this command was not run: the sandbox could not be started\n"
#define CONTAIN_TRACE_UNSTARTED_BOUND "contain start unstarted: the helper was not ready in time"
#define CONTAIN_TRACE_UNSTARTED_LOST "contain start unstarted: the way to an overlay could not be kept in view"
#define CONTAIN_SAY_HOLD_BOUND \
 "[AI] this command was not run: the sandbox did not get ready in time, so nothing was started\n"
#define CONTAIN_SAY_HOLD_LOST \
 "[AI] this command was not run: the folders on the way to its overlay changed too fast to be watched, so nothing was started\n"
#define CONTAIN_SAY_OVERLAY_DEEP \
 "[AI] this command was not run: the workspace path is too deep for the sandbox's private copy of git on this " \
 "system (mount options over 4096 bytes); move the workspace to a shorter path\n"
#define CONTAIN_TRACE_ARG_MAX 16

/**
 * contain_say_not_held - The sentence of a start the helper would not hold.
 * @missing: the holds it lacked (0: the restrictions could not be put on);
 * @buf, @n: receive the sentence.
 *
 * What the model reads when a system cannot give a command the floor of its
 * step: which wall is missing, so a refusal is not taken for the command's
 * own failure.  The words are the ones the helper says by hand
 * (we_contain_proto.h), written here from the holds on the channel.
 */
static void contain_say_not_held(unsigned missing, char *buf, size_t n)
{
 char words[WPE_HOLDS_TEXT_MAX];

 if (missing == 0) {
  wpe_fmt_shown(buf, n, "%s", WPE_CONTAIN_SAY_NO_LOCK);
  return;
 }
 wpe_contain_holds_text(missing, words, sizeof words);
 wpe_fmt_shown(buf, n, "%s%s%s", WPE_CONTAIN_SAY_NOT_HELD, words, WPE_CONTAIN_SAY_NOT_HELD_END);
}

/**
 * contain_trace_outcome - Put one line about a start's outcome in the trace.
 * @head: the line's fixed words; @arg: a number to add, or a negative number for none.
 */
static void contain_trace_outcome(const char *head, int arg)
{
 char line[sizeof CONTAIN_TRACE_NORUN + CONTAIN_TRACE_ARG_MAX];

 if (arg < 0)
  WPE_FMT_SHOWN(line, "%s", head);
 else
  WPE_FMT_SHOWN(line, "%s%d", head, arg);
 wpe_child_trace_note(line);
}

/**
 * contain_say_changed_place - The sentence that names a place which is not the one the plan pinned.
 * @entry: that place's entry of the plan ("DEV:INO:PATH", or text that is not one); @which: its number
 * in the plan's list, for the trace; @buf, @n: receive the sentence.
 *
 * What the user gets: one sentence for a replaced folder, whichever side found it (the sandbox's first
 * process, or the editor when a wrapper ended before that process spoke), naming the folder and saying
 * what to do next.
 */
static void contain_say_changed_place(const char *entry, int which, char *buf, size_t n)
{
 const char *place = wpe_pin_entry_path(entry);

 if (!place)
  place = CONTAIN_PLACE_UNNAMED;
 contain_trace_outcome(CONTAIN_TRACE_CHANGED, which);
 wpe_fmt_shown(buf, n, CONTAIN_SAY_CHANGED_FMT, place);
}

/**
 * contain_say_changed - The sentence of a start that ran nothing because a place was replaced.
 * @c: the child, with the place the helper found (or the editor did, for a wrapper that ended first);
 * @buf, @n: receive the sentence.
 *
 * What the user gets: the same one sentence as a view refused at the plan (CONTAIN_SAY_CHANGED_FMT),
 * naming the folder and saying what to do next.  Nothing about the system is forgotten: a replaced
 * folder says nothing about what this system can hold.
 */
static void contain_say_changed(const WpeChild *c, char *buf, size_t n)
{
 contain_say_changed_place(c->changed_place, c->outcome_arg, buf, n);
}

/**
 * contain_unstarted_changed - The place of an unstarted start that is no longer the one the plan pinned.
 * @c: the child, with the plan's list of places; @which: receives that place's number.
 * Return: the plan's entry of the first place whose identity now differs, or NULL when every one is
 * still the place that was planned.
 */
static const char *contain_unstarted_changed(const WpeChild *c, int *which)
{
 const char *at = c->places;
 size_t i;

 for (i = 0; at && i < c->places_n; i++) {
  if (!wpe_pin_entry_same(at)) {
   *which = (int)i;
   return at;
  }
  at += strlen(at) + 1;
 }
 return NULL;
}

/**
 * contain_on_unstarted - A wrapper ended before the helper spoke: look at the plan's places once more.
 * @c: the child, whose copy of the plan's places is let go as soon as its end is read.
 *
 * What the user gets: a folder replaced for a link is one bubblewrap refuses to bind at all ("no source
 * path"), so such a start ends with the wrapper's own status and no word from the helper.  The folder is
 * named then, exactly as the helper names one it found replaced, instead of the user reading only that
 * the sandbox could not be started while a program moves that folder about.
 */
static void contain_on_unstarted(WpeChild *c)
{
 const char *changed;
 int which = -1;

 changed = contain_unstarted_changed(c, &which);
 if (!changed)
  return;
 c->outcome_arg = which;
 wpe_child_place_keep(c, changed);
}

/**
 * wpe_contain_changed_folder - The folder a start that ended badly found replaced, when it did.
 * @c: a child whose end was reported (wpe_child_look_at_places_of_failed_end ran); @out, @n: receive the folder.
 * Return: 1 when a folder was found replaced, 0 when none was.
 *
 * What the user gets: an engine of the host's files that ended before it spoke is told as "the folder X was
 * replaced, nothing was run", whether the sandbox's first process refused or bubblewrap would not bind a link.
 */
int wpe_contain_changed_folder(const WpeChild *c, char *out, size_t n)
{
 const char *place;

 if (!c->changed_place[0])
  return 0;
 place = wpe_pin_entry_path(c->changed_place);
 if (!place)
  place = CONTAIN_PLACE_UNNAMED;
 (void)wpe_fmt_shown(out, n, "%s", place);
 return 1;
}

/**
 * contain_say_unstarted - The sentence of a start no helper answered.
 * @c: the child, with what the plan knew and the place contain_on_unstarted found; @buf, @n: receive it.
 *
 * The network or namespace wrapper failed before the helper ran, so what
 * this system gives is not what the editor learned: the next start is judged
 * on a fresh probe, as after a refusal.
 *
 * What the user gets: when the plan had to start with a private copy of git
 * whose mount options pass one page (a workspace path too deep), the sentence
 * says that and what to do, instead of only that the sandbox did not start.
 * When a planned place is not the place that was pinned, that folder is named
 * as replaced and nothing about this system is forgotten: the wrapper ended on
 * the folder, not on a wall this system lacks.
 */
static void contain_say_unstarted(const WpeChild *c, char *buf, size_t n)
{
 if (c->changed_place[0]) {
  contain_say_changed(c, buf, n);
  return;
 }
 if (c->unstarted_note == WPE_CHILD_NOTE_HOLD_BOUND || c->unstarted_note == WPE_CHILD_NOTE_HOLD_LOST) {
  int bound = c->unstarted_note == WPE_CHILD_NOTE_HOLD_BOUND;

  wpe_child_trace_note(bound ? CONTAIN_TRACE_UNSTARTED_BOUND : CONTAIN_TRACE_UNSTARTED_LOST);
  wpe_fmt_shown(buf, n, "%s", bound ? CONTAIN_SAY_HOLD_BOUND : CONTAIN_SAY_HOLD_LOST);
  return;                              /* nothing is forgotten of this system: it was not the wall */
 }
 contain_trace_outcome(CONTAIN_TRACE_UNSTARTED, -1);
 wpe_contain_system_forget();
 if (c->unstarted_note == WPE_CHILD_NOTE_OVERLAY_DEEP) {
  wpe_child_trace_note(CONTAIN_TRACE_UNSTARTED_DEEP);
  wpe_fmt_shown(buf, n, "%s", CONTAIN_SAY_OVERLAY_DEEP);
  return;
 }
 wpe_fmt_shown(buf, n, "%s", CONTAIN_SAY_UNSTARTED);
}

/**
 * wpe_contain_outcome_text - The sentence for a start that did not run the command.
 * @c: a supervised child whose end was reported; @prog: the program it was
 * to run; @buf, @n: receive the sentence.
 * Return: 1 when the command was not run and @buf holds the sentence (the
 * whole result of the start: the command wrote nothing), 0 when it ran or
 * nothing is known, and @buf is left alone.
 *
 * What the user gets: a result that says, in the editor's own words, that
 * the command was never run and why (a program that cannot be executed, a
 * floor this system does not hold, a sandbox that could not be started), and
 * never a sentence a sandbox program wrote.  A command the editor ended
 * (a deadline, Esc) is never taken for one that did not run.
 */
int wpe_contain_outcome_text(const WpeChild *c, const char *prog, char *buf, size_t n)
{
 char interp[WPE_PATH_SIZE], safe_interp[WPE_PATH_SIZE], safe_prog[WPE_PATH_SIZE];

 switch (c->outcome) {
 case WPE_CHILD_OUTCOME_NORUN:
  contain_trace_outcome(CONTAIN_TRACE_NORUN, c->outcome_arg);
  (void)wpe_shown_copy(safe_prog, sizeof safe_prog, prog);   /* the user's own name, still no control byte */
  if (c->outcome_arg == ENOENT && wpe_child_bad_interpreter(prog, interp, sizeof interp))
  {
   (void)wpe_shown_copy(safe_interp, sizeof safe_interp, interp);   /* a script's first line: not ours */
   wpe_fmt_shown(buf, n, "%s%s%sbad interpreter %s: %s\n", WPE_CONTAIN_SAY_NO_RUN, safe_prog,
                 WPE_CONTAIN_SAY_NO_RUN_END, safe_interp, strerror(c->outcome_arg));
  }
  else
   wpe_fmt_shown(buf, n, "%s%s%s%s\n", WPE_CONTAIN_SAY_NO_RUN, safe_prog, WPE_CONTAIN_SAY_NO_RUN_END,
                 strerror(c->outcome_arg));
  return 1;
 case WPE_CHILD_OUTCOME_REFUSED:
  contain_say_not_held((unsigned)c->outcome_arg, buf, n);
  return 1;
 case WPE_CHILD_OUTCOME_CHANGED:
  contain_say_changed(c, buf, n);
  return 1;
 case WPE_CHILD_OUTCOME_UNSTARTED:
  contain_say_unstarted(c, buf, n);
  return 1;
 case WPE_CHILD_OUTCOME_LOST:
  contain_trace_outcome(CONTAIN_TRACE_LOST, -1);
  return 0;
 default:
  return 0;
 }
}

#define CONTAIN_TRACE_OWN_STDERR "contain start refused: its standard error cannot be a stream of its own"

#define CONTAIN_OWN_STDERR_REFUSAL \
 "[AI] not started: the standard error of a command in the sandbox is its output or nothing, never a stream of its own."

/**
 * contain_refuse_own_stderr - Refuse a sandboxed start that asks for a standard
 * error stream of its own.
 * @plan: the plan being made.
 *
 * The descriptor 2 a sandboxed child is started with is the sandbox's own
 * stream (we_contain_proto.h).  A spec that asks for the command's stream
 * with command_stderr_pipe gets it after a mark; one that gives none of the
 * stderr fields would read the sandbox's words as its own, so it is refused.
 */
static void contain_refuse_own_stderr(WpeContainPlan *plan)
{
 wpe_child_trace_note(CONTAIN_TRACE_OWN_STDERR);
 WPE_FMT_SHOWN(plan->refusal, "%s", CONTAIN_OWN_STDERR_REFUSAL);
 plan->child.refusal = plan->refusal;
 plan->host_refused = 0;   /* the words are now this refusal's, not the host plan's */
}

/** contain_plan_refuse - The start is refused in the words @words. */
static void contain_plan_refuse(WpeContainPlan *plan, const char *words)
{
 WPE_FMT_SHOWN(plan->refusal, "%s", words);
 plan->child.refusal = plan->refusal;
}

/**
 * contain_plan_refuse_what_is_not_held - Refuse a start whose profile asks for more than this system holds.
 * @plan: the plan being made; @p: the profile; @in_sandbox: whether the child runs in a sandbox.
 *
 * What the user gets: AIContain strict starts nothing while the files and the network are not held, and the
 * hooks of a commit never run on his own files where the private copy they run in cannot be made.
 */
static void contain_plan_refuse_what_is_not_held(WpeContainPlan *plan, const WpeContainProfile *p, int in_sandbox)
{
 if (contain_strict_refuses(p)) {
  contain_plan_refuse(plan, CONTAIN_STRICT_REFUSAL);
  plan->strict_refused = 1;
 }
 if (p->git_form == WPE_CONTAIN_FORM_HOOKS && !in_sandbox && !contain_hooks_real)    /* never run with less: the copy is the form */
  contain_plan_refuse(plan, CONTAIN_HOOKS_COPY_REFUSAL);
}

/**
 * wpe_contain_plan_make - Prepare how the child of @spec is held.
 * @plan: receives it (to free with wpe_contain_plan_free); @p: the profile;
 * @spec: the start (argv, cwd).
 * Return: 0, or -1 with errno ENOMEM.
 */
int wpe_contain_plan_make(WpeContainPlan *plan, const WpeContainProfile *p,
                          const WpeChildSpec *spec)
{
 char here[WPE_PATH_SIZE];
 const char *workspace = contain_workspace_of(spec, here, sizeof here);
 WpeContainSystem sys;
 int in_sandbox, private_tmp, egress = CONTAIN_EGRESS_READY;

 memset(plan, 0, sizeof *plan);
 wpe_child_unstarted_set(contain_on_unstarted);
 contain_system_for(p, &sys);
 in_sandbox = contain_in_namespaces(p, &sys);
 private_tmp = in_sandbox && p->view != WPE_CONTAIN_VIEW_HOST;
 plan->vec = contain_env_build(p, environ, workspace, private_tmp);
 if (p->with_git && p->view != WPE_CONTAIN_VIEW_GIT)
  contain_identity_forget();     /* handed for this start: the vector holds it now */
 if (!plan->vec) {
  errno = ENOMEM;
  return -1;
 }
 plan->prog = contain_resolve_program(p, spec, plan->vec, workspace);
 if (!plan->prog) {
  wpe_contain_env_free(plan->vec);
  errno = ENOMEM;
  return -1;
 }
 plan->child.name = p->name;
 plan->child.prog = plan->prog;
 plan->child.envp = plan->vec;
 contain_plan_limits(plan, p);
 if (in_sandbox && contain_net_in_force(p, &sys) == WPE_CONTAIN_NET_ENDPOINT)
  egress = contain_plan_endpoint(plan, p);
 if (egress == CONTAIN_EGRESS_MEMORY) {
  wpe_contain_plan_free(plan);
  errno = ENOMEM;
  return -1;
 }
 if (in_sandbox && egress != CONTAIN_EGRESS_REFUSED && plan->prog[0] && contain_plan_wrap(plan, p, &sys, spec) != 0) {
  wpe_contain_plan_free(plan);
  errno = ENOMEM;
  return -1;
 }
 if (!in_sandbox && contain_in_landlock(p, &sys) && plan->prog[0]) {
  wpe_child_refused_set(contain_on_helper_refused);
  if (contain_plan_host(plan, p, &sys, spec) != 0) {
   wpe_contain_plan_free(plan);
   errno = ENOMEM;
   return -1;
  }
 }
 if (contain_workspace_too_long(workspace)) {
  wpe_path_say_too_long(plan->refusal, sizeof plan->refusal, "workspace");
  plan->child.refusal = plan->refusal;
  plan->host_refused = 0;   /* a path problem, not the sandbox's: it keeps its own words and kind */
 } else if (contain_program_refused(p, spec, plan, workspace))
  plan->child.refusal = plan->refusal;
 if (plan->wrap && !plan->child.words_apart && !plan->child.errors_marked)
  contain_refuse_own_stderr(plan);
 contain_plan_refuse_what_is_not_held(plan, p, in_sandbox);
 return 0;
}

/** A folder, and whether a mount point lies below it. */
typedef struct { const char *top; int found; } ContainMountBelow;

/** contain_note_mount_below - wpe_seen_mounts: is @point below the folder asked about? */
static void contain_note_mount_below(const char *point, void *data)
{
 ContainMountBelow *b = data;

 if (strcmp(point, b->top) != 0 && contain_inside(point, b->top))
  b->found = 1;
}

/**
 * contain_mount_below - Is a folder mounted somewhere below @top (its real path)?
 *
 * The kernel lays no layer over a folder that has a mount below it once the sandbox has a user namespace of its
 * own (EINVAL): the mount could be used to uncover what it hides.  The table alone is read, so a dead mount is
 * not waited for.
 */
static int contain_mount_below(const char *top)
{
 ContainMountBelow b;

 b.top = top;
 b.found = 0;
 wpe_seen_mounts(contain_note_mount_below, &b);
 return b.found;
}

/** wpe_contain_hooks_copy_held - See we_contain.h. */
int wpe_contain_hooks_copy_held(const char *workspace)
{
 WpeContainSystem sys;

 contain_system_for(&wpe_contain_git_hooks, &sys);
 return contain_in_namespaces(&wpe_contain_git_hooks, &sys) && !contain_mount_below(workspace);
}

/** wpe_contain_plan_free - Free what wpe_contain_plan_make made. */
void wpe_contain_plan_free(WpeContainPlan *plan)
{
 wpe_hold_close(plan->hold);              /* a plan whose start never looked at it */
 wpe_contain_env_free(plan->vec);
 wpe_contain_env_free(plan->wrap);
 free(plan->wrapper);
 free(plan->prog);
 wpe_contain_list_free(&plan->pins);
 memset(plan, 0, sizeof *plan);
}

/* ---- the watch after a command, and the one writable view at a time ------------ */

/* The names of the held-aside folder, below the state folder the sandbox never shows. */
#define CONTAIN_HELD_SUB   "ai-held"
#define CONTAIN_WATCH_SUB  "ai-watch"          /* the journals of the runs, below the state folder */
#define CONTAIN_JOURNAL_PREFIX "j-"            /* a journal's name: j-<pid>-<n>; its temporary name adds ".tmp" */
#define CONTAIN_READ_WHAT_WATCH "journal folder"
#define CONTAIN_RUNS_MAX   16

/** The line that says why a command was not started: its journal could not be written. */
#define CONTAIN_JOURNAL_REFUSAL \
 "[AI] not started: the record the editor keeps in case it ends while the command runs could not be written."

/* One command whose end the watch waits for. */
typedef struct ContainRun {
 WpeChildEndedFn ended;     /* the caller's own report of the end, or NULL */
 void *data;
 WpeGitWatch *watch;        /* what was there when it started, or NULL */
 char journal[WPE_PATH_SIZE]; /* the file the start's record is in, "" when none */
 char workspace[WPE_PATH_SIZE]; /* the folder the command started in, for the notes about its check */
 int finishing;             /* the watch is looking at this run now: a start inside it must not finish it again */
 int clean_end;             /* the owner reported the shell ended with 0: nothing was cut short */
 pid_t pgid;                /* the shell: its group, to know it is gone */
 int leased;                /* this run holds the one writable view */
 int armed;                 /* started: the group id is known */
 int detached;              /* let go: nobody is called back, the watch is the run's own to finish */
 int64_t let_go_ms;         /* when it was let go (wpe_clock_ms), for the span a start waits for it */
 int timer;                 /* the loop's timer that looks again at a let-go run whose session is not gone yet */
 struct ContainEngine *engine;   /* what an engine was given: its folder as it was, its copy of the notes */
 int own_end;               /* the user's hosted command: its owner ends it, with the time to save, not the editor's end */
 int hosted;                /* a session of a hosted engine or own command: what it leaves is told as soon as seen */
} ContainRun;

#define CONTAIN_EXIT_WAIT_MS   3000    /* the editor is leaving: how long a command's end is waited for */
#define CONTAIN_RELOOK_MS      100     /* a shell has gone and some of its group has not: look again */

static ContainRun *contain_runs[CONTAIN_RUNS_MAX];
static char *contain_notes;                  /* what the watch said, until the editor takes it */
static int contain_atexit_set;
static int contain_ending;                   /* the editor is leaving: nothing is painted any more */
static int contain_leaving;                  /* set by the editor as its quit begins: lines are kept, not handed out */
static void contain_tell_soon(void);
static void contain_told_keep(void);
static void contain_told_take(void);
static void contain_peek_start(void);

/** contain_notes_add - Keep one line of what the watch said. */
static void contain_notes_add(const char *line, void *data)
{
 size_t old = contain_notes ? strlen(contain_notes) : 0, add = strlen(line) + 1;
 char *bigger = realloc(contain_notes, old + add + 1);

 (void)data;
 if (!bigger)
  return;
 contain_notes = bigger;
 memcpy(contain_notes + old, line, add - 1);
 contain_notes[old + add - 1] = '\n';
 contain_notes[old + add] = '\0';
}

/**
 * wpe_contain_notes_take - What the watch set aside since the last call.
 * Return: a malloc'd text of lines, or NULL when there is nothing to say (and while the editor leaves,
 * when nothing said would be read: the lines are kept for the next editor).
 */
char *wpe_contain_notes_take(void)
{
 char *text = contain_notes;

 if (contain_leaving)
  return NULL;
 contain_notes = NULL;
 return text;
}

/* ---- telling: what a hosted session left is said as soon as it is seen, or by the next editor ------- */

#define CONTAIN_PEEK_MS     300            /* how often a hosted session's repositories are looked at */
#define CONTAIN_TOLD_NAME   "told"         /* below the state folder: lines for the next editor */

static WpeContainToldFn contain_told_fn;
static int contain_peek_timer = WPE_TIMER_NONE;

/** wpe_contain_told_set - See we_contain.h. */
void wpe_contain_told_set(WpeContainToldFn fn)
{
 contain_told_fn = fn;
}

/** wpe_contain_leaving - See we_contain.h. */
void wpe_contain_leaving(void)
{
 contain_leaving = 1;
}

/** contain_on_tell - The loop's turn after lines were made for a hosted session: the editor shows them. */
static void contain_on_tell(void *data)
{
 (void)data;
 if (contain_told_fn && contain_notes && !contain_leaving)
  contain_told_fn();
}

/** contain_tell_soon - Have the lines shown from the loop, outside whatever made them. */
static void contain_tell_soon(void)
{
 if (contain_told_fn && contain_notes && !contain_leaving)
  (void)wpe_timer_add(0, 0, contain_on_tell, NULL);
}

void wpe_contain_note(const char *line)
{
 contain_notes_add(line, NULL);
 contain_tell_soon();
}

/** contain_told_path - The file that keeps lines for the next editor.  0, or -1 with no state folder. */
static int contain_told_path(char *out, size_t n)
{
 return contain_state[0] && wpe_path_join(out, n, contain_state, CONTAIN_TOLD_NAME) == 0 ? 0 : -1;
}

/** contain_told_read - The lines kept for this editor, or NULL. */
static char *contain_told_read(const char *path, size_t *len)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("the lines of the last session");
 WpeReadOutcome outcome;

 *len = 0;
 return wpe_read_text(path, &ask, len, &outcome);
}

/** contain_told_keep - The editor leaves: keep the lines nobody read, after those already kept. */
static void contain_told_keep(void)
{
 char path[WPE_PATH_SIZE], *old, *all;
 size_t had, add;

 if (!contain_notes || contain_told_path(path, sizeof path) != 0)
  return;
 old = contain_told_read(path, &had);
 add = strlen(contain_notes);
 all = malloc(had + add + 1);
 if (all) {
  if (old)
   memcpy(all, old, had);
  memcpy(all + had, contain_notes, add + 1);
  if (wpe_journal_write_whole(path, all, had + add) == 0) {
   free(contain_notes);
   contain_notes = NULL;
  }
 }
 free(all);
 free(old);
}

/** contain_told_take - Say what an editor that left could not say. */
static void contain_told_take(void)
{
 char path[WPE_PATH_SIZE], *text, *line, *save = NULL;
 size_t len;

 if (contain_told_path(path, sizeof path) != 0 || !(text = contain_told_read(path, &len)))
  return;
 for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
  contain_notes_add(line, NULL);
 (void)unlink(path);
 free(text);
}

/**
 * contain_on_peek - While a hosted session goes on: a commondir that appeared in a repository is set aside
 * and said at once, since the user's next git would follow it.
 */
static void contain_on_peek(void *data)
{
 size_t i;
 int going = 0;

 (void)data;
 for (i = 0; i < CONTAIN_RUNS_MAX; i++) {
  ContainRun *run = contain_runs[i];

  if (!run || !run->hosted || !run->watch || run->finishing)
   continue;
  going = 1;
  if (wpe_gitwatch_peek(run->watch, contain_notes_add, NULL) > 0)
   contain_tell_soon();
 }
 if (!going) {
  wpe_timer_del(contain_peek_timer);
  contain_peek_timer = WPE_TIMER_NONE;
 }
}

/** contain_peek_start - Begin the looks of contain_on_peek, when they are not going. */
static void contain_peek_start(void)
{
 if (contain_peek_timer != WPE_TIMER_NONE)
  return;
 contain_peek_timer = wpe_timer_add(CONTAIN_PEEK_MS, 1, contain_on_peek, NULL);
 if (contain_peek_timer < 0)
  contain_peek_timer = WPE_TIMER_NONE;     /* no timer: the look at the end still says it */
}

/**
 * contain_run_unwatch - Stop looking again for a let-go run: its timer.
 * @run: the run.
 */
static void contain_run_unwatch(ContainRun *run)
{
 if (run->timer != WPE_TIMER_NONE) {
  wpe_timer_del(run->timer);
  run->timer = WPE_TIMER_NONE;
 }
}

/**
 * contain_run_group_gone - Is nothing of the run's session left that still runs?
 * @run: the run.  The child owner answers, and reaps first, so a shell that
 * has just exited does not count as still there.
 */
static int contain_run_group_gone(ContainRun *run)
{
 return wpe_child_group_gone((int)run->pgid);
}

static void contain_run_finish(ContainRun *run);
static void contain_run_settle(ContainRun *run);
static void contain_on_ended(WpeChild *c, int status, int how, void *data);
static void contain_lease_wake(void);

/**
 * contain_run_report_owed - Will the child owner still report this run's end to it?
 * @run: the run.
 * Return: 1 while the report is on its way, 0 for a run nobody is called back for (let go, or whose
 * end the caller took).
 *
 * What the user gets: the look at what a command left runs once, from the report, and the run's record
 * is not freed under a report that has not been delivered yet.
 */
static int contain_run_report_owed(ContainRun *run)
{
 return wpe_child_report_owed((int)run->pgid, contain_on_ended, run);
}

/** contain_on_relook - The timer after a shell's exit found part of its group still there: look again. */
static void contain_on_relook(void *data)
{
 ContainRun *run = data;

 run->timer = WPE_TIMER_NONE;
 contain_run_settle(run);
}

/** contain_run_look_later - Look at @run again from the editor's loop, a little later. */
static void contain_run_look_later(ContainRun *run)
{
 if (run->timer == WPE_TIMER_NONE)
  run->timer = wpe_timer_add(CONTAIN_RELOOK_MS, 0, contain_on_relook, run);
}

/**
 * contain_run_settle - A let-go run's shell has exited: look at what it left, or wait for the rest of its group.
 * @run: the run.  Everything it started in its sandbox is gone when the group is,
 * so the check after it sees a command that has stopped changing things.
 */
static void contain_run_settle(ContainRun *run)
{
 if (contain_run_group_gone(run) && !contain_run_report_owed(run)) {
  contain_run_finish(run);          /* a report still owed to the caller is the owner's to deliver: look again after it */
  return;
 }
 contain_run_look_later(run);
}

/** contain_run_mark_let_go - Record that the run of @pid was let go.  Return: the run, or NULL for none. */
static ContainRun *contain_run_mark_let_go(pid_t pid)
{
 size_t i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++) {
  ContainRun *run = contain_runs[i];

  if (!run || !run->armed || run->pgid != pid)
   continue;
  run->detached = 1;
  run->let_go_ms = wpe_clock_ms();
  return run;
 }
 return NULL;
}

/**
 * wpe_contain_run_let_go - A command was let go: its end is the watch's to look at, at once.
 * @pid: the command's shell (the process the caller started).
 *
 * The owner of the child ends a let-go command on its own ladder and calls
 * nobody back, so without this the look at what it left waited for the next
 * start, review or exit of the editor.  Now it runs as soon as the shell and
 * its whole group have exited, from the editor's loop.
 */
void wpe_contain_run_let_go(pid_t pid)
{
 ContainRun *run = contain_run_mark_let_go(pid);

 if (run)
  contain_run_settle(run);       /* the session is gone already: look now; else look again on the loop's timer */
}

/**
 * wpe_contain_engine_let_go - An engine's child was let go: its run ends from the editor's loop.
 * @pid: the engine's process (the one the caller started).
 *
 * What the user gets: the editor's copy of the engine's notes goes when the engine does, and what
 * changed in its folder is told, without the caller waiting for anything.
 */
void wpe_contain_engine_let_go(pid_t pid)
{
 ContainRun *run = contain_run_mark_let_go(pid);

 if (run)
  contain_run_look_later(run);
}

/* ---- the lease token: only the watch holds it ------------------------------------- */

/* While the watch looks at what a command left (the end of a run, a journal
   replayed), its own git runs start without the lease and without the flush
   that looks at ended runs: the run being looked at still holds the lease,
   and a flush from inside the look would run the look a second time.  Nothing
   else sets this. */
static int contain_lease_token;
static WpeContainWatchHook contain_watch_hook;     /* a test's way into the look */
static void *contain_watch_hook_data;

/** contain_token_take - The watch begins its look: its own git runs are covered by the lease it looks for. */
static void contain_token_take(void)
{
 contain_lease_token++;
}

/** contain_token_drop - The watch's look is over. */
static void contain_token_drop(void)
{
 if (contain_lease_token > 0)
  contain_lease_token--;
}

/**
 * contain_token_covers - Is a start of this profile the watch's own git run?
 * @p: the profile.  Only the editor's views (git, hook) are covered, and only while the watch looks: a command of
 * the assistant (the tool view) never is.
 */
static int contain_token_covers(const WpeContainProfile *p)
{
 return contain_lease_token > 0 && p && p->view != WPE_CONTAIN_VIEW_TOOL && p->view != WPE_CONTAIN_VIEW_NONE &&
        p->git_form != WPE_CONTAIN_FORM_COMMIT;        /* the commit form is never covered: it is watched */
}

/* ---- the look: the check of what a command left, and who waits for it ------------------------------ */

/** The line that says a start was refused because another command's check or end holds the workspace. */
#define CONTAIN_BUSY_NOTE "[AI] not started: another command of the assistant is still ending in this workspace."
/** The lines that say a check did not finish and is kept for the editor's next start. */
#define CONTAIN_KEPT_AFTER_FMT "[AI] the check of what the command left in %s did not finish; it runs when the editor next starts."
#define CONTAIN_KEPT_REPLAY_NOTE "[AI] the check of what an earlier session left did not finish; it runs when the editor next starts."

static const WpeContainLookWaiter *contain_look_waiter;     /* who waits for a look, or NULL (the layer's own tests) */

/** wpe_contain_look_waiter_set - See we_contain.h. */
void wpe_contain_look_waiter_set(const WpeContainLookWaiter *w)
{
 contain_look_waiter = w;
}

/** contain_look_after_kind - Which look follows a command now: while the editor leaves nothing is painted, so it is the silent one. */
static int contain_look_after_kind(void)
{
 return contain_ending ? WPE_CONTAIN_LOOK_LEAVING : WPE_CONTAIN_LOOK_AFTER;
}

/** contain_look_begin - A look begins: the waiter opens its family.  With no waiter nothing happens. */
static void contain_look_begin(int when)
{
 if (contain_look_waiter && contain_look_waiter->look_begin)
  contain_look_waiter->look_begin(when);
}

/** contain_look_end - The innermost look is over.  Return: WPE_CONTAIN_LOOK_WHOLE, _STOPPED or _LATE (WHOLE with no waiter). */
static int contain_look_end(void)
{
 if (!contain_look_waiter || !contain_look_waiter->look_end)
  return WPE_CONTAIN_LOOK_WHOLE;
 return contain_look_waiter->look_end();
}

/** contain_look_state - How the innermost look stands now, WPE_CONTAIN_LOOK_NONE when none is open (always so with no waiter). */
static int contain_look_state(void)
{
 if (!contain_look_waiter || !contain_look_waiter->look_state)
  return WPE_CONTAIN_LOOK_NONE;
 return contain_look_waiter->look_state();
}

/** contain_look_whole - Has nobody stopped the look that is open, and no question of it run out of time?  Yes with no waiter. */
static int contain_look_whole(void)
{
 if (!contain_look_waiter)
  return 1;
 return contain_look_state() == WPE_CONTAIN_LOOK_WHOLE;
}

/**
 * contain_look_holds_start - Is a look open that the start being made now is no question of?
 *
 * What the user gets: while the editor checks what a command left, nothing else of the assistant starts
 * in the workspace, so the check sees what the command left and nothing a second command did; the refused
 * start says so.  With no waiter nothing is held.
 */
static int contain_look_holds_start(void)
{
 if (!contain_look_waiter || !contain_look_waiter->look_own)
  return 0;
 return contain_look_state() != WPE_CONTAIN_LOOK_NONE && !contain_look_waiter->look_own();
}

/** wpe_contain_watch_hook_set - See we_contain.h. */
void wpe_contain_watch_hook_set(WpeContainWatchHook fn, void *data)
{
 contain_watch_hook = fn;
 contain_watch_hook_data = data;
}

/* ---- the journal: the one place a run's record is made and taken away ---------------- */

static int contain_journal_seq;                /* makes each run's journal name its own */

/** contain_journal_name_used - Does a record lie at @path, or the folder of one beside it (wpe_journal_side)? */
static int contain_journal_name_used(const char *path)
{
 char beside[WPE_PATH_SIZE];
 struct stat st;

 return lstat(path, &st) == 0 || (wpe_journal_side(path, beside, sizeof beside) == 0 && lstat(beside, &st) == 0);
}

/**
 * wpe_contain_journal_path - The name of a record of the editor that is starting something.
 * @prefix: the kind's name for a file ("j-" for a run, "room-" for a room, "apply-" for an apply of
 * the hooks' changes);
 * @out, @n: receive it, below the state folder's watch folder (made when
 * missing, private to the user).
 * Return: 0, or -1 when there is no state folder or the name does not fit.
 *
 * The one name maker of the records the next editor replays, so no record is named in two places.  A name that an
 * editor with the same number left in use is passed over: its check is still owed, and what its keeper said of an
 * end is not taken for this run's.
 */
int wpe_contain_journal_path(const char *prefix, char *out, size_t n)
{
 char dir[WPE_PATH_SIZE], name[64], ns[WPE_PROCID_BOOT_MAX], tag[WPE_PROCID_BOOT_MAX];

 if (!contain_state[0] || wpe_path_join(dir, sizeof dir, contain_state, CONTAIN_WATCH_SUB) != 0)
  return -1;
 if (wpe_write_record_folder(dir) != 0)
  return -1;
 wpe_procid_namespace(ns, sizeof ns);
 wpe_procid_pidns_tag(ns, tag, sizeof tag);
 /* two editors of two pid namespaces that share this folder can have one pid: the namespace is in the name */
 do
  if (wpe_journal_name_put(prefix, (long)getpid(), tag, (unsigned)++contain_journal_seq, name, sizeof name) != 0 ||
      wpe_path_join(out, n, dir, name) != 0)
   return -1;
 while (contain_journal_name_used(out));
 return 0;
}

/**
 * contain_journal_write - Record, before a command starts, what the check after it needs.
 * @run: the run, its watch taken.
 *
 * What the user gets: if the editor is killed while the command runs, the
 * next editor to start finds this record and does the check the dead one
 * could not.  Return: 0 when the record is on the disk, -1 when it is not (the
 * command is then not started: a plant it left could never be looked at).
 */
static int contain_journal_write(ContainRun *run)
{
 if (!run->watch)
  return 0;
 if (wpe_contain_journal_path(CONTAIN_JOURNAL_PREFIX, run->journal, sizeof run->journal) != 0) {
  run->journal[0] = '\0';
  return -1;
 }
 if (wpe_gitwatch_journal_save(run->watch, run->journal) < 0) {
  run->journal[0] = '\0';
  return -1;
 }
 return 0;
}

/**
 * contain_end_note_begin - Give the keeper of an engine's command a file beside the run's record to say its end in.
 * @run: the run, its command started.
 *
 * What the user gets: a chat keeps no open run, and after a kill the next editor knows all the same when its engine
 * was over, so a link he made in git's folders later stays.  The file goes with the record (wpe_journal_remove).
 * Without it that link is set aside and named.
 */
static void contain_end_note_begin(const ContainRun *run)
{
 char dir[WPE_PATH_SIZE], path[WPE_PATH_SIZE], boot[WPE_JOURNAL_BOOT_MAX], *head;
 int fd = -1;

 if (!run->hosted || !run->journal[0])
  return;
 wpe_journal_boot(boot, sizeof boot);
 if (wpe_journal_side_make(run->journal, dir, sizeof dir) == 0 &&
     wpe_path_join(path, sizeof path, dir, WPE_GONE_LEAF) == 0) {
  head = wpe_gone_head(strrchr(dir, '/') + 1, boot);
  if (head && wpe_journal_write_whole(path, head, strlen(head)) == 0)
   fd = wpe_write_record_open(path);
  free(head);
 }
 if (fd < 0)
  wpe_child_trace_note("agent watch: the keeper has no file beside the record");
 wpe_child_keeper_own_note(run->pgid, fd);
}

/** contain_run_started - The command of @run is there, its group led by @pid: its end is waited for from here on. */
static void contain_run_started(ContainRun *run, int pid)
{
 run->pgid = pid;
 run->armed = 1;
 contain_end_note_begin(run);
}

/* ---- the rooms: one private folder per start of the editor's git ------------------------- */

#define CONTAIN_ROOMS_SUB      "rooms"             /* below the run folder */
#define CONTAIN_ROOM_PREFIX    "r."
#define CONTAIN_ROOM_TEMPLATE  CONTAIN_ROOM_PREFIX "XXXXXX"
#define CONTAIN_ROOM_JOURNAL_PREFIX "room-"
#define CONTAIN_ROOM_KIND      "room"
#define CONTAIN_ROOM_VERSION   "1"
#define CONTAIN_ROOMS_MAX      32                  /* rooms of this editor alive at once (a start, a store, a held one) */
#define CONTAIN_ROOM_DIR_MODE  0700
#define CONTAIN_ROOM_BAD_LEAF  "a room's file is one name, not a path"
#define CONTAIN_ROOM_LOST_FMT  "[AI] a private copy of your hooks' run could not be removed: %s"
#define CONTAIN_ROOM_GONE_NOTE "[AI] a private copy of the hooks' run, left by an editor that ended, was removed."
#define CONTAIN_LAYER_LOST_FMT  "[AI] the downloads kept for the assistant's commands could not be removed: %s"
#define CONTAIN_LAYER_GONE_NOTE "[AI] downloads kept for the commands of an editor that ended were removed."
#define CONTAIN_LAYER_FOLDER    "/dev/shm"       /* a file system in memory every command's own /dev hides */
#define CONTAIN_LAYER_FREE_MIN  (2ULL << 30)     /* with less free there, a command keeps nothing */
#define CONTAIN_LAYER_HOME_FMT  "%s/xwpe-layers-%ld"   /* holds the session folders of every editor of one user */
#define CONTAIN_LAYER_SHARE     4                /* the downloads may take a quarter of the file system in memory */
#define CONTAIN_LAYER_MOST      (4ULL << 30)     /* ... and never more than this */
#define CONTAIN_LAYER_ENTRIES   150000L          /* ... nor more entries than a drop can remove */
#define CONTAIN_LAYER_TINY      (1ULL << 20)     /* the bound a test asks for */
#define CONTAIN_LAYER_WALK_FDS  16
#define CONTAIN_LAYER_UPPER_HEAD 'u'             /* the room's `u<i>`: what commands wrote over the i-th cache */
#define CONTAIN_LAYER_WORK_HEAD  'w'             /* ... and `w<i>`, the kernel's own folder for it */
#define CONTAIN_LAYER_LOCK_NAME "lock"           /* the room's file whose lock a sandbox with the layer holds */
#define CONTAIN_LAYER_LOCK_MODE 0600
#define CONTAIN_LAYER_DROPPED_HEAD "[AI] what the assistant's commands had downloaded was dropped: "

enum { CONTAIN_LAYER_NOTE_NONE, CONTAIN_LAYER_NOTE_RIGHTS, CONTAIN_LAYER_NOTE_PAST,
       CONTAIN_LAYER_NOTE_MASKS, CONTAIN_LAYER_NOTE_UNSTARTED };
#define CONTAIN_TRACE_LAYER     "contain session cache layer"
#define CONTAIN_TRACE_TRY       "contain session cache try"
#define CONTAIN_TRACE_NO_LAYER  "contain session cache layer not used:"
#define CONTAIN_TRACE_AGAIN     "contain session cache start again without"
#define CONTAIN_RECORD_ROOM_TAG "room"

#define CONTAIN_ROOM_REMOVED   WPE_TREE_DROPPED    /* contain_room_remove_path: the folder is gone */
#define CONTAIN_ROOM_NOT_THERE WPE_TREE_NOT_THERE  /* nothing at the name is the folder that was made: nothing was touched */
#define CONTAIN_TRACE_DEFERRED "contain room drop deferred"
#define CONTAIN_TRACE_DROPPED  "contain room dropped"
#define CONTAIN_TRACE_SWEEP    "contain room left to the sweep"
#define CONTAIN_TRACE_LINE_MAX (WPE_PATH_SIZE + 64)

static long contain_drop_bound = WPE_ROOM_DROP_MAX;   /* the most entries a drop removes; a test lowers it */

/** wpe_contain_drop_bound_set - See we_contain.h. */
void wpe_contain_drop_bound_set(long entries)
{
 contain_drop_bound = entries > 0 ? entries : WPE_ROOM_DROP_MAX;
}

/**
 * What the editor remembers of a room it made: where, which folder, where its record is, and the
 * start that was given it.  While that start has not been seen over (@run) the room is busy: it is
 * never removed and never sealed, whoever asks, and a drop asked for meanwhile is done when the
 * start's run ends (@drop_due).
 */
typedef struct {
 char path[WPE_PATH_SIZE], journal[WPE_PATH_SIZE];
 dev_t dev;
 ino_t ino;
 int live;
 ContainRun *run;
 int drop_due;
 int layer;                      /* the session's layer over the build tools' caches: its words differ */
} ContainRoomRec;

static ContainRoomRec contain_rooms[CONTAIN_ROOMS_MAX];

/**
 * contain_rooms_real - The real path of the folder that holds the rooms of this run.
 * @out, @n: receive it.
 * Return: 0, or -1 when this run has no folder of its own for rooms (yet).
 */
static int contain_rooms_real(char *out, size_t n)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 char real[WPE_PATH_SIZE];

 if (wpe_own_dir(WPE_OWN_RUN, CONTAIN_ROOMS_SUB, WPE_OWN_LOOK, &d, &o) != 0 || !realpath(d.path, real))
  return -1;
 return wpe_path_copy(out, n, real);
}

/** contain_leaf_ok - Is @leaf one name (or "" for the folder itself)? */
static int contain_leaf_ok(const char *leaf)
{
 return leaf && !strchr(leaf, '/') && strcmp(leaf, ".") != 0 && strcmp(leaf, "..") != 0;
}

/** contain_room_part - The path of `<room>/<part>/<leaf>`, or -1 when the room is not made or the leaf is not a name. */
static int contain_room_part(const WpeContainRoom *r, const char *part, const char *leaf, char *buf, size_t n)
{
 char folder[WPE_PATH_SIZE];

 if (!r->path[0] || !contain_leaf_ok(leaf) || wpe_path_join(folder, sizeof folder, r->path, part) != 0)
  return -1;
 if (leaf[0] == '\0')
  return wpe_path_copy(buf, n, folder);
 return wpe_path_join(buf, n, folder, leaf);
}

/** wpe_contain_room_in - See we_contain.h. */
int wpe_contain_room_in(const WpeContainRoom *r, const char *leaf, char *buf, size_t n)
{
 return contain_room_part(r, CONTAIN_ROOM_IN, leaf, buf, n);
}

/** wpe_contain_room_out - See we_contain.h. */
int wpe_contain_room_out(const WpeContainRoom *r, const char *leaf, char *buf, size_t n)
{
 return contain_room_part(r, CONTAIN_ROOM_OUT, leaf, buf, n);
}

/** contain_room_rec_find - The remembered record of the room at @path, or NULL. */
static ContainRoomRec *contain_room_rec_find(const char *path)
{
 size_t i;

 for (i = 0; i < CONTAIN_ROOMS_MAX; i++)
  if (contain_rooms[i].live && strcmp(contain_rooms[i].path, path) == 0)
   return &contain_rooms[i];
 return NULL;
}

/**
 * contain_room_record_text - The text of a room's record.
 * @rec: the room; @kind: its kind; @text, @n: receive it.
 * Return: 0, or -1 when it does not fit.
 *
 * The first two lines are the journal's head and owner (we_journal.h); the room line names
 * the folder by path, device and inode, so a replay drops that folder and nothing else.
 */
static int contain_room_record_text(const ContainRoomRec *rec, WpeRoomKind kind, char *text, size_t n)
{
 char owner[WPE_JOURNAL_OWNER_MAX], word[WPE_PATH_SIZE * 3];

 wpe_journal_owner_put(owner, sizeof owner);
 if (wpe_journal_word_put(word, sizeof word, rec->path, strlen(rec->path)) == 0)
  return -1;
 return wpe_fmt_whole(text, n, WPE_JOURNAL_MAGIC " " CONTAIN_ROOM_KIND " " CONTAIN_ROOM_VERSION "\n%s\n"
                      CONTAIN_RECORD_ROOM_TAG " %s %llu %llu %d\nEND 3\n", owner, word,
                      (unsigned long long)rec->dev, (unsigned long long)rec->ino, (int)kind) == WPE_FMT_OK ? 0 : -1;
}

/**
 * contain_room_record_write - Put the record of a room on the disk before the room is used.
 * @rec: the room; @kind: its kind.
 * Return: 0 (also when this run has no state folder: nothing can then be replayed), or -1 when it could not be written.
 *
 * What the user gets: every git of the assistant has a room, and none of them waits for the disk while a build or a
 * copy is writing to it.  The record is whole when the editor is killed; the power may take it, and then the room goes
 * with the run folder it lies in, whose own record is written the same way (we_rundir.c).
 */
static int contain_room_record_write(ContainRoomRec *rec, WpeRoomKind kind)
{
 char text[WPE_PATH_SIZE * 4];

 rec->journal[0] = '\0';
 if (!contain_state[0])
  return 0;
 if (contain_room_record_text(rec, kind, text, sizeof text) != 0 ||
     wpe_contain_journal_path(CONTAIN_ROOM_JOURNAL_PREFIX, rec->journal, sizeof rec->journal) != 0) {
  rec->journal[0] = '\0';
  return -1;
 }
 if (wpe_journal_write_unflushed(rec->journal, text, strlen(text)) != 0) {
  rec->journal[0] = '\0';
  return -1;
 }
 return 0;
}

/** contain_room_folders_make - Make `in/`, `out/` and `layers/` of a new room. */
static int contain_room_folders_make(const char *room)
{
 static const char *const parts[] = { CONTAIN_ROOM_IN, CONTAIN_ROOM_OUT, CONTAIN_ROOM_LAYERS, NULL };
 char path[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; parts[i]; i++)
  if (wpe_path_join(path, sizeof path, room, parts[i]) != 0 || mkdir(path, CONTAIN_ROOM_DIR_MODE) != 0)
   return -1;
 return 0;
}

/** contain_room_made_at - Make the folder `@folder/r.XXXXXX` (0700); its real path goes to @out. */
static int contain_room_made_at(const char *folder, char *out, size_t n)
{
 char tpl[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (wpe_path_join(tpl, sizeof tpl, folder, CONTAIN_ROOM_TEMPLATE) != 0 || !mkdtemp(tpl) || !realpath(tpl, real))
  return -1;
 return wpe_path_copy(out, n, real);
}

/** contain_room_made_in_run - Make a room below the folder of this run; its real path goes to @out. */
static int contain_room_made_in_run(char *out, size_t n)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 if (wpe_own_dir(WPE_OWN_RUN, CONTAIN_ROOMS_SUB, WPE_OWN_MAKE, &d, &o) != 0)
  return -1;
 return contain_room_made_at(d.path, out, n);
}

/** contain_room_rec_new - A free place in the table, filled with the folder's identity; NULL when there is none. */
static ContainRoomRec *contain_room_rec_new(const char *path)
{
 struct stat st;
 size_t i;

 if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode))
  return NULL;
 for (i = 0; i < CONTAIN_ROOMS_MAX; i++)
  if (!contain_rooms[i].live) {
   memset(&contain_rooms[i], 0, sizeof contain_rooms[i]);
   if (wpe_path_copy(contain_rooms[i].path, sizeof contain_rooms[i].path, path) != 0)
    return NULL;
   contain_rooms[i].dev = st.st_dev;
   contain_rooms[i].ino = st.st_ino;
   contain_rooms[i].live = 1;
   return &contain_rooms[i];
  }
 return NULL;
}

/**
 * contain_room_remove_path - Remove a room's folder from its path, if it is still the folder that was made.
 * @path: the room; @dev, @ino: its identity as it was made; @lost: receives the path that stopped the walk;
 * @removed: receives how many entries of the drop's bound were used (NULL when the caller does not ask).
 * Return: CONTAIN_ROOM_REMOVED when it is gone, CONTAIN_ROOM_NOT_THERE when the name leads to nothing, a link
 * or a folder that is not the one that was made (nothing is touched), -1 when something stayed.
 *
 * What the user gets: a room is removed only when the name still leads to the folder the editor
 * made: a link put there, a folder of another owner or another folder at that name is left alone.
 */
static int contain_room_remove_path(const char *path, dev_t dev, ino_t ino, char *lost, size_t lostn, long *removed)
{
 return wpe_tree_drop(path, dev, ino, CONTAIN_ROOM_DIR_MODE, contain_drop_bound, lost, lostn, removed);
}

static void contain_room_trace(const char *word, const char *path);

/**
 * contain_room_sweep - Have the rest of a room removed by a process of its own, after a drop used its whole bound.
 * @path, @dev, @ino: the room; @removed: the entries that drop removed.
 * Return: 1 when that process is at work, 0 when the drop stopped for another reason or none can be started.
 *
 * What the user gets: downloads of any number of files leave memory, and neither a command nor Quit waits
 * for them.  The room's record stays, so a later editor takes the room up if the process is ended.
 */
static int contain_room_sweep(const char *path, dev_t dev, ino_t ino, long removed)
{
 char at[WPE_PATH_SIZE], devword[CONTAIN_LOCK_CAP_MAX * 2], inoword[CONTAIN_LOCK_CAP_MAX * 2], out[CONTAIN_PROBE_OUT];
 char *const env[] = { (char *)"PATH=/usr/bin:/bin", NULL };
 char helper[WPE_PATH_SIZE];
 WpeChildContain c;
 int status = 0, ran;

 if (removed < contain_drop_bound)
  return 0;
 if (!contain_sys_valid || wpe_path_copy(helper, sizeof helper, contain_sys.helper) != 0 || !helper[0] ||
     wpe_path_copy(at, sizeof at, path) != 0 ||
     WPE_FMT_WHOLE(devword, "%llu", (unsigned long long)dev) != WPE_FMT_OK ||
     WPE_FMT_WHOLE(inoword, "%llu", (unsigned long long)ino) != WPE_FMT_OK)
  return 0;
 {
  char *argv[] = { helper, (char *)WPE_CONTAIN_HELPER_SWEEP, devword, inoword, at, NULL };

  memset(&c, 0, sizeof c);
  c.name = wpe_contain_probe.name;
  c.prog = helper;
  c.envp = env;
  c.argv = argv;
  c.core_zero = 1;
  ran = wpe_child_probe_contained(&c, argv, out, sizeof out, CONTAIN_PROBE_MS, &status,
                                  "the removal of kept downloads");
 }
 if (!wpe_capture_succeeded(ran, status))
  return 0;
 contain_room_trace(CONTAIN_TRACE_SWEEP, path);
 return 1;
}

/**
 * contain_room_say_lost - Say that a room could not be removed and stays.
 * @where: the place that stopped the removal; @layer: the room was the session's layer over the caches.
 *
 *
 * Kept for the notes the assistant shows after its next command, and said on the status row at once,
 * so the user learns of a copy left on the disk when it happens.  Once the editor is leaving the
 * screen is going away: the line is only kept.
 */
static void contain_room_say_lost(const char *where, int layer)
{
 char line[WPE_PATH_SIZE + 128];

 if (WPE_FMT_SHOWN(line, layer ? CONTAIN_LAYER_LOST_FMT : CONTAIN_ROOM_LOST_FMT, where) != WPE_FMT_OK)
  return;
 if (!contain_ending)
  wpe_child_say_note(line);
 contain_notes_add(line, NULL);
}

/** wpe_contain_room_make - See we_contain.h. */
int wpe_contain_room_make(WpeContainRoom *r, WpeRoomKind kind)
{
 char path[WPE_PATH_SIZE];
 ContainRoomRec *rec;

 memset(r, 0, sizeof *r);
 if (kind == WPE_ROOM_STORE) {
  errno = EINVAL;
  return -1;
 }
 if (contain_room_made_in_run(path, sizeof path) != 0)
  return -1;
 errno = 0;
 rec = contain_room_rec_new(path);
 if (!rec || contain_room_folders_make(path) != 0 || contain_room_record_write(rec, kind) != 0) {
  char lost[WPE_PATH_SIZE];
  int full = errno == ENOSPC || errno == EDQUOT ? errno : 0;      /* he can mend that one: the caller tells him */

  if (rec) {
   contain_room_remove_path(rec->path, rec->dev, rec->ino, lost, sizeof lost, NULL);
   rec->live = 0;
  }
  errno = full ? full : EIO;
  return -1;
 }
 if (wpe_path_copy(r->path, sizeof r->path, path) != 0)
  return -1;
 r->kind = kind;
 r->journal = rec->journal[0] != '\0';
 return 0;
}

/** contain_room_writable_in - May the editor still write this room's `in/`? */
static int contain_room_writable_in(const WpeContainRoom *r)
{
 if (!r->path[0] || r->kind == WPE_ROOM_STORE)
  return 0;
 return r->kind == WPE_ROOM_HELD || !r->used;
}

/** wpe_contain_room_write_in - See we_contain.h. */
int wpe_contain_room_write_in(WpeContainRoom *r, const char *leaf, const void *bytes, size_t len)
{
 char path[WPE_PATH_SIZE];
 WpeWriteOutcome o;

 if (!contain_room_writable_in(r) || leaf[0] == '\0' || wpe_contain_room_in(r, leaf, path, sizeof path) != 0)
  return -1;
 if (wpe_write_record(path, (const char *)bytes, len, &o) == 0) return 0;
 errno = o.err;
 return -1;
}

/** contain_room_folder_make - Make the empty folder `<room>/<part>/<leaf>`. */
static int contain_room_folder_make(const WpeContainRoom *r, const char *part, const char *leaf)
{
 char path[WPE_PATH_SIZE];

 if (leaf[0] == '\0' || contain_room_part(r, part, leaf, path, sizeof path) != 0)
  return -1;
 return mkdir(path, CONTAIN_ROOM_DIR_MODE) == 0 ? 0 : -1;
}

/** wpe_contain_room_in_folder - See we_contain.h. */
int wpe_contain_room_in_folder(WpeContainRoom *r, const char *leaf)
{
 return contain_room_writable_in(r) ? contain_room_folder_make(r, CONTAIN_ROOM_IN, leaf) : -1;
}

/** wpe_contain_room_out_folder - See we_contain.h. */
int wpe_contain_room_out_folder(WpeContainRoom *r, const char *leaf)
{
 return r->path[0] && r->kind == WPE_ROOM_START && !r->used ? contain_room_folder_make(r, CONTAIN_ROOM_OUT, leaf) : -1;
}

/* ---- the entries of a held room's `in/` a tree is written through ---------------------------
   A held room is the stage of a commit: the files the review listed, at the paths they have, as
   plain files with a checkout's modes.  Each entry works below a folder descriptor and follows no
   link, so no name a project holds can make the stage write anywhere else. */

#define CONTAIN_TREE_DIR_MODE   0755   /* a folder of a staged tree: what a checkout makes */

/** contain_room_held_ok - Is this a made held room, the only kind a tree is written into? */
static int contain_room_held_ok(const WpeContainRoom *r)
{
 return r->path[0] && r->kind == WPE_ROOM_HELD;
}

/** contain_tree_part_ok - Is @part one component of a staged path (not empty, not "." or "..")? */
static int contain_tree_part_ok(const char *part, size_t len)
{
 if (len == 0 || len >= WPE_NAME_SIZE)
  return 0;
 if (len == 1 && part[0] == '.')
  return 0;
 return !(len == 2 && part[0] == '.' && part[1] == '.');
}

/**
 * contain_tree_step - Open one folder of the staged tree below @at, making it when missing.
 * @at: the folder held; @part/@len: the name; @made: receives 1 when this call made it.
 * Return: the descriptor of the folder, or -1.  A link of that name is refused, never followed.
 */
static int contain_tree_step(int at, const char *part, size_t len, int *made)
{
 char name[WPE_NAME_SIZE];
 int fd;

 memcpy(name, part, len);
 name[len] = '\0';
 *made = mkdirat(at, name, CONTAIN_TREE_DIR_MODE) == 0;
 if (!*made && errno != EEXIST)
  return -1;
 fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 if (fd >= 0 && *made && fchmod(fd, CONTAIN_TREE_DIR_MODE) != 0) {
  close(fd);
  return -1;
 }
 return fd;
}

/** wpe_contain_room_in_dir - See we_contain.h. */
int wpe_contain_room_in_dir(WpeContainRoom *r, const char *rel_dir, int *dirfd)
{
 char in[WPE_PATH_SIZE];
 const char *p = rel_dir;
 int at;

 *dirfd = -1;
 if (!contain_room_held_ok(r) || !rel_dir || wpe_contain_room_in(r, "", in, sizeof in) != 0)
  return -1;
 at = open(in, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 while (at >= 0 && *p) {
  size_t len = strcspn(p, "/");
  int made, next;

  if (!contain_tree_part_ok(p, len)) {
   close(at);
   return -1;
  }
  next = contain_tree_step(at, p, len, &made);
  close(at);
  at = next;
  p += len;
  if (*p == '/')
   p++;
  if (at >= 0 && p[0] == '\0' && p[-1] == '/') {        /* a path that ends in a slash is not a folder's name */
   close(at);
   return -1;
  }
 }
 *dirfd = at;
 return at >= 0 ? 0 : -1;
}

/** contain_tree_name_ok - May @name be made in a staged folder (one name, not "." or "..")? */
static int contain_tree_name_ok(const char *name)
{
 return name && contain_tree_part_ok(name, strlen(name)) && !strchr(name, '/');
}

/** wpe_contain_room_in_copy - See we_contain.h. */
int wpe_contain_room_in_copy(WpeContainRoom *r, int dirfd, const char *name, int from_fd, mode_t mode)
{
 int fd, failed;

 if (!contain_room_held_ok(r) || dirfd < 0 || !contain_tree_name_ok(name))
  return -1;
 if (wpe_write_create_private(dirfd, name, mode, &fd) != 0)
  return -1;
 failed = wpe_write_copy_fd(from_fd, fd, NULL) != 0;
 if (close(fd) != 0 || failed) {
  unlinkat(dirfd, name, 0);
  return -1;
 }
 return 0;
}

/** wpe_contain_room_in_put - See we_contain.h. */
int wpe_contain_room_in_put(WpeContainRoom *r, int dirfd, const char *name, const void *bytes, size_t len, mode_t mode)
{
 WpeWriteOutcome o;
 int fd;

 if (!contain_room_held_ok(r) || dirfd < 0 || !contain_tree_name_ok(name))
  return -1;
 if (unlinkat(dirfd, name, 0) != 0 && errno != ENOENT)
  return -1;
 if (wpe_write_create_private(dirfd, name, mode, &fd) != 0)
  return -1;
 if (wpe_write_bytes_fd(fd, bytes, len, &o) != 0) {
  unlinkat(dirfd, name, 0);
  return -1;
 }
 return 0;
}

/** wpe_contain_room_in_link - See we_contain.h. */
int wpe_contain_room_in_link(WpeContainRoom *r, int dirfd, const char *name, const char *target)
{
 if (!contain_room_held_ok(r) || dirfd < 0 || !contain_tree_name_ok(name) || !target)
  return -1;
 return symlinkat(target, dirfd, name) == 0 ? 0 : -1;
}

/**
 * contain_room_busy - Has the owner not yet seen the start of this room over?
 * @rec: the room.
 * Return: 1 while its start's run is not over, else 0.
 *
 * A caller that waited for the start's output took the shell's end from the child owner's own
 * slot, so the run's end was never reported to the owner.  The owner looks at the room's run
 * itself first: when the shell has been reaped and nothing of its session is left, the run is
 * over and the room is free.  A start that outlived the caller's wait (a hook that ignores the
 * polite signal) is still there, and its room stays busy.
 */
static int contain_room_busy(ContainRoomRec *rec)
{
 ContainRun *run = rec->run;

 if (!run)
  return 0;
 if (run->armed && contain_run_group_gone(run) && !contain_run_report_owed(run))
  contain_run_finish(run);                   /* the run ends here: contain_room_run_over frees this room */
 return rec->run != NULL;
}

/**
 * wpe_contain_room_seal - See we_contain.h.
 *
 * The layers go (they hold the kernel's own folders and what the start wrote into a copy),
 * and the room is a store from here on: nothing shows its `out/` read-write again.  A room whose
 * start has not been seen over is busy and is never sealed: its start may still write the layers.
 */
int wpe_contain_room_seal(WpeContainRoom *r)
{
 char layers[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
 ContainRoomRec *rec = contain_room_rec_find(r->path);
 int fd, rc;

 if (!rec || contain_room_busy(rec) || r->kind != WPE_ROOM_START ||
     wpe_path_join(layers, sizeof layers, r->path, CONTAIN_ROOM_LAYERS) != 0)
  return -1;
 fd = open(layers, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 if (fd < 0)
  return -1;
 rc = wpe_tree_drop_below(fd, rec->dev, contain_drop_bound, lost, sizeof lost, NULL);
 close(fd);
 if (rc != 0) {
  contain_room_say_lost(lost, 0);
  return -1;
 }
 r->kind = WPE_ROOM_STORE;
 return 0;
}

/** contain_room_forget - The room is gone: its record on the disk and its place in the table go. */
static void contain_room_forget(ContainRoomRec *rec)
{
 if (rec->journal[0])
  wpe_write_record_remove(rec->journal);
 memset(rec, 0, sizeof *rec);
}

/**
 * contain_room_give_up - The room could not be removed: its place in the table is free, its record and the room stay.
 *
 * What the user gets: a room that stays does not use up one of the places the editor has for
 * rooms, so a few of them can never refuse every later git start; the next editor to start
 * drops the room again from its record.
 */
static void contain_room_give_up(ContainRoomRec *rec)
{
 memset(rec, 0, sizeof *rec);
}

/** contain_room_trace - Trace what became of a room: @word and the room's path. */
static void contain_room_trace(const char *word, const char *path)
{
 char line[CONTAIN_TRACE_LINE_MAX];

 if (WPE_FMT_SHOWN(line, "%s %s", word, path) == WPE_FMT_OK)
  wpe_child_trace_note(line);
}

/**
 * contain_room_remove - Remove the room of @rec now, and say what became of it.
 * @rec: a room that is not busy.
 * Return: 0 when it is gone with its record, -1 when it stays: its record stays too and its place in the
 * table is free.  The session's layer with more entries than one drop removes is left to the sweep;
 * of anything else that stays, the loss is said at once.
 */
static int contain_room_remove(ContainRoomRec *rec)
{
 char lost[WPE_PATH_SIZE];
 long removed = 0;

 if (contain_room_remove_path(rec->path, rec->dev, rec->ino, lost, sizeof lost, &removed) < 0) {
  const ContainRoomRec was = *rec;

  contain_room_give_up(rec);                /* first: the start of the sweep serves the loop */
  if (!was.layer || !contain_room_sweep(was.path, was.dev, was.ino, removed))
   contain_room_say_lost(lost, was.layer);
  return -1;
 }
 contain_room_trace(CONTAIN_TRACE_DROPPED, rec->path);
 contain_room_forget(rec);
 return 0;
}

/**
 * wpe_contain_room_drop - See we_contain.h.
 *
 * A room whose start has not been seen over is not removed: the drop is owed, the caller's handle is
 * cleared, and the room goes when that start's run ends (contain_room_run_over).  Whoever asks for
 * the drop need not know whether the start is over.
 */
void wpe_contain_room_drop(WpeContainRoom *r)
{
 ContainRoomRec *rec = r->path[0] ? contain_room_rec_find(r->path) : NULL;

 if (!rec)
  return;
 if (contain_room_busy(rec)) {
  rec->drop_due = 1;
  contain_room_trace(CONTAIN_TRACE_DEFERRED, rec->path);
 } else {
  contain_room_remove(rec);
 }
 memset(r, 0, sizeof *r);
}

static void contain_layer_ended(ContainRoomRec *rec, int clean);
static void contain_layer_lock_give(void);

/**
 * contain_room_run_over - A start's run is over: its rooms are free, and one whose drop was owed goes.
 * @run: the run, about to be forgotten.
 *
 * What the user gets: the private copy of a start that outlived the editor's wait (a hook that
 * ignores the polite signal) is removed the moment the owner has seen that start over, never
 * while it may still write into it.
 */
static void contain_room_run_over(const ContainRun *run)
{
 size_t i;

 for (i = 0; i < CONTAIN_ROOMS_MAX; i++) {
  ContainRoomRec *rec = &contain_rooms[i];

  if (!rec->live || rec->run != run)
   continue;
  rec->run = NULL;
  if (rec->drop_due)
   contain_room_remove(rec);
  else if (rec->layer)
   contain_layer_ended(rec, run->clean_end);
 }
}

/** contain_room_run_begin - The start that was given the room of @rec exists: the room is busy until its run ends. */
static void contain_room_run_begin(ContainRoomRec *rec, ContainRun *run)
{
 rec->run = run;
 rec->drop_due = 0;
}

/* ---- the session's layer over the build tools' caches -------------------------------- */

/** wpe_contain_layer_form - See we_contain.h. */
WpeContainLayerForm wpe_contain_layer_form(const WpeContainLayerFacts *f)
{
 if (!f->asked || f->held || !f->has_room)
  return WPE_CONTAIN_LAYER_ONE_COMMAND;
 if (f->made && !f->same_rights)
  return WPE_CONTAIN_LAYER_ANEW;
 return !f->made || f->unsure ? WPE_CONTAIN_LAYER_ASK : WPE_CONTAIN_LAYER_SESSION;
}

/** contain_layer_has_room - Has the folder in memory enough free to keep downloads? */
static int contain_layer_has_room(void)
{
 struct statvfs s;

 if (wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_LAYER_NO_ROOM) != 0 || statvfs(CONTAIN_LAYER_FOLDER, &s) != 0)
  return 0;
 return (unsigned long long)s.f_bavail * s.f_frsize >= CONTAIN_LAYER_FREE_MIN;
}

/** contain_layer_stands - Is the folder of @rec still the one that was made?  A logout can empty /dev/shm. */
static int contain_layer_stands(const ContainRoomRec *rec)
{
 struct stat st;

 return lstat(rec->path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_dev == rec->dev && st.st_ino == rec->ino;
}

/**
 * contain_layer_rec - The record of the session's layer, or NULL when there is none.  A layer whose
 * folder was taken away is forgotten here, so the caller makes a new one.
 */
static ContainRoomRec *contain_layer_rec(void)
{
 ContainRoomRec *rec = contain_layer.room[0] ? contain_room_rec_find(contain_layer.room) : NULL;

 if (rec && !contain_layer_stands(rec)) {
  contain_room_forget(rec);
  rec = NULL;
 }
 if (!rec)
  contain_layer.room[0] = '\0';
 return rec;
}

/** contain_layer_same_rights - Can a command with the view @v write and read what the layer was made for? */
static int contain_layer_same_rights(const WpeContainView *v)
{
 return contain_list_same(&contain_layer.roots, &v->roots) && contain_list_same(&contain_layer.rw, &v->rw) &&
        contain_list_same(&contain_layer.grants, &v->grants) && contain_list_same(&contain_layer.ro, &v->ro);
}

/** contain_layer_rights_keep - Keep what the command of @v can write and read with the new layer. */
static int contain_layer_rights_keep(const WpeContainView *v)
{
 wpe_contain_list_free(&contain_layer.roots);
 wpe_contain_list_free(&contain_layer.rw);
 wpe_contain_list_free(&contain_layer.grants);
 wpe_contain_list_free(&contain_layer.ro);
 wpe_contain_list_free(&contain_layer.caches);
 return contain_list_add_all(&contain_layer.roots, &v->roots) || contain_list_add_all(&contain_layer.rw, &v->rw) ||
        contain_list_add_all(&contain_layer.grants, &v->grants) || contain_list_add_all(&contain_layer.ro, &v->ro) ? -1 : 0;
}

/** contain_layer_drop - The session's layer goes; @note says what the pane tells the user about it. */
static void contain_layer_drop(const ContainRoomRec *rec, int note)
{
 WpeContainRoom gone;

 memset(&gone, 0, sizeof gone);
 contain_layer.room[0] = '\0';
 contain_layer.note = note;
 if (wpe_path_copy(gone.path, sizeof gone.path, rec->path) == 0)
  wpe_contain_room_drop(&gone);
}

/** wpe_contain_layer_note_once - See we_contain.h. */
int wpe_contain_layer_note_once(char *buf, size_t n)
{
 static const char *const why[] = {
  [CONTAIN_LAYER_NOTE_RIGHTS] = "the folders they may read or write have changed.",
  [CONTAIN_LAYER_NOTE_PAST] = "it grew past a quarter of /dev/shm, 4 GB or 150000 files, or it could not be measured.",
  [CONTAIN_LAYER_NOTE_MASKS] = "a command had left something where a key or login must stay hidden.",
  [CONTAIN_LAYER_NOTE_UNSTARTED] = "a command could not be started with it."
 };
 const int note = contain_layer.note;

 contain_layer.note = CONTAIN_LAYER_NOTE_NONE;
 if (note == CONTAIN_LAYER_NOTE_NONE)
  return 0;
 return wpe_fmt_shown(buf, n, "%s%s", CONTAIN_LAYER_DROPPED_HEAD, why[note]) != WPE_FMT_FAILED;
}

static struct {
 unsigned long long bytes, most;
 long entries;
} contain_layer_size;            /* the walk of contain_layer_past: nftw takes no argument of the caller's */

/**
 * contain_layer_count - One entry of the session's layer; stops the walk past a bound, and at a folder that
 * cannot be read or an entry that cannot be looked at: what they hold cannot be added up.
 */
static int contain_layer_count(const char *path, const struct stat *st, int type, struct FTW *at)
{
 (void)path;
 (void)at;
 if (type == FTW_DNR || type == FTW_NS)
  return 1;
 contain_layer_size.bytes += (unsigned long long)st->st_blocks * 512;
 return ++contain_layer_size.entries > CONTAIN_LAYER_ENTRIES || contain_layer_size.bytes > contain_layer_size.most;
}

/**
 * contain_layer_most - How many bytes the downloads of a session may take in memory: a quarter of the file
 * system there, so the other programs that use it keep theirs.
 */
static unsigned long long contain_layer_most(void)
{
 struct statvfs s;
 unsigned long long share;

 if (wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_LAYER_SMALL_BOUND) != 0)
  return CONTAIN_LAYER_TINY;
 if (statvfs(CONTAIN_LAYER_FOLDER, &s) != 0)
  return CONTAIN_LAYER_MOST;
 share = (unsigned long long)s.f_blocks * s.f_frsize / CONTAIN_LAYER_SHARE;
 return share < CONTAIN_LAYER_MOST ? share : CONTAIN_LAYER_MOST;
}

/**
 * contain_layer_past - Has what commands left in @room grown past its bound, or can that not be told?
 *
 * What the user gets: downloads stay in memory only while they can be measured.  The upper folder of each
 * cache is walked, not the room: the kernel's own work folders beside them have no rights at all.
 */
static int contain_layer_past(const char *room)
{
 char upper[WPE_PATH_SIZE];
 struct dirent *e;
 int past = 0;
 DIR *d = opendir(room);

 contain_layer_size.bytes = 0;
 contain_layer_size.entries = 0;
 contain_layer_size.most = contain_layer_most();
 if (!d)
  return 1;
 for (errno = 0; !past && (e = readdir(d)) != NULL; errno = 0)
  if (e->d_name[0] == CONTAIN_LAYER_UPPER_HEAD)
   past = wpe_path_join(upper, sizeof upper, room, e->d_name) != 0 ||
          nftw(upper, contain_layer_count, CONTAIN_LAYER_WALK_FDS, FTW_PHYS) != 0;
 if (!past && errno != 0)
  past = 1;
 closedir(d);
 return past;
}

/**
 * contain_layer_ended - A run that held the session's layer is over.
 * @rec: the layer's record, free again; @clean: the editor saw the command end well.
 *
 * What the user gets: the next command takes the layer at once where nothing can still hold it, and tries first
 * where something may.  Downloads past their bound leave memory now and not only when the editor ends.
 */
static void contain_layer_ended(ContainRoomRec *rec, int clean)
{
 contain_layer_lock_give();             /* the next start takes it anew, and sees whether the sandbox let go */
 if (clean && contain_layer.whole)
  contain_layer.unsure = 0;              /* the sandbox that held it is gone: the next command need not ask */
 if (contain_layer_past(rec->path))
  contain_layer_drop(rec, CONTAIN_LAYER_NOTE_PAST);
}

/** contain_layer_home - The folder in memory that holds every session folder of this user; its path goes to @out. */
static int contain_layer_home(char *out, size_t n)
{
 return wpe_fmt_shown(out, n, CONTAIN_LAYER_HOME_FMT, CONTAIN_LAYER_FOLDER, (long)getuid()) == WPE_FMT_OK ? 0 : -1;
}

/** contain_layer_home_make - Make that folder, or find it as this user's own and closed to others; 0 or -1. */
static int contain_layer_home_make(char *out, size_t n)
{
 struct stat st;

 if (contain_layer_home(out, n) != 0 || (mkdir(out, CONTAIN_ROOM_DIR_MODE) != 0 && errno != EEXIST))
  return -1;
 return lstat(out, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077) ? 0 : -1;
}

/**
 * contain_layer_mask - Hide every editor's downloads from a view that shows the folder in memory.
 * @v: the view.  Return: 0, or -1 out of memory.
 *
 * What the user gets: a command never reads what another editor's commands downloaded, also when he listed the
 * folder in memory to be read.  The folder is made here, so that no editor can make it while the command runs.
 */
static int contain_layer_mask(WpeContainView *v)
{
 char home[WPE_PATH_SIZE];

 if (contain_layer_home(home, sizeof home) != 0)
  return 0;
 if (contain_bound_under(v, home))
  (void)contain_layer_home_make(home, sizeof home);      /* a folder of somebody else's is masked all the same */
 return contain_mask_add(v, home);
}

/**
 * contain_layer_new - Make the folder of the session's layer in memory, with its record.
 * @v: the view it is made for.  Return: its record, or NULL.
 *
 * What the user gets: a layer is made only with a record on the disk, so the downloads of an editor that
 * was killed do not stay in memory until the machine starts again: the next editor removes them.
 */
static ContainRoomRec *contain_layer_new(const WpeContainView *v)
{
 char path[WPE_PATH_SIZE], home[WPE_PATH_SIZE];
 ContainRoomRec *rec;

 if (contain_layer_rights_keep(v) != 0 || contain_layer_home_make(home, sizeof home) != 0 ||
     contain_room_made_at(home, path, sizeof path) != 0)
  return NULL;
 rec = contain_room_rec_new(path);
 if (!rec) {
  rmdir(path);
  return NULL;
 }
 rec->layer = 1;
 if (contain_room_record_write(rec, WPE_ROOM_LAYER) != 0 || !rec->journal[0] ||
     wpe_path_copy(contain_layer.room, sizeof contain_layer.room, path) != 0) {
  WpeContainRoom made;

  memset(&made, 0, sizeof made);
  if (wpe_path_copy(made.path, sizeof made.path, path) == 0)
   wpe_contain_room_drop(&made);
  contain_layer.room[0] = '\0';
  return NULL;
 }
 contain_layer.unsure = 1;               /* this kernel has not yet taken these folders */
 return rec;
}

/** contain_layer_folder - Make `@room/@part<at>` if it is not there and add it to @list.  Return: 0 or -1. */
static int contain_layer_folder(WpeContainList *list, const char *room, char part, size_t at)
{
 char path[WPE_PATH_SIZE];

 if (WPE_FMT_WHOLE(path, "%s/%c%zu", room, part, at) != WPE_FMT_OK ||
     (mkdir(path, CONTAIN_ROOM_DIR_MODE) != 0 && errno != EEXIST))
  return -1;
 return wpe_contain_list_add(list, path) ? -1 : 0;
}

/** contain_layer_place - Name in @v the upper and work folder of its @i-th cache.  Return: 0 or -1. */
static int contain_layer_place(WpeContainView *v, size_t i)
{
 size_t at;

 if (wpe_contain_list_add(&contain_layer.caches, v->caches.v[i]))
  return -1;
 for (at = 0; strcmp(contain_layer.caches.v[at], v->caches.v[i]) != 0; at++)
  ;
 if (contain_layer_folder(&v->cache_uppers, contain_layer.room, CONTAIN_LAYER_UPPER_HEAD, at) != 0 ||
     contain_layer_folder(&v->cache_works, contain_layer.room, CONTAIN_LAYER_WORK_HEAD, at) != 0)
  return -1;
 return contain_overlay_fits(v->caches.v[i], v->cache_uppers.v[i], v->cache_works.v[i]) ? 0 : -1;
}

/** contain_layer_places - Name in @v the upper and work folder of every cache; all of them or none. */
static int contain_layer_places(WpeContainView *v)
{
 size_t i;

 for (i = 0; i < v->caches.n; i++)
  if (contain_layer_place(v, i) != 0) {
   wpe_contain_list_free(&v->cache_uppers);
   wpe_contain_list_free(&v->cache_works);
   return -1;
  }
 return 0;
}

/** contain_layer_lock_give - Let the editor's own hold on the layer's lock go. */
static void contain_layer_lock_give(void)
{
 if (contain_layer.lock)
  close(contain_layer.lock - 1);
 contain_layer.lock = 0;
}

/**
 * contain_layer_lock_take - Hold the lock of the layer in @room, unless a sandbox still holds it; not waited for.
 * Return: 0 with @v naming the lock file, or -1.
 *
 * What the user gets: a sandbox that outlived its command, the editor's helper or bubblewrap never shares
 * the downloads with the next command, whatever this system's kernel would say to a second mount.
 */
static int contain_layer_lock_take(WpeContainView *v, const char *room)
{
 int fd;

 contain_layer_lock_give();
 if (wpe_path_join(v->layer_lock, sizeof v->layer_lock, room, CONTAIN_LAYER_LOCK_NAME) != 0)
  return -1;
 fd = open(v->layer_lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, CONTAIN_LAYER_LOCK_MODE);
 if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0 && flock(fd, LOCK_SH | LOCK_NB) == 0) {
  contain_layer.lock = fd + 1;
  return 0;
 }
 if (fd >= 0)
  close(fd);
 v->layer_lock[0] = '\0';
 return -1;
}

/** contain_layer_leave - The command of @v gets the layer of one command after all. */
static void contain_layer_leave(WpeContainView *v)
{
 wpe_contain_list_free(&v->cache_uppers);
 wpe_contain_list_free(&v->cache_works);
 v->layer_lock[0] = '\0';
 contain_layer_lock_give();
}

/**
 * contain_layer_starts - Does a sandbox start with the session's folders as @v names them?  A sandbox that
 * is not quite gone still holds them, and a kernel may take no upper there; either would fail the command.
 */
static int contain_layer_starts(WpeContainView *v)
{
 contain_room_trace(CONTAIN_TRACE_TRY, contain_layer.room);
 if (contain_probe_run(v->bwrap, NULL, NULL, 0, v))
  return 1;
 contain_layer_leave(v);
 contain_room_trace(CONTAIN_TRACE_NO_LAYER, "a try with its folders did not start");
 return 0;
}

/**
 * contain_layer_take - Give the command of @v the session's layer over the caches, if nothing speaks against it.
 * @v: the view, its folders to write and to read and its caches known.
 *
 * What the user gets: what a command downloaded is there for the next one until the editor ends, and his own
 * cache does not change.  In any doubt the command gets the layer of one command and runs as ever.
 */
static void contain_layer_take(WpeContainView *v)
{
 ContainRoomRec *rec = contain_layer_rec();
 WpeContainLayerFacts f;
 WpeContainLayerForm form;

 f.asked = contain_layer.asking && !contain_lane;
 f.held = contain_layer.held || (rec && contain_room_busy(rec));
 f.has_room = f.asked && contain_layer_has_room();
 f.made = rec != NULL;
 f.same_rights = rec && contain_layer_same_rights(v);
 f.unsure = contain_layer.unsure;
 form = wpe_contain_layer_form(&f);
 if (form == WPE_CONTAIN_LAYER_ANEW) {
  contain_layer_drop(rec, CONTAIN_LAYER_NOTE_RIGHTS);
  rec = NULL;
  form = WPE_CONTAIN_LAYER_ASK;
 }
 contain_layer.whole = v->as_pid1;
 /* Without the helper as the sandbox's first process nothing would hold the lock: one command's layer. */
 if (form == WPE_CONTAIN_LAYER_ONE_COMMAND || !v->helper || !v->helper[0] || !v->as_pid1 ||
     (!rec && !(rec = contain_layer_new(v))))
  return;
 if (contain_layer_lock_take(v, rec->path) != 0) {
  contain_room_trace(CONTAIN_TRACE_NO_LAYER, "a sandbox still holds its lock");
  return;
 }
 if (contain_layer_places(v) != 0) {
  contain_layer_leave(v);
  return;
 }
 if (form == WPE_CONTAIN_LAYER_ASK && !contain_layer_starts(v))
  return;
 contain_layer.held = 1;
 contain_room_trace(CONTAIN_TRACE_LAYER, contain_layer.room);
}

/**
 * contain_layer_path_fits - Can the start lay its mask at @upper@rel, going by what is in @upper?
 * @upper: a cache's upper folder; @rel: the hidden place below the cache, from its "/"; @folder: the mask
 * covers a folder.  Return: 1, or 0.
 *
 * Nothing there, or a deletion (a 0/0 device), lets the start make the place.  A folder must lie on the way,
 * the mask's own kind at the end, and never a link, which would lead the mask elsewhere.
 */
static int contain_layer_path_fits(const char *upper, const char *rel, int folder)
{
 char path[WPE_PATH_SIZE], *cut;
 struct stat st;

 if (WPE_FMT_WHOLE(path, "%s%s", upper, rel) != WPE_FMT_OK)
  return 0;
 cut = path + strlen(upper);
 do {
  cut = strchr(cut + 1, '/');
  if (cut)
   *cut = '\0';
  if (lstat(path, &st) != 0)
   return errno == ENOENT;                 /* a folder the command closed cannot be looked into: no fit */
  if (S_ISCHR(st.st_mode) && st.st_rdev == 0)
   return 1;
  if (cut) {
   if (!S_ISDIR(st.st_mode))
    return 0;
   *cut = '/';
  }
 } while (cut);
 return folder ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode);
}

/** contain_layer_place_fits - contain_layer_path_fits in the upper of each cache of @v that @path lies below. */
static int contain_layer_place_fits(const WpeContainView *v, const char *path, int folder)
{
 size_t i;

 for (i = 0; i < v->caches.n && i < v->cache_uppers.n; i++) {
  const char *cache = v->caches.v[i];

  if (strcmp(path, cache) != 0 && contain_inside(path, cache) &&
      !contain_layer_path_fits(v->cache_uppers.v[i], path + strlen(cache), folder))
   return 0;
 }
 return 1;
}

/** contain_layer_places_fit - contain_layer_place_fits for every place of @l, all of one kind. */
static int contain_layer_places_fit(const WpeContainView *v, const WpeContainList *l, int folder)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (!contain_layer_place_fits(v, l->v[i], folder))
   return 0;
 return 1;
}

/** contain_layer_swaps_fit - The same for each swap of @v: its place takes the kind of what is shown there. */
static int contain_layer_swaps_fit(const WpeContainView *v)
{
 struct stat st;
 size_t i;

 for (i = 0; i < v->swap_dst.n && i < v->swap_src.n; i++)
  if (stat(v->swap_src.v[i], &st) == 0 && !contain_layer_place_fits(v, v->swap_dst.v[i], S_ISDIR(st.st_mode)))
   return 0;
 return 1;
}

/**
 * contain_layer_fit - Look whether the hidden places of @v can be laid over what the session's layer holds.
 * @v: the view, its masks known.
 *
 * What the user gets: what one command left in a cache where the next one hides a key never stops that next
 * command: the downloads are dropped, the pane says so, and the command gets a new layer.
 */
static void contain_layer_fit(WpeContainView *v)
{
 const ContainRoomRec *rec;

 if (!v->layer_lock[0] || wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_LAYER_NO_COMPARE) != 0 ||
     (contain_layer_places_fit(v, &v->mask_dirs, 1) && contain_layer_places_fit(v, &v->mask_files, 0) &&
      contain_layer_places_fit(v, &v->sinks, 0) && contain_layer_swaps_fit(v)))
  return;
 contain_layer_leave(v);
 contain_layer.held = 0;
 rec = contain_layer_rec();
 if (rec)
  contain_layer_drop(rec, CONTAIN_LAYER_NOTE_MASKS);
 contain_layer_take(v);
}

/**
 * contain_layer_plan - Make the plan of a start of the editor's own: only its view may take the session's layer.
 * Return: as wpe_contain_plan_make.
 */
static int contain_layer_plan(WpeContainPlan *plan, const WpeContainProfile *p, const WpeChildSpec *spec)
{
 int rc;

 if (p->view != WPE_CONTAIN_VIEW_TOOL)
  return wpe_contain_plan_make(plan, p, spec);
 contain_layer.asking = 1;
 rc = wpe_contain_plan_make(plan, p, spec);
 contain_layer.asking = 0;
 if (rc != 0) {
  contain_layer.held = 0;
  contain_layer_lock_give();
 }
 return rc;
}

/**
 * contain_layer_started - The start of @p is over: a layer it was given is held until @run ends.
 * @run: its run, or NULL when it did not start or its end will not be seen.
 */
static void contain_layer_started(const WpeContainProfile *p, ContainRun *run)
{
 ContainRoomRec *rec;

 if (!p || p->view != WPE_CONTAIN_VIEW_TOOL || !contain_layer.held)
  return;
 contain_layer.held = 0;
 contain_layer.unsure = 1;
 rec = contain_layer_rec();
 contain_layer.run = rec ? run : NULL;
 if (rec && run)
  contain_room_run_begin(rec, run);
 else
  contain_layer_lock_give();             /* no end will be seen: the sandbox's own hold is what stays */
}

/** wpe_contain_rooms_drop_all - See we_contain.h. */
void wpe_contain_rooms_drop_all(void)
{
 size_t i;

 for (i = 0; i < CONTAIN_ROOMS_MAX; i++)
  if (contain_rooms[i].live)
   contain_room_remove(&contain_rooms[i]);
}

/** wpe_contain_start_gives - See we_contain.h. */
void wpe_contain_start_gives(WpeContainRoom *room, const WpeContainRoom *const *read_only)
{
 size_t n = 0;

 contain_given = room;
 while (read_only && read_only[n] && n < CONTAIN_GIVEN_RO_MAX) {
  contain_given_ro[n] = read_only[n];
  n++;
 }
 contain_given_ro[n] = NULL;
}

/**
 * contain_room_replay - The `room` kind: drop a room an editor that ended left.
 * @path: the record; @text: its bytes; @say: where one line goes.
 *
 * Only a folder of the user's own, mode 0700, named `r.<name>`, that still has the
 * device and inode the record says, is dropped (its parent folder is not checked); a link, another folder, a name that leads to
 * nothing or a record that does not parse is left alone and the record goes.  Nothing is removed
 * by a pattern.  A room that is the right folder and cannot be removed keeps its record
 * (WPE_JOURNAL_KEEP), and the line says only what happened: "was removed" when it was.
 */
static int contain_room_replay(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
 char *lines[6], *w[8], room[WPE_PATH_SIZE], lost[WPE_PATH_SIZE], *copy, *base;
 unsigned long long dev, ino, kind;
 size_t i, nl = 0, nw;
 long removed = 0;
 int rc;

 (void)path;
 (void)len;
 copy = text;
 for (i = 0; copy[i] && nl < 5; ) {
  lines[nl++] = copy + i;
  while (copy[i] && copy[i] != '\n')
   i++;
  if (copy[i] == '\n')
   copy[i++] = '\0';
 }
 if (nl != 4 || strcmp(lines[3], "END 3") != 0 || (nw = wpe_journal_split(lines[2], w, 8)) != 5 ||
     strcmp(w[0], CONTAIN_RECORD_ROOM_TAG) != 0 || wpe_journal_u(w[2], &dev) != 0 || wpe_journal_u(w[3], &ino) != 0 ||
     wpe_journal_u(w[4], &kind) != 0 || wpe_journal_word_decode(w[1]) == (size_t)-1 ||
     wpe_path_copy(room, sizeof room, w[1]) != 0 || room[0] != '/')
  return WPE_JOURNAL_DONE;
 base = strrchr(room, '/') + 1;
 if (strncmp(base, CONTAIN_ROOM_PREFIX, strlen(CONTAIN_ROOM_PREFIX)) != 0)
  return WPE_JOURNAL_DONE;
 rc = contain_room_remove_path(room, (dev_t)dev, (ino_t)ino, lost, sizeof lost, &removed);
 if (rc < 0) {
  if (kind == WPE_ROOM_LAYER)
   contain_system_probed();     /* the sweep is the helper's work; asked here, so opening the assistant waits for no probe */
  if (kind != WPE_ROOM_LAYER || !contain_room_sweep(room, (dev_t)dev, (ino_t)ino, removed))
   contain_room_say_lost(lost, kind == WPE_ROOM_LAYER);
  return WPE_JOURNAL_KEEP;
 }
 if (rc == CONTAIN_ROOM_REMOVED && say)
  say(kind == WPE_ROOM_LAYER ? CONTAIN_LAYER_GONE_NOTE : CONTAIN_ROOM_GONE_NOTE, data);
 return WPE_JOURNAL_DONE;
}

/**
 * contain_replay_watch - The `watch` kind: do the check the ended editor never ran.
 * @text: the record's bytes.  The watch's own lease token is taken for the look.
 */
static int contain_replay_watch(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
 int held = 0;

 (void)len;
 contain_token_take();
 wpe_gitwatch_journal_replay_text(path, text, say, data, &held);
 contain_token_drop();
 if (!contain_look_whole())
  return WPE_JOURNAL_KEEP;   /* the check did not finish: the record stays for the next start, so no check is lost to Esc or a limit */
 return WPE_JOURNAL_DONE;
}

/** contain_journal_say - Where a journal's lines go: the notes the next command of the assistant shows. */
static void contain_journal_say(const char *line, void *data)
{
 contain_notes_add(line, data);
}

/**
 * contain_journal_replay_all - Finish what editors that ended without their end left behind.
 *
 * What the user gets: after a kill or a crash while the assistant's command
 * ran, the next editor looks at what the command left, sets it aside, drops the
 * private copy of a hooks' run, and says so; until then it stands, and the
 * documentation says that.  Runs once per editor, before the first command of
 * the assistant.
 */
static void contain_journal_replay_all(void)
{
 char dir[WPE_PATH_SIZE];

 if (contain_journals_replayed || !contain_state[0] || wpe_path_join(dir, sizeof dir, contain_state, CONTAIN_WATCH_SUB) != 0)
  return;
 contain_journals_replayed = 1;
 wpe_gitwatch_records_in(dir);
 wpe_journal_kind("watch", contain_replay_watch);
 wpe_journal_kind(CONTAIN_ROOM_KIND, contain_room_replay);
 contain_told_take();
 contain_look_begin(WPE_CONTAIN_LOOK_REPLAY);      /* every record of an ended editor is one family: one Esc, one limit */
 wpe_journal_replay_all(dir, contain_journal_say, NULL);
 if (contain_look_end() != WPE_CONTAIN_LOOK_WHOLE && !contain_ending)
  contain_notes_add(CONTAIN_KEPT_REPLAY_NOTE, NULL);
}

/** wpe_contain_journals_replay - See we_contain.h. */
void wpe_contain_journals_replay(void)
{
 contain_journal_replay_all();
}

/**
 * contain_run_drop - Forget a run without looking: free its record and its place in the table.
 * Every start ends here, whichever way its end was learnt, so the rooms it was given are freed here.
 */
static void contain_run_drop(ContainRun *run)
{
 size_t i;

 contain_run_unwatch(run);
 contain_room_run_over(run);
 contain_engine_free(run->engine);      /* its copy of the notes goes with it */
 if (run->journal[0])
  wpe_gitwatch_journal_remove(run->journal);      /* the check is over, or the command never started */
 wpe_gitwatch_free(run->watch);
 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] == run)
   contain_runs[i] = NULL;
 free(run);
 contain_lease_wake();                       /* the view this run held is free: a start that waits for it goes on */
}

/**
 * contain_run_clear_marks - Take out the index marks the look found that only git can clear.
 * @run: the run whose look is over.
 *
 * What the user gets: a mark the command left in a split index or a SHA-256
 * repository (git then hides a change from `git status`) is cleared before
 * the run ends.  The clearing git writes the git folder, so it runs as the
 * editor's own commit form, which the one lease refuses while this run holds
 * it; the run lets the lease go first, after its look is over.
 */
static void contain_run_clear_marks(ContainRun *run)
{
 run->leased = 0;
 wpe_gitwatch_marks_clear(run->watch, contain_notes_add, NULL);
}

/**
 * contain_run_keep_record - The check of what a command left did not finish: its record stays.
 * @run: the run whose look was stopped, or ran out of time, or was cut by the editor's end.
 *
 * What the user gets: no check is lost to Esc, a limit or the editor's end.  The next editor that starts
 * does it (and says so), as it does for an editor that died.  The note is not said while the editor leaves.
 */
static void contain_run_keep_record(ContainRun *run)
{
 char note[WPE_PATH_SIZE + 128];

 if (!contain_ending && WPE_FMT_WHOLE(note, CONTAIN_KEPT_AFTER_FMT, run->workspace) == WPE_FMT_OK)
  contain_notes_add(note, NULL);
 run->journal[0] = '\0';               /* contain_run_drop then leaves the file */
}

/**
 * contain_run_finish - The command is over: look, release the view, free the run.
 *
 * A start made by the watch itself during the look takes the lease token, so it
 * neither waits for this run's lease nor flushes (and so finishes) this run again.
 * The look is one family for whoever waits for it: when it did not finish, the run's record is kept.
 */
static void contain_run_finish(ContainRun *run)
{
 if (run->finishing)
  return;                               /* a start inside the look asked for the same end again */
 run->finishing = 1;
 if (run->engine)
  contain_engine_over(run->engine);
 if (run->watch) {
  contain_look_begin(contain_look_after_kind());
  contain_token_take();
  wpe_gitwatch_end(run->watch, contain_notes_add, NULL);
  if (contain_watch_hook)
   contain_watch_hook(contain_watch_hook_data);
  contain_token_drop();
  contain_run_clear_marks(run);
  if (contain_look_end() != WPE_CONTAIN_LOOK_WHOLE)
   contain_run_keep_record(run);
 }
 if (run->hosted)
  contain_tell_soon();
 contain_run_drop(run);
}

/**
 * wpe_contain_watch_flush - Look after every command that has ended without
 * being reported (let go, ended at its time limit, or the editor leaving).
 *
 * A command the editor gave up on is ended on the owner's ladder with nobody
 * called back; its group is gone a moment later.  This finds such runs, looks
 * at what they left, and frees the writable view they held.  Called before
 * every start, by the review before it reads git, and at exit.
 */
void wpe_contain_watch_flush(void)
{
 size_t i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++) {
  ContainRun *run = contain_runs[i];
  int gone;

  if (!run || !run->armed)
   continue;
  gone = contain_run_group_gone(run);       /* reaps first: a report of the end may finish and free the run */
  if (gone && contain_runs[i] == run && !contain_run_report_owed(run))
   contain_run_finish(run);
 }
}

/**
 * wpe_contain_sessions_gone - Is the session of every command of the assistant gone?
 * The editor's end waits on this, on the loop, with its other children.
 */
int wpe_contain_sessions_gone(void)
{
 size_t i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->armed && !contain_run_group_gone(contain_runs[i]))
   return 0;
 return 1;
}

/**
 * wpe_contain_end_sessions - The editor is leaving: end the whole session of every command still running.
 *
 * The child owner ends each at once (SIGKILL, the exact group the run
 * started); the editor's end then waits for them to be gone and calls
 * wpe_contain_finish_runs.
 */
void wpe_contain_end_sessions(void)
{
 size_t i;

 contain_ending = 1;
 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->armed && !contain_runs[i]->own_end)
   wpe_child_rest_end((int)contain_runs[i]->pgid, SIGKILL);
}

/**
 * wpe_contain_finish_runs - The editor is leaving: look at what every command of the assistant left.
 *
 * Called by the editor's orderly end (a quit, SIGTERM, SIGHUP), which leaves
 * by raising the signal afterwards so no exit handler would run it, and by
 * the exit handler for every other way out.  A command that outlived the wait
 * is looked at all the same: nothing it could still plant is checked after.
 * A run that is already finished is not in the table, so calling it twice
 * does nothing.
 */
void wpe_contain_finish_runs(void)
{
 size_t i;

 contain_ending = 1;
 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->armed)
   contain_run_finish(contain_runs[i]);
 if (contain_leaving)
  contain_told_keep();
}

/** contain_at_exit - The exit handler: end what still runs and look, without a wait (the editor's own end has waited). */
static void contain_at_exit(void)
{
 wpe_contain_end_sessions();
 wpe_contain_finish_runs();
 wpe_contain_rooms_drop_all();      /* after every start was ended: nothing can still write a room */
 contain_dns_own_drop();
}

/** wpe_contain_layer_again - See we_contain.h. */
int wpe_contain_layer_again(void)
{
 const int again = contain_layer.again;

 contain_layer.again = 0;
 return again;
}

/**
 * contain_layer_unstarted - A command given the session's layer never ran: the layer goes, and the command's
 * owner is told to start it once more.
 *
 * That it never ran is the helper's word: with a layer it says "started" before it makes the command's
 * process, so a channel with no word means there was none (a command that did run is never told so).
 */
static void contain_layer_unstarted(void)
{
 ContainRoomRec *rec = contain_layer_rec();

 if (rec && !contain_room_busy(rec)) {
  contain_room_trace(CONTAIN_TRACE_AGAIN, rec->path);
  contain_layer_drop(rec, CONTAIN_LAYER_NOTE_UNSTARTED);
 }
 contain_layer.again = 1;
}

/** contain_on_ended - The owner reports the shell's end: look first, then tell the caller. */
static void contain_on_ended(WpeChild *c, int status, int how, void *data)
{
 ContainRun *run = data;
 WpeChildEndedFn ended = run->ended;
 void *caller = run->data;
 const int layered = contain_layer.run == run;

 if (layered)
  contain_layer.run = NULL;
 run->clean_end = how == WPE_CHILD_ENDED && WIFEXITED(status) && WEXITSTATUS(status) == 0;
 contain_run_finish(run);
 if (layered && how == WPE_CHILD_ENDED && c->outcome == WPE_CHILD_OUTCOME_UNSTARTED)
  contain_layer_unstarted();
 if (ended)
  ended(c, status, how, caller);
 contain_layer.again = 0;                  /* asked for by the caller told just now, or by nobody */
}

/** contain_lease_held - Does a run that is still going hold the one writable view? */
static int contain_lease_held(void)
{
 size_t i;

 wpe_contain_watch_flush();
 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->leased)
   return 1;
 return 0;
}

/* The most a start waits for a command the editor let go: the span of the end ladder that is ending
   it, its polite grace and then its kill grace.  No bound of its own is invented here, so a run the
   ladder gives up on is refused as busy instead of being waited for longer than the ladder would. */
#define CONTAIN_LET_GO_WAIT_MS (WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS)
/** What the wait is called, for the loop's own word about what it is waiting for. */
#define CONTAIN_LET_GO_WAIT_WHAT "the stopped command to leave the workspace"
/** The trace line that says a start waited for a command the editor let go, and how that went. */
#define CONTAIN_TRACE_LET_GO_WAITED "contain start waited for a command let go ms="

/**
 * contain_lease_let_go_only - Is every run that holds the writable view one the editor let go?
 * Return: 1 when a run holds the view and each holder was let go, else 0 (nothing holds it, or a
 * command the user started does).
 *
 * What the user gets: only a command the editor itself stopped is waited for.  A command the user
 * started keeps refusing the assistant's next one at once, so waiting is never the way an assistant
 * command gets into a workspace a program of the user's own still holds.
 */
static int contain_lease_let_go_only(void)
{
 size_t i;
 int held = 0;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++) {
  ContainRun *run = contain_runs[i];

  if (!run || !run->leased)
   continue;
  if (!run->detached)
   return 0;
  held = 1;
 }
 return held;
}

/**
 * contain_lease_let_go_span_left - How much of the end ladder's span the commands let go have left.
 * Return: the milliseconds until the span of the last one let go that still holds the view runs out, 0
 * or less when it has passed for all of them.
 *
 * What the user gets: the bound belongs to the stopped command and not to each start.  A command the
 * ladder could not empty is waited for once, for the span the ladder gives it; every start after that
 * is refused as busy at once instead of waiting the span again.
 */
static long contain_lease_let_go_span_left(void)
{
 size_t i;
 int64_t due = 0;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++) {
  ContainRun *run = contain_runs[i];

  if (run && run->leased && run->detached && run->let_go_ms + CONTAIN_LET_GO_WAIT_MS > due)
   due = run->let_go_ms + CONTAIN_LET_GO_WAIT_MS;
 }
 return (long)(due - wpe_clock_ms());
}

/** contain_lease_free - Does no run hold the writable view any more? */
static int contain_lease_free(void)
{
 return !contain_lease_held();
}

/** wpe_contain_command_in_workspace - See we_contain.h. */
int wpe_contain_command_in_workspace(void)
{
 size_t i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->leased && !contain_runs[i]->detached)
   return 1;
 return 0;
}

/**
 * contain_lease_wait_over - The wait's condition: the view is free, or a command that is not let go holds it.
 *
 * What the user gets: the wait is only for the command the editor stopped.  When a command a callback
 * started takes the view as that one leaves, the start that waited is refused at once, as it is for any
 * command that is running, and is not kept for as long as that command runs.
 */
static int contain_lease_wait_over(void)
{
 return contain_lease_free() || !contain_lease_let_go_only();
}

/**
 * contain_lease_wait_trace - Say in the trace how a start's wait for a command let go went.
 * @ms: how long the wait took; @free_now: 1 when the workspace was free afterwards, 0 when the wait
 * ran out, or was stopped, with a command still in it.
 */
static void contain_lease_wait_trace(long ms, int free_now)
{
 char line[sizeof CONTAIN_TRACE_LET_GO_WAITED + 24];

 if (WPE_FMT_SHOWN(line, "%s%ld free=%d", CONTAIN_TRACE_LET_GO_WAITED, ms, free_now) == WPE_FMT_OK)
  wpe_child_trace_note(line);
}

/** How a start's wait for a command let go came out: the view is free, a command still holds it, or the user stopped the wait. */
enum { CONTAIN_LEASE_BUSY, CONTAIN_LEASE_FREE, CONTAIN_LEASE_STOPPED };

/** What the wait through the assistant's wait answers when the loop had no room for the timer of its bound
    (the assistant's own answers are WPE_CONTAIN_WAIT_OVER and WPE_CONTAIN_WAIT_STOPPED). */
#define CONTAIN_LEASE_WAIT_NO_TIMER 2

/** One wait that goes through the assistant's wait: the flag its loop looks at, and the timer of its bound. */
typedef struct ContainLeaseWait {
 int *done;                           /* set to 1 when the wait is over; NULL until the waiter binds it */
 int timer;                           /* the loop's timer that ends the wait at the bound */
 struct ContainLeaseWait *under;      /* the wait this one was made inside of, if any */
} ContainLeaseWait;

static ContainLeaseWait *contain_lease_waits;

/**
 * contain_lease_bound_applies - Is the wait for a stopped command bounded by the end ladder's span?
 *
 * Always, in a normal run.  Only the test seam that sets no timer for the bound says no, and then the
 * span's passing refuses nothing either: the wait ends when the command has left.
 */
static int contain_lease_bound_applies(void)
{
 return wpe_test_fault_count(WPE_TEST_FAULT_LEASE_NO_BOUND) == 0;
}

/**
 * contain_lease_state_over - Is the waiting start's condition true now: the view is free, or a command that is not let go holds it?
 * Looks at the table only: no reap and no look, so it is safe from inside the end of a run.
 */
static int contain_lease_state_over(void)
{
 size_t i;
 int held = 0;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++) {
  ContainRun *run = contain_runs[i];

  if (!run || !run->leased)
   continue;
  if (!run->detached)
   return 1;
  held = 1;
 }
 return !held;
}

/**
 * contain_lease_wake - The view changed hands: end every wait whose condition is true now.
 *
 * What the user gets: the start that waits goes on at the moment the stopped command's record is
 * gone, from the loop's own event for its end, not on a poll.
 */
static void contain_lease_wake(void)
{
 ContainLeaseWait *w;

 if (!contain_lease_state_over())
  return;
 for (w = contain_lease_waits; w; w = w->under)
  if (w->done)
   *w->done = 1;
}

/** contain_lease_wait_on_timer - The loop's timer: the end ladder's span has passed, so the wait is over. */
static void contain_lease_wait_on_timer(void *data)
{
 ContainLeaseWait *w = data;

 w->timer = WPE_TIMER_NONE;
 if (w->done)
  *w->done = 1;
}

/** contain_lease_wait_bind - Give the innermost wait the flag the assistant's wait looks at. */
static void contain_lease_wait_bind(int *done)
{
 contain_lease_waits->done = done;
}

/**
 * contain_lease_wait_through_waiter - Wait for the view through the assistant's wait.
 * @span: the most the wait lasts, in milliseconds.
 * Return: WPE_CONTAIN_WAIT_OVER, or WPE_CONTAIN_WAIT_STOPPED.
 *
 * What the user gets: the waiting box after its usual second, Esc to stop it, and a window that is drawn
 * and resized while it lasts.  The wait ends by the events the layer owns: the record of the command
 * being freed, a running command taking the view, and a timer for the bound.
 */
static int contain_lease_wait_through_waiter(long span)
{
 ContainLeaseWait w;
 int how;

 w.done = NULL;
 w.under = contain_lease_waits;
 w.timer = WPE_TIMER_NONE;
 if (contain_lease_bound_applies()) {
  w.timer = wpe_timer_add(span, 0, contain_lease_wait_on_timer, &w);
  if (w.timer < 0)
   return CONTAIN_LEASE_WAIT_NO_TIMER;       /* no room for the bound's timer: a wait with no bound is not made */
 }
 contain_lease_waits = &w;
 how = contain_look_waiter->wait_for(contain_lease_wait_bind);
 contain_lease_waits = w.under;
 if (w.timer > 0)
  wpe_timer_del(w.timer);
 return how;
}

/**
 * contain_lease_wait_let_go - Wait for the commands the editor let go to leave the workspace.
 *
 * What the user gets: stopping a command and then asking the assistant for the next thing in the same
 * workspace works, instead of answering "could not run command" for the tens of milliseconds the
 * stopped command takes to leave.  The stopped command keeps the workspace's one writable view until
 * it has really left, so it never runs at the same time as the next command.  The wait goes through the
 * assistant's own wait when it set one: the waiting box after its usual second, Esc to stop it, the
 * display served, other keys kept for their reader.  Without one it is the loop's own wait.  Either way
 * the end of that command's record is what wakes it.  A command the user started still refuses the
 * start at once, and a let-go command that is still in the workspace when the end ladder's span, counted
 * from the moment it was let go, has passed refuses it too, with the sentence it always had.
 * Return: CONTAIN_LEASE_FREE when the view is free and the start may go on, CONTAIN_LEASE_BUSY when the
 * start is refused as busy, CONTAIN_LEASE_STOPPED when the user stopped the wait.
 */
static int contain_lease_wait_let_go(void)
{
 int64_t began = wpe_clock_ms();
 ContainGiven held;
 long span;
 int how = WPE_CONTAIN_WAIT_OVER, free_now;

 if (!contain_lease_let_go_only())
  return CONTAIN_LEASE_BUSY;
 span = contain_lease_let_go_span_left();
 if (span <= 0 && contain_lease_bound_applies())
  return CONTAIN_LEASE_BUSY;                 /* the ladder's span for it has passed: it was waited for already */
 contain_given_hold(&held);                  /* a start a callback makes meanwhile gives and consumes its own room */
 if (contain_look_waiter && contain_look_waiter->wait_for)
  how = contain_lease_wait_through_waiter(span);
 else
  wpe_fd_wait_serving(contain_lease_wait_over, CONTAIN_LET_GO_WAIT_WHAT, WPE_CHILD_NO_FD, NULL, span);
 contain_given_back(&held);                  /* before a refusal, which forgets what this start was given */
 if (how == CONTAIN_LEASE_WAIT_NO_TIMER)
  return CONTAIN_LEASE_BUSY;                 /* a wait with no bound is never begun: the start is refused as busy */
 free_now = contain_lease_free();
 contain_lease_wait_trace((long)(wpe_clock_ms() - began), free_now);
 if (how == WPE_CONTAIN_WAIT_STOPPED)
  return CONTAIN_LEASE_STOPPED;
 return free_now ? CONTAIN_LEASE_FREE : CONTAIN_LEASE_BUSY;
}

/** contain_run_slot - A free place in the table of runs, or -1. */
static int contain_run_slot(void)
{
 int i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (!contain_runs[i])
   return i;
 return -1;
}

/**
 * contain_has_writable_view - Does this profile's command get a place it may write?
 * @p: the profile.
 *
 * The tool, hook and git views all show the workspace writable; only the
 * engines (no view of the files yet) and a run with the sandbox off do not.  Every command
 * that has one takes the lease, so no two of them are in the workspace at once.
 */
static int contain_has_writable_view(const WpeContainProfile *p)
{
 return p && p->view != WPE_CONTAIN_VIEW_NONE && p->view != WPE_CONTAIN_VIEW_HOST &&
        wpe_contain_mode() != WPE_CONTAIN_MODE_OFF;
}

/**
 * contain_is_hosted_session - Is this an engine, for one chat question or as the hosted agent, or the user's own
 * command, in its sandbox?  Each may write the workspace, so each has the watch that takes the empty git names away.
 */
static int contain_is_hosted_session(const WpeContainProfile *p)
{
 return p && p->view == WPE_CONTAIN_VIEW_HOST &&
        (p->engine == WPE_CONTAIN_ENGINE_COMMAND || p->engine == WPE_CONTAIN_ENGINE_CLAUDE) &&
        wpe_contain_mode() != WPE_CONTAIN_MODE_OFF;
}

/** contain_is_hosted_command - Is this the user's own hosted command (AIHostCommand) in its sandbox? */
static int contain_is_hosted_command(const WpeContainProfile *p)
{
 return p && p->view == WPE_CONTAIN_VIEW_HOST && p->engine == WPE_CONTAIN_ENGINE_COMMAND &&
        wpe_contain_mode() != WPE_CONTAIN_MODE_OFF;
}

/**
 * contain_run_is_watched - Is what this profile's command leaves looked at when it ends?
 * @p: the profile.
 *
 * The assistant's own commands are, and so is the user's commit from the review,
 * the one editor git whose git folder is writable: anything they leave that git
 * would run later is set aside and said.  A hosted session is looked at too, in
 * its own way: git's names are held before it starts, and afterwards nothing is
 * taken back (wpe_gitwatch_host).
 */
static int contain_run_is_watched(const WpeContainProfile *p)
{
 return p->view == WPE_CONTAIN_VIEW_TOOL || p->git_form == WPE_CONTAIN_FORM_COMMIT || contain_is_hosted_session(p);
}

/** Why contain_run_make refused a start. */
enum {
 CONTAIN_REFUSED_NONE,
 CONTAIN_REFUSED_RECORD,        /* the record of the start could not be written */
 CONTAIN_REFUSED_NO_PLACE,      /* the table of runs filled while the look before the command ran the loop */
 CONTAIN_REFUSED_LOOK_STOPPED,  /* Esc, or the editor's end, stopped the look before the command */
 CONTAIN_REFUSED_LOOK_LATE      /* a question of the look before the command ran out of time */
};

/** The lines that say why a command was not started: the check of the index before it did not finish. */
#define CONTAIN_LOOK_STOPPED_NOTE "[AI] not started: the check of the index before the command was stopped."
#define CONTAIN_LOOK_LATE_NOTE "[AI] not started: the check of the index before the command did not answer in time."

/**
 * contain_refused_errno - The errno a start refused for @reason gives its caller.
 * ECANCELED for a look that was stopped and ETIMEDOUT for one that ran out of time: the task that asked for
 * the start tells the two apart (Esc ends the task, a limit goes back to the model).
 */
static int contain_refused_errno(int reason)
{
 if (reason == CONTAIN_REFUSED_NO_PLACE) return EBUSY;
 if (reason == CONTAIN_REFUSED_LOOK_STOPPED) return ECANCELED;
 if (reason == CONTAIN_REFUSED_LOOK_LATE) return ETIMEDOUT;
 return EIO;
}

/**
 * contain_look_refusal - The refusal a look that did not finish gives the start it was made for.
 * @look: WPE_CONTAIN_LOOK_WHOLE, _STOPPED or _LATE.  Return: CONTAIN_REFUSED_NONE, _LOOK_STOPPED or _LOOK_LATE.
 */
static int contain_look_refusal(int look)
{
 if (look == WPE_CONTAIN_LOOK_STOPPED) return CONTAIN_REFUSED_LOOK_STOPPED;
 if (look == WPE_CONTAIN_LOOK_LATE) return CONTAIN_REFUSED_LOOK_LATE;
 return CONTAIN_REFUSED_NONE;
}

/**
 * contain_look_say_refusal - Say why a command was not started because its look did not finish.
 * @reason: CONTAIN_REFUSED_LOOK_STOPPED or _LOOK_LATE.  Nothing is said while the editor leaves.
 */
static void contain_look_say_refusal(int reason)
{
 if (contain_ending) return;
 contain_notes_add(reason == CONTAIN_REFUSED_LOOK_LATE ? CONTAIN_LOOK_LATE_NOTE : CONTAIN_LOOK_STOPPED_NOTE, NULL);
}

/**
 * contain_dies_with_editor - Is nothing of @p's command left once the editor has ended, however it ended?
 *
 * Yes in namespaces alone (CONTAIN_BW_DIE, and a process space that ends whole).  A system that has them can still
 * start this one without: an engine whose network cannot be made runs as it did, and so can outlive the editor.
 *
 * What the user gets: a .git that such a program made after a kill is set aside, never taken for the user's own.
 */
static int contain_dies_with_editor(const WpeContainProfile *p)
{
 WpeContainSystem sys;

 contain_system_for(p, &sys);
 return contain_in_namespaces(p, &sys);
}

/**
 * contain_run_look_before - Record what is there before a command starts: the watch's first look.
 * @run: the run, its place not taken yet; @p: the profile; @start: the workspace; @home/@held: as the watch asks.
 * Return: CONTAIN_REFUSED_NONE, or the reason the command must not start.
 *
 * One look, so one family for whoever waits for it: the user sees its box, one Esc stops it, and the tool
 * limit bounds it.  A look that was stopped or ran out of time refuses the command, because the record it
 * should have made is not whole; a git that answered with a failure is not a stop: the look is whole, the
 * watch's own note says it could not read the index, and the command starts.
 */
static int contain_run_look_before(ContainRun *run, const WpeContainProfile *p, const char *start,
                                   const char *home, const char *held)
{
 contain_look_begin(WPE_CONTAIN_LOOK_BEFORE);
 run->watch = wpe_gitwatch_begin(start, p->with_git || p->git_form == WPE_CONTAIN_FORM_COMMIT, home, held);
 run->hosted = contain_is_hosted_session(p);
 if (run->watch && contain_dies_with_editor(p))
  wpe_gitwatch_dies_with_editor(run->watch);
 if (run->watch && run->hosted && contain_watch_host(run->watch) != 0) {
  wpe_gitwatch_free(run->watch);
  run->watch = NULL;
 }
 return contain_look_refusal(contain_look_end());
}

/** contain_watch_host - Make @watch that of a hosted session, with the folders it may write.  0, or -1. */
static int contain_watch_host(WpeGitWatch *watch)
{
 WpeContainList listed;
 size_t i;
 int rc;

 memset(&listed, 0, sizeof listed);
 rc = contain_host_write_list(&listed) ? -1 : wpe_gitwatch_host(watch, (const char *const *)listed.v, listed.n);
 wpe_contain_list_free(&listed);
 for (i = 0; rc == 0 && i < contain_git_made.n; i++)
  wpe_gitwatch_made(watch, contain_git_made.v[i]);
 wpe_contain_list_free(&contain_git_made);
 return rc;
}

/**
 * contain_run_make - Take the lease of the writable view, and record what is
 * there when a tool command starts.
 * @p: the profile; @spec: the start; @refused: set to a CONTAIN_REFUSED_* reason when the command must
 * not start: the look before it was stopped or ran out of time, the record of its start could not be written,
 * or the look before it left no place in the table.
 * Return: the run, or NULL when this profile has no writable view (or no room).
 *
 * The run holds the lease until the command's end is reported.  Only a tool
 * command is watched: the editor's own git views plant nothing.  The record
 * of the start is written to the journal here, before the command exists.
 *
 * A start that was given a private room has a run even when it has no writable view (the
 * sandbox is off): that run has no watch and holds no lease, and exists so that the owner
 * sees the start's end and the room is removed only after it.
 */
static ContainRun *contain_run_make(const WpeContainProfile *p, const WpeChildSpec *spec, int *refused, int given_room)
{
 ContainEngine *engine = contain_engine_take(p);
 ContainRun *run;
 char held[WPE_PATH_SIZE], here[WPE_PATH_SIZE], home[WPE_PATH_SIZE];
 const char *start = contain_workspace_of(spec, here, sizeof here);
 int slot, views = contain_has_writable_view(p), watched = views || contain_is_hosted_session(p);

 if ((!watched && !given_room && !engine) || !start || contain_run_slot() < 0 || !(run = calloc(1, sizeof *run))) {
  contain_engine_free(engine);
  return NULL;
 }
 run->engine = engine;        /* from here the run owns it */
 run->timer = WPE_TIMER_NONE;
 run->own_end = contain_is_hosted_command(p);
 if (!contain_state[0] || wpe_path_join(held, sizeof held, contain_state, CONTAIN_HELD_SUB) != 0)
  held[0] = '\0';
 if (wpe_user_home(home, sizeof home) != 0)
  home[0] = '\0';
 if (wpe_path_copy(run->workspace, sizeof run->workspace, start) != 0)
  run->workspace[0] = '\0';          /* a name that does not fit is left out of the notes */
 if (watched && contain_run_is_watched(p))
  *refused = contain_run_look_before(run, p, start, home, held);
 if (*refused != CONTAIN_REFUSED_NONE) {
  contain_look_say_refusal(*refused);      /* the journal is not written: contain_run_drop leaves nothing */
  contain_run_drop(run);
  return NULL;
 }
 if (watched && contain_run_is_watched(p) && contain_state[0] && contain_journal_write(run) != 0) {
  contain_notes_add(CONTAIN_JOURNAL_REFUSAL, NULL);
  contain_run_drop(run);
  *refused = CONTAIN_REFUSED_RECORD;
  return NULL;
 }
 slot = contain_run_slot();      /* the look before the command ran the loop: a callback may have taken the place that was free */
 if (slot < 0) {
  contain_notes_add(CONTAIN_BUSY_NOTE, NULL);
  contain_run_drop(run);
  *refused = CONTAIN_REFUSED_NO_PLACE;
  return NULL;
 }
 run->leased = views;
 contain_runs[slot] = run;
 if (run->hosted && run->watch)
  contain_peek_start();
 contain_lease_wake();               /* a running command has the view: a start that waits for one let go is refused now */
 if (!contain_atexit_set) {
  contain_atexit_set = 1;
  atexit(contain_at_exit);
 }
 return run;
}

/** wpe_contain_engine_look - See we_contain.h. */
void wpe_contain_engine_look(void)
{
 size_t i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->engine)
   contain_engine_look(contain_runs[i]->engine);
}

/** contain_engine_has - Is @path in what the engine @e was started with? */
static int contain_engine_has(const ContainEngine *e, const char *path)
{
 size_t i;
 int hidden = e->home[0] && contain_inside(path, e->home);

 for (i = 0; contain_host_private[i]; i++)
  hidden = hidden || contain_inside(path, contain_host_private[i]);
 return !hidden || contain_under_any(&e->bound, path);
}

/** contain_deepest - The length of the longest folder of @l that @path is or lies in, 0 for none. */
static size_t contain_deepest(const WpeContainList *l, const char *path)
{
 size_t i, n, most = 0;

 for (i = 0; i < l->n; i++) {
  n = strlen(l->v[i]);
  if (n > most && contain_inside(path, l->v[i]))
   most = n;
 }
 return most;
}

/**
 * contain_engine_lands - Does what the engine @e writes at @path land in the user's file?
 * The places are laid parents first and the read-only one wins a tie (contain_argv_binds), so the
 * deepest place that holds the path decides.
 */
static int contain_engine_lands(const ContainEngine *e, const char *path)
{
 return contain_deepest(&e->lands, path) > contain_deepest(&e->stays, path);
}

/** contain_engines_all - Does every running engine answer yes to @asks about the real path @real? */
static int contain_engines_all(int (*asks)(const ContainEngine *, const char *), const char *real)
{
 size_t i;

 for (i = 0; i < CONTAIN_RUNS_MAX; i++)
  if (contain_runs[i] && contain_runs[i]->engine && !contain_run_group_gone(contain_runs[i]) &&
      !asks(contain_runs[i]->engine, real))
   return 0;
 return 1;
}

/** wpe_contain_engine_sees - See we_contain.h. */
int wpe_contain_engine_sees(const char *path)
{
 char real[WPE_PATH_SIZE];

 if (!realpath(path, real))
  return 1;
 return contain_engines_all(contain_engine_has, real);
}

/** wpe_contain_engine_writes - See we_contain.h. */
int wpe_contain_engine_writes(const char *path)
{
 return contain_engines_all(contain_engine_lands, path);
}

/**
 * contain_given_end - The start is over (started or refused): what it was given is used and forgotten.
 *
 * The room is marked used in every mode, so a second start is never given it by mistake: with the
 * sandbox on the view marked it already, with the sandbox off no view is built.
 */
static void contain_given_end(void)
{
 if (contain_given)
  contain_given->used = 1;
 contain_given = NULL;
 contain_given_ro[0] = NULL;
}

/** contain_given_rec - The remembered room this start was given, or NULL when it was given none. */
static ContainRoomRec *contain_given_rec(void)
{
 return contain_given && contain_given->path[0] ? contain_room_rec_find(contain_given->path) : NULL;
}

/* Why the last wpe_contain_start did not make its start; see wpe_contain_start_not_made. */
static WpeContainNotMade contain_not_made = WPE_CONTAIN_NOT_MADE_NONE;

/** wpe_contain_start_not_made - See we_contain.h. */
WpeContainNotMade wpe_contain_start_not_made(void)
{
 return contain_not_made;
}

/* The words of the plan's refusal for the last start that was refused by one, "" for none. */
static char contain_not_made_words[WPE_CONTAIN_NOTE_MAX];

/** wpe_contain_start_refusal - See we_contain.h. */
int wpe_contain_start_refusal(char *buf, size_t n)
{
 if (!contain_not_made_words[0])
  return 0;
 wpe_fmt_shown(buf, n, "%s", contain_not_made_words);
 return 1;
}

/**
 * contain_not_made_words_keep - Remember the sentence a refused start carried, for the caller that says why.
 * @plan: the plan of the start, or NULL; @rc: what the start returned.
 */
static void contain_not_made_words_keep(const WpeContainPlan *plan, int rc)
{
 contain_not_made_words[0] = '\0';
 if (rc != 0 && plan && plan->child.refusal)
  WPE_FMT_SHOWN(contain_not_made_words, "%s", plan->child.refusal);
}

/**
 * contain_start_refused - The start did not start: what it was given is forgotten.
 * @kind: the reason, recorded for wpe_contain_start_not_made so no refusal is made without naming one;
 * @err: the errno the caller reads.  Return: -1.
 */
static int contain_start_refused(WpeContainNotMade kind, int err)
{
 contain_given_end();
 contain_not_made = kind;
 contain_not_made_words[0] = '\0';      /* the words belong to the last start: one refused before its plan has none */
 errno = err;
 return -1;
}

/**
 * contain_not_made_of_plan - Why a start that went through the plan's gate did not start.
 * @plan: the plan it was started with, or NULL for a start that names no profile; @rc: what the gate returned.
 *
 * What the user gets: a Strict refusal is told from every other failure of the start, so the editor says
 * "the sandbox could not hold this" only when that is what happened.
 * Return: NONE for @rc 0, PLAN_STRICT, PLAN_HOST or PLAN_OTHER when the plan carried a refusal, else SYSTEM.
 */
static WpeContainNotMade contain_not_made_of_plan(const WpeContainPlan *plan, int rc)
{
 if (rc == 0)
  return WPE_CONTAIN_NOT_MADE_NONE;
 if (plan && plan->child.refusal && plan->strict_refused)
  return WPE_CONTAIN_NOT_MADE_PLAN_STRICT;
 if (plan && plan->child.refusal && plan->host_refused)
  return WPE_CONTAIN_NOT_MADE_PLAN_HOST;
 if (plan && plan->child.refusal)
  return WPE_CONTAIN_NOT_MADE_PLAN_OTHER;
 return WPE_CONTAIN_NOT_MADE_SYSTEM;
}

/**
 * contain_start_git_refused - Is this a start that asks for git work where there is none?  Says why.
 *
 * What the user gets: with an outer repository, a scan that was partial, refs in reftable or no state folder,
 * git work is not available, and the line says which.
 */
static int contain_start_git_refused(const WpeContainProfile *p, const WpeChildSpec *spec)
{
 const char *refusal;

 if (!p || !p->with_git || p->view != WPE_CONTAIN_VIEW_TOOL)
  return 0;
 refusal = wpe_contain_git_work_refusal(spec->cwd);
 if (refusal)
  contain_notes_add(refusal, NULL);
 return refusal != NULL;
}

/**
 * wpe_contain_start - Start an assistant child as its profile says.
 * @p: the profile, or NULL for a start that names none (refused by the
 * start gate); @spec: the child; @c, @ended, @data: as wpe_child_start.
 *
 * The only place that marks a start as the assistant's and gives it its
 * containment, so no assistant command can run with the editor's whole
 * environment and no limit.  The plan lives only as long as the fork needs
 * it.  The room the start was given (wpe_contain_start_gives) belongs to this start
 * alone: it is held aside while the replay of an editor that ended runs (which may start a
 * git of its own), tied to this start's run once it exists, and forgotten at the end
 * whatever the mode.
 * Return: as wpe_child_start (-1 with errno EPERM when the gate refused it).
 */
int wpe_contain_start(const WpeContainProfile *p, WpeChildSpec *spec, WpeChild *c,
                      WpeChildEndedFn ended, void *data)
{
 ContainGiven held;
 ContainRoomRec *rec;
 WpeContainPlan plan;
 ContainRun *run;
 int rc, err, refused = 0;

 spec->origin = WPE_CHILD_ORIGIN_AI;
 spec->contain = NULL;
 contain_given_hold(&held);
 contain_journal_replay_all();      /* what an editor that ended without its end left is looked at before any command */
 contain_given_back(&held);
 rec = contain_given_rec();
 if (contain_start_git_refused(p, spec))
  return contain_start_refused(WPE_CONTAIN_NOT_MADE_SYSTEM, EPERM);
 if (rec && !contain_has_writable_view(p))
  wpe_contain_watch_flush();                 /* with no lease to ask for it, the runs that ended are still looked at before a start */
 if (contain_has_writable_view(p) && contain_look_holds_start()) {
  contain_notes_add(CONTAIN_BUSY_NOTE, NULL);
  return contain_start_refused(WPE_CONTAIN_NOT_MADE_BUSY, EBUSY);       /* while a look waits, only its own questions start: it must see what the command left, nothing else */
 }
 if (contain_has_writable_view(p) && !contain_token_covers(p) && contain_lease_held()) {
  int waited = contain_lease_wait_let_go();          /* one command in the workspace at a time: a command the editor let go is waited for first */

  if (waited == CONTAIN_LEASE_STOPPED)
   return contain_start_refused(WPE_CONTAIN_NOT_MADE_STOPPED, ECANCELED);
  if (waited == CONTAIN_LEASE_BUSY) {
   contain_notes_add(CONTAIN_BUSY_NOTE, NULL);
   return contain_start_refused(WPE_CONTAIN_NOT_MADE_BUSY, EBUSY);
  }
 }
 if (p && contain_layer_plan(&plan, p, spec) != 0)
  return contain_start_refused(WPE_CONTAIN_NOT_MADE_SYSTEM, errno);
 if (p) {
  spec->contain = &plan.child;
  contain_start_policy(spec, p);
 }
 run = contain_run_make(p, spec, &refused, rec != NULL);
 if (refused) {
  contain_layer_started(p, NULL);
  wpe_contain_plan_free(&plan);
  spec->contain = NULL;
  return contain_start_refused(WPE_CONTAIN_NOT_MADE_RECORD, contain_refused_errno(refused));   /* the record could not be written, or no place was left: the command does not start */
 }
 if (run) {
  run->ended = ended;
  run->data = data;
 }
 if (spec->about_to_start)
  spec->about_to_start(spec->about_to_start_ud);     /* after the looks above, which may have started commands of their own */
 rc = wpe_child_start(spec, c, run ? contain_on_ended : ended, run ? (void *)run : data);
 err = errno;
 if (run && rc == 0) {
  contain_run_started(run, c->pid);
  if (rec)
   contain_room_run_begin(rec, run);         /* the room is busy until the owner has seen this start over */
 } else if (run) {
  contain_run_drop(run);       /* it did not start: nothing to look at */
 }
 contain_layer_started(p, rc == 0 ? run : NULL);
 contain_not_made = contain_not_made_of_plan(p ? &plan : NULL, rc);   /* before the plan is freed; set after the replay's own starts, which set it too */
 contain_not_made_words_keep(p ? &plan : NULL, rc);
 if (p)
  wpe_contain_plan_free(&plan);
 spec->contain = NULL;
 contain_given_end();
 errno = err;
 return rc;
}

/* ---- a lane's command (xwpe-contain on the command line) ---------------------------------------
   The same plan and the same start as the editor's own commands, with the places and variables the
   lane named on top.  No journal and no lease: a lane has no editor state to keep a record in. */

#define CONTAIN_LANE_SAY_MISSING      "%s %s: no such place"
#define CONTAIN_LANE_SAY_NO_FOLDER    "%s %s: not a folder"
#define CONTAIN_LANE_SAY_NOT_HELD     "%s: not held here (this system gives no mounts or no forwarded network for it), so the command is not started"
#define CONTAIN_LANE_SAY_NEEDS        "%s: needs %s, so the command is not started"
#define CONTAIN_LANE_SAY_NET_KERNEL   "%s: not held here (this kernel cannot hold the network without namespaces, and the helper alone is not on offer), so the command is not started"
#define CONTAIN_LANE_SAY_NO_VIEW      "%s: not held here (this shape or system gives no sandbox view of the files and network), so the command is not started"
#define CONTAIN_LANE_SAY_MASK_WORKSPACE "%s: it would hide the workspace, which is not available, so the command is not started"


/* Variables the owner builds from something other than a fixed entry (PATH is the editor's
   without the hostile folders, HOME is the empty home, TERM is dumb, GIT_DIR and GIT_WORK_TREE
   are made from the workspace: CONTAIN_GIT_DIR_ENTRY, CONTAIN_GIT_TREE_ENTRY).  The variables of
   the tables below are not listed here: they are read from those tables.
   OPENAI_BASE_URL and OPENAI_API_KEY are built for a lane that holds the model endpoint: the base
   is the editor's filter on 127.0.0.1 at the forwarded port (CONTAIN_OLLAMA_BASE_FMT) and the key is
   the fixed word "local" (CONTAIN_OLLAMA_KEY), so a lane cannot point the model at another host or
   give a real key. */
static const char *const contain_lane_built_names[] = {
 "PATH", "HOME", "TERM", "GIT_DIR", "GIT_WORK_TREE", "OPENAI_BASE_URL", "OPENAI_API_KEY", NULL
};

/* Every fixed "NAME=value" table the owner writes into a command's environment.  A table
   the owner appends is listed here, so a lane cannot give a name the table sets. */
static const char *const *const contain_owned_env_tables[] = {
 contain_sandbox_env, contain_git_env, contain_git_env_no_attrs, contain_git_env_hooks,
 contain_git_env_no_attrs_hooks, contain_git_facts_env, contain_git_work_env, NULL
};

/* The families the sandbox owns whole: git reads its config, its folders and the programs it
   runs from names of this family, and adds new ones in new releases.  The identity git reads
   (contain_git_identity) is the one exception. */
static const char *const contain_owned_env_prefixes[] = { "GIT_", NULL };

/**
 * contain_entries_set_name - Does a list of "NAME=value" entries set @name?
 * @entries: a NULL-terminated list such as contain_sandbox_env; @name: a variable's name.
 * Return: 1 when one entry names it, else 0.
 */
static int contain_entries_set_name(const char *const *entries, const char *name)
{
 size_t len = strlen(name);
 int i;

 for (i = 0; entries[i]; i++)
  if (strncmp(entries[i], name, len) == 0 && entries[i][len] == '=')
   return 1;
 return 0;
}

/** contain_tables_set_name - Does one of the owner's fixed tables set @name?  Return: 1 or 0. */
static int contain_tables_set_name(const char *name)
{
 int i;

 for (i = 0; contain_owned_env_tables[i]; i++)
  if (contain_entries_set_name(contain_owned_env_tables[i], name))
   return 1;
 return 0;
}

/**
 * wpe_contain_env_in_owned_family - Is @name in a family the sandbox owns whole (GIT_*)?
 * @name: the variable's name.
 * Return: 1 when it is, even for a name the sandbox also sets itself; 0 otherwise.
 *
 * What the user gets: the refusal of a git variable gives the same way out (set it inside the
 * command) whether the sandbox sets that very name or only owns its family.  The identity git
 * reads (author, committer) is in no family: a lane may give it.
 */
int wpe_contain_env_in_owned_family(const char *name)
{
 return contain_has_prefix_in(contain_owned_env_prefixes, name) && !contain_is_git_identity(name);
}

/**
 * contain_sandbox_owns_name - Does the sandbox set this variable, or own its family?
 * @name: the variable's name.
 * Return: WPE_CONTAIN_ENV_SANDBOX_SETS for a name the owner builds or one of its fixed tables
 * (TMPDIR, the toolchain caches, git's switches); WPE_CONTAIN_ENV_GIT_FAMILY for any other name of
 * an owned family (GIT_*, except the identity git reads); else 0.
 *
 * What the user gets: a lane cannot swap the sandbox's own cache or temporary folder for a
 * place that is not there inside it, and cannot undo what the sandbox tells git (no hook, no
 * file system monitor, no pruning) by giving git's config, folders or programs by name.  A name
 * added to one of the tables is refused to lanes with no second list to keep.
 */
static int contain_sandbox_owns_name(const char *name)
{
 if (contain_in_array(contain_lane_built_names, name) || contain_tables_set_name(name))
  return WPE_CONTAIN_ENV_SANDBOX_SETS;
 if (wpe_contain_env_in_owned_family(name))
  return WPE_CONTAIN_ENV_GIT_FAMILY;
 return 0;
}

/**
 * contain_lane_sink_add - Keep a lane's --discard file: the command writes it and nothing is kept.
 * @v: the view; @path: the file.  Return: 0, or -1 out of memory.  A file the place gate refuses refuses the start
 * with the option named, as for every place a lane asks for.
 */
static int contain_lane_sink_add(WpeContainView *v, const char *path)
{
 char real[WPE_PATH_SIZE];
 const char *why;

 if (!path[0] || !realpath(path, real))
  return 0;                                  /* contain_lane_check_places said so before the start */
 why = contain_place_why_not(v, real, 1);
 if (why) {
  contain_host_refuse(v, real, why, WPE_LANE_OPT_DISCARD);
  return 0;
 }
 return wpe_contain_list_add(&v->sinks, real);
}

/* The places the sandbox lays itself, which a swap may not cover or lie inside. */
#define CONTAIN_WHY_PLACE_SYSTEM "is a system place the sandbox shows itself"
static const char *const contain_system_places[] = {
 "/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/etc", "/proc", "/dev", "/run", "/sys", "/var/run", "/boot", NULL
};

/**
 * contain_swap_system_why - May a swap be shown at @place?
 * @v: the view; @place: the target, as a real path or as given.
 * Return: NULL, or the words that say it is a place the sandbox lays itself (the system folders, /proc, /dev,
 * /run, and every place the view already binds as the system).
 */
static const char *contain_swap_system_why(const WpeContainView *v, const char *place)
{
 size_t i;

 for (i = 0; contain_system_places[i]; i++)
  if (contain_inside(place, contain_system_places[i]) || contain_inside(contain_system_places[i], place))
   return CONTAIN_WHY_PLACE_SYSTEM;
 for (i = 0; i < v->system.n; i++)
  if (contain_inside(place, v->system.v[i]) || contain_inside(v->system.v[i], place))
   return CONTAIN_WHY_PLACE_SYSTEM;
 return NULL;
}

/**
 * contain_lane_swap_add - Keep a lane's --swap "SRC:DST": SRC is shown read-write at DST.
 * @v: the view; @pair: the option's value.  Return: 0, or -1 out of memory.
 *
 * DST may not be there yet (the sandbox makes the place where it is empty); SRC is the folder, as it really is,
 * and both go through the place gate.
 */
static int contain_lane_swap_add(WpeContainView *v, const char *pair)
{
 char src[WPE_PATH_SIZE], dst[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 const char *colon = strchr(pair, ':');
 const char *why;

 if (!colon || (size_t)(colon - pair) >= sizeof src || strlen(colon + 1) >= sizeof dst)
  return 0;
 memcpy(src, pair, (size_t)(colon - pair));
 src[colon - pair] = '\0';
 (void)WPE_FMT_SHOWN(dst, "%s", colon + 1);
 if (!realpath(src, real))
  return 0;
 why = contain_swap_system_why(v, real);
 if (!why)
  why = contain_place_why_not(v, real, 1);
 if (why) {
  contain_host_refuse(v, real, why, WPE_LANE_OPT_SWAP);
  return 0;
 }
 if (!realpath(dst, src))
  (void)WPE_FMT_SHOWN(src, "%s", dst);         /* not there yet: as it was given */
 why = contain_swap_system_why(v, src);
 if (!why)
  why = contain_place_why_not(v, src, 1);
 if (why) {
  contain_host_refuse(v, src, why, WPE_LANE_OPT_SWAP);
  return 0;
 }
 if (contain_credential_listed_note(v, real))
  return -1;
 return wpe_contain_list_add(&v->swap_src, real) || wpe_contain_list_add(&v->swap_dst, src) ? -1 : 0;
}

/**
 * contain_lane_places - Show the places a lane named, on top of the profile's own.
 * @v: the view being made.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a lane's extra folders and hidden files go through the
 * same place gate as the editor's (never "/", never the home or above it) and
 * are shown with the same bind order, before the places the editor derives; the masks come last
 * (contain_lane_masks).  A folder the gate refuses says so, with the option that named it.
 */
static int contain_lane_places(WpeContainView *v)
{
 size_t i;

 if (!contain_lane)
  return 0;
 for (i = 0; i < contain_lane->rw.n; i++)
  if (contain_read_folder_add(v, &v->rw, contain_lane->rw.v[i], WPE_LANE_OPT_RW))
   return -1;
 for (i = 0; i < contain_lane->ro.n; i++)
  if (contain_read_folder_add(v, &v->ro, contain_lane->ro.v[i], WPE_LANE_OPT_RO))
   return -1;
 for (i = 0; i < contain_lane->discard.n; i++)
  if (contain_lane_sink_add(v, contain_lane->discard.v[i]))
   return -1;
 for (i = 0; i < contain_lane->swap.n; i++)
  if (contain_lane_swap_add(v, contain_lane->swap.v[i]))
   return -1;
 return 0;
}

/**
 * contain_lane_masks - Hide the places a lane asked to hide, with the masks of the view.
 * @v: the view, every place laid.
 * Return: 0, or -1 out of memory.
 */
static int contain_lane_masks(WpeContainView *v)
{
 size_t i;

 if (!contain_lane)
  return 0;
 for (i = 0; i < contain_lane->mask.n; i++)
  if (contain_mask_add(v, contain_lane->mask.v[i]))
   return -1;
 return 0;
}

/** wpe_contain_lane_free - Free the lists of a lane. */
void wpe_contain_lane_free(WpeContainLane *lane)
{
 wpe_contain_list_free(&lane->rw);
 wpe_contain_list_free(&lane->ro);
 wpe_contain_list_free(&lane->mask);
 wpe_contain_list_free(&lane->discard);
 wpe_contain_list_free(&lane->swap);
 wpe_contain_list_free(&lane->env);
}

/* The cli shape of a lane: the engine's environment and limits, with no network of its own until the
   lanes adopt the endpoint (they have no editor loop to serve the proxy on). */
static const WpeContainProfile contain_cli_lane = {
 .name = "cli-text", .engine = WPE_CONTAIN_ENGINE_CLAUDE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_NONE, .net = WPE_CONTAIN_NET_NONE, .signing = WPE_CONTAIN_SIGN_NONE,
 .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };

/* The same two shapes with the one forwarded port a lane asked for (--net endpoint --forward PORT): pasta carries that
   host loopback port in, and nothing else; whatever listens there is the lane's own (no proxy of the editor's). */
static const WpeContainProfile contain_cli_lane_endpoint = {
 .name = "cli-text", .engine = WPE_CONTAIN_ENGINE_CLAUDE, .path_skips_workspace = 1,
 .view = WPE_CONTAIN_VIEW_NONE, .net = WPE_CONTAIN_NET_ENDPOINT, .endpoint = WPE_CONTAIN_ENDPOINT_LANE,
 .signing = WPE_CONTAIN_SIGN_NONE, .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };
static const WpeContainProfile contain_tool_lane_endpoint = {
 .name = "tool", .engine = WPE_CONTAIN_ENGINE_NONE,
 .view = WPE_CONTAIN_VIEW_TOOL, .net = WPE_CONTAIN_NET_ENDPOINT, .endpoint = WPE_CONTAIN_ENDPOINT_LANE,
 .signing = WPE_CONTAIN_SIGN_NONE, .rest = WPE_CHILD_REST_WITH_EDITOR, .reach = WPE_CHILD_REACH_TREE };

/**
 * wpe_contain_lane_profile - The profile a lane's command is held as.
 * @lane: what the lane asked for.
 *
 * The tool shape is the editor's command profile (the open network while the lane asks for it);
 * the cli shape is the editor's CLI engine profile.
 */
const WpeContainProfile *wpe_contain_lane_profile(const WpeContainLane *lane)
{
 int endpoint = lane->net == WPE_CONTAIN_LANE_NET_ENDPOINT;

 if (lane->shape == WPE_CONTAIN_SHAPE_CLI)
  return endpoint ? &contain_cli_lane_endpoint : &contain_cli_lane;
 if (endpoint)
  return &contain_tool_lane_endpoint;
 return lane->net == WPE_CONTAIN_LANE_NET_OPEN ? &wpe_contain_tool_web : &wpe_contain_tool;
}

/** contain_lane_is_digit - Is @c an ASCII digit?  (A variable's name is ASCII, whatever the locale says.) */
static int contain_lane_is_digit(char c)
{
 return c >= '0' && c <= '9';
}

/** contain_lane_is_letter - Is @c an ASCII letter? */
static int contain_lane_is_letter(char c)
{
 return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/**
 * contain_lane_name_is_plain - Is @name a plain identifier (letters, digits, underscore, no leading digit)?
 */
static int contain_lane_name_is_plain(const char *name)
{
 const char *c;

 if (!name[0] || contain_lane_is_digit(name[0]))
  return 0;
 for (c = name; *c; c++)
  if (!contain_lane_is_letter(*c) && !contain_lane_is_digit(*c) && *c != '_')
   return 0;
 return 1;
}

/** contain_lane_name_runs_code - Does @name make the loader, the C library or a shell run code the user did not choose? */
static int contain_lane_name_runs_code(const char *name)
{
 return contain_name_loads_code(name);
}

/**
 * wpe_contain_env_name_refused - Why a lane may NOT give a command a variable of this name.
 * @name: the variable's name.
 * Return: 0 when the lane may give it; else WPE_CONTAIN_ENV_NOT_A_NAME (not a plain identifier),
 * _RUNS_CODE (the owner's injection list, LD_*, DYLD_*), _SANDBOX_SETS (the sandbox sets it itself)
 * or _GIT_FAMILY (one of git's variables, which the sandbox owns whole).
 *
 * What the user gets: the one judge of the names a lane's --env may carry, so the line that is
 * refused says which of the four reasons it was.
 */
int wpe_contain_env_name_refused(const char *name)
{
 if (!contain_lane_name_is_plain(name))
  return WPE_CONTAIN_ENV_NOT_A_NAME;
 if (contain_lane_name_runs_code(name))
  return WPE_CONTAIN_ENV_RUNS_CODE;
 return contain_sandbox_owns_name(name);
}

/**
 * contain_lane_check_places - Is every place a lane names there?
 * @opt: the option's spelling; @l: its places; @why, @n: the sentence.
 * Return: WPE_CONTAIN_LANE_OK, or _MISSING with the sentence.
 */
static int contain_lane_check_places(const char *opt, const WpeContainList *l, char *why, size_t n)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (!contain_exists(l->v[i])) {
   wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_MISSING, opt, l->v[i]);
   return WPE_CONTAIN_LANE_MISSING;
  }
 return WPE_CONTAIN_LANE_OK;
}

#define CONTAIN_LANE_SAY_DISCARD_FOLDER "%s %s: is a folder, not a file, so the command is not started"

/**
 * contain_lane_check_discards - Is every --discard a file?
 * @l: the --discard values; @why, @n: the sentence.
 * Return: WPE_CONTAIN_LANE_OK, or _UNAVAILABLE naming the folder.  A folder cannot be shown as the null device.
 */
static int contain_lane_check_discards(const WpeContainList *l, char *why, size_t n)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (contain_is_folder(l->v[i])) {
   wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_DISCARD_FOLDER, WPE_LANE_OPT_DISCARD, l->v[i]);
   return WPE_CONTAIN_LANE_UNAVAILABLE;
  }
 return WPE_CONTAIN_LANE_OK;
}

/**
 * contain_lane_check_swaps - Is the source of every --swap there?
 * @l: the "SRC:DST" values; @why, @n: the sentence.
 * Return: WPE_CONTAIN_LANE_OK, or _MISSING with the sentence.  The target may be made by the sandbox.
 */
static int contain_lane_check_swaps(const WpeContainList *l, char *why, size_t n)
{
 char src[WPE_PATH_SIZE];
 const char *colon;
 size_t i;

 for (i = 0; i < l->n; i++) {
  colon = strchr(l->v[i], ':');
  if (!colon || (size_t)(colon - l->v[i]) >= sizeof src)
   continue;                                 /* the face refused a value of another form */
  memcpy(src, l->v[i], (size_t)(colon - l->v[i]));
  src[colon - l->v[i]] = '\0';
  if (!contain_exists(src)) {
   wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_MISSING, WPE_LANE_OPT_SWAP, src);
   return WPE_CONTAIN_LANE_MISSING;
  }
 }
 return WPE_CONTAIN_LANE_OK;
}

#define CONTAIN_MASK_CLASH_SWAP 2          /* the index of --swap in the lists that contain_lane_mask_clash walks */
#define CONTAIN_LANE_SAY_MASK_CLASH \
 "%s %s and %s %s name the same place or one holds the other, so the mask would be dropped: the command is not started"

/**
 * contain_lane_mask_clash - Does a --mask hide a place the lane asks to use, which would drop the mask?
 * @lane: the lane; @why, @n: the sentence.
 * Return: WPE_CONTAIN_LANE_OK, or _UNAVAILABLE naming the mask and the option it clashes with.
 *
 * What the user gets: "--mask X" together with "--rw X" (or --ro, or --swap X:DST) is refused with both named.
 * The view drops a mask that holds a place it shows, so the command would run with the folder open that the
 * line asked to close.
 */
static int contain_lane_mask_clash(const WpeContainLane *lane, char *why, size_t n)
{
 const char *opts[3] = { WPE_LANE_OPT_RW, WPE_LANE_OPT_RO, WPE_LANE_OPT_SWAP };
 const WpeContainList *lists[3] = { &lane->rw, &lane->ro, &lane->swap };
 char mask[WPE_PATH_SIZE], place[WPE_PATH_SIZE];
 int found;
 size_t i, j, k;

 for (i = 0; i < lane->mask.n; i++) {
  if (!realpath(lane->mask.v[i], mask))
   continue;
  for (k = 0; k < 3; k++)
   for (j = 0; j < lists[k]->n; j++) {
    if (k == CONTAIN_MASK_CLASH_SWAP)
     found = contain_swap_source_real(lists[k]->v[j], place, sizeof place);
    else
     found = realpath(lists[k]->v[j], place) != NULL;
    if (!found || !contain_inside(place, mask))
     continue;
    wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_MASK_CLASH, WPE_LANE_OPT_MASK, lane->mask.v[i], opts[k],
                  lists[k]->v[j]);
    return WPE_CONTAIN_LANE_UNAVAILABLE;
   }
 }
 return WPE_CONTAIN_LANE_OK;
}

/**
 * contain_lane_hides_workspace - Does a --mask hide the workspace itself (or a folder above it)?
 * @lane: the lane.  Return: the first such mask's option, or NULL.
 *
 * The workspace is where the command starts and what it may write: a mask over it is dropped by the
 * view, so the lane would run with less than it asked for.
 */
static const char *contain_lane_hides_workspace(const WpeContainLane *lane)
{
 char mask[WPE_PATH_SIZE], space[WPE_PATH_SIZE];
 size_t i;

 if (!realpath(lane->workspace, space))
  return NULL;
 for (i = 0; i < lane->mask.n; i++)
  if (realpath(lane->mask.v[i], mask) && contain_inside(space, mask))
   return WPE_LANE_OPT_MASK;
 return NULL;
}

/**
 * contain_lane_check_view - Is the lane's profile held in namespaces, when it asks for what only they give?
 * @lane: the lane; @why, @n: the sentence.
 * Return: WPE_CONTAIN_LANE_OK, or _UNAVAILABLE naming the first option it cannot be given.
 *
 * Places, masks and an asked-for "--net off" are shown by the sandbox's view of the system.  Where the
 * lane's profile is not held in namespaces (the cli shape, a system with none, the mode Off) they would
 * be dropped, and a lane is never run with less than it asked for: the start is refused instead.
 * Where only the helper holds the command (no bubblewrap, report "fs=landlock net=off") it restricts the
 * command to the same places and refuses the network, so --rw, --ro and --net off are held; a mask needs a
 * mount and stays refused.
 */
static int contain_lane_check_view(WpeContainLane *lane, char *why, size_t n)
{
 WpeContainSystem sys;
 const char *named = NULL;
 int helper_alone;

 contain_system_for(wpe_contain_lane_profile(lane), &sys);
 lane->reading = sys;
 lane->reading_valid = 1;
 if (contain_in_namespaces(wpe_contain_lane_profile(lane), &sys)) {
  named = contain_lane_hides_workspace(lane);
  if (named)
   wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_MASK_WORKSPACE, named);
  else if (lane->net == WPE_CONTAIN_LANE_NET_ENDPOINT &&
           contain_net_in_force(wpe_contain_lane_profile(lane), &sys) != WPE_CONTAIN_NET_ENDPOINT) {
   named = WPE_LANE_OPT_FORWARD;              /* no network wrapper here: the one port cannot be carried */
   wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_NOT_HELD, named);
  }
  return named ? WPE_CONTAIN_LANE_UNAVAILABLE : WPE_CONTAIN_LANE_OK;
 }
 /* Without the sandbox's mounts a sink, a swapped folder and a forwarded port cannot be held: refused, never dropped. */
 if (lane->discard.n)
  named = WPE_LANE_OPT_DISCARD;
 else if (lane->swap.n)
  named = WPE_LANE_OPT_SWAP;
 else if (lane->net == WPE_CONTAIN_LANE_NET_ENDPOINT)
  named = WPE_LANE_OPT_FORWARD;
 if (named) {
  wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_NOT_HELD, named);
  return WPE_CONTAIN_LANE_UNAVAILABLE;
 }
 helper_alone = contain_in_landlock(wpe_contain_lane_profile(lane), &sys);
 if (lane->rw.n && !helper_alone)
  named = WPE_LANE_OPT_RW;
 else if (lane->ro.n && !helper_alone)
  named = WPE_LANE_OPT_RO;
 else if (lane->mask.n)
  named = WPE_LANE_OPT_MASK;
 else if (lane->net_asked && lane->net == WPE_CONTAIN_LANE_NET_OFF && !helper_alone) {
  /* The kernel is the reason only for a tool command the mode allows: the cli shape and the mode Off
     never had a view, whatever the kernel holds. */
  if (lane->shape != WPE_CONTAIN_SHAPE_CLI && wpe_contain_mode() != WPE_CONTAIN_MODE_OFF) {
   wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_NET_KERNEL, WPE_LANE_OPT_NET " off");
   return WPE_CONTAIN_LANE_UNAVAILABLE;
  }
  named = WPE_LANE_OPT_NET " off";
 }
 if (!named)
  return WPE_CONTAIN_LANE_OK;
 wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_NO_VIEW, named);
 return WPE_CONTAIN_LANE_UNAVAILABLE;
}

/** contain_lane_say - Write the sentence of a lane that cannot be held as asked.  Return: WPE_CONTAIN_LANE_UNAVAILABLE. */
static int contain_lane_say(char *why, size_t n, const char *fmt, const char *first, const char *second)
{
 wpe_fmt_shown(why, n, fmt, first, second);
 return WPE_CONTAIN_LANE_UNAVAILABLE;
}

/**
 * contain_lane_check_held - Does this build hold everything the lane asks for?
 * @lane: the lane; @why, @n: the sentence.
 * Return: WPE_CONTAIN_LANE_OK, or _UNAVAILABLE naming the first option it cannot hold.
 *
 * A lane is never run with less than it asked for: a place that cannot be shown to a profile
 * with no view, a sink or a swapped folder this build has no mount for, and a forwarded port
 * with no proxy behind it are refused, not dropped.
 */
static int contain_lane_check_held(WpeContainLane *lane, char *why, size_t n)
{
 if (lane->net == WPE_CONTAIN_LANE_NET_ENDPOINT && !lane->forward_port)
  return contain_lane_say(why, n, CONTAIN_LANE_SAY_NEEDS, WPE_LANE_OPT_NET " endpoint", WPE_LANE_OPT_FORWARD " PORT");
 if (lane->forward_port && lane->net != WPE_CONTAIN_LANE_NET_ENDPOINT)
  return contain_lane_say(why, n, CONTAIN_LANE_SAY_NEEDS, WPE_LANE_OPT_FORWARD, WPE_LANE_OPT_NET " endpoint");
 return contain_lane_check_view(lane, why, n);
}

/**
 * wpe_contain_lane_check - Can the lane be started as it was asked?
 * @lane: what it asked for; @why, @n: receive the sentence when it cannot.
 * Return: WPE_CONTAIN_LANE_OK, _MISSING (a place is not there) or _UNAVAILABLE (this build cannot hold
 * what it asks).  Nothing is started before this says OK.
 */
int wpe_contain_lane_check(WpeContainLane *lane, char *why, size_t n)
{
 int rc;

 why[0] = '\0';
 lane->reading_valid = 0;
 if (!contain_is_folder(lane->workspace)) {
  wpe_fmt_shown(why, n, CONTAIN_LANE_SAY_NO_FOLDER, WPE_LANE_OPT_WORKSPACE, lane->workspace);
  return WPE_CONTAIN_LANE_MISSING;
 }
 rc = contain_lane_check_places(WPE_LANE_OPT_RW, &lane->rw, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_check_places(WPE_LANE_OPT_RO, &lane->ro, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_check_places(WPE_LANE_OPT_MASK, &lane->mask, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_check_places(WPE_LANE_OPT_DISCARD, &lane->discard, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_check_discards(&lane->discard, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_check_swaps(&lane->swap, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_mask_clash(lane, why, n);
 if (rc == WPE_CONTAIN_LANE_OK)
  rc = contain_lane_check_held(lane, why, n);
 if (rc != WPE_CONTAIN_LANE_OK)
  lane->reading_valid = 0;
 return rc;
}

/**
 * wpe_contain_lane_report - The line a lane prints before its command runs.
 * @lane: what it asked for; @buf, @n: where the line goes.
 *
 * The mode, the shape and then the editor's own report for the profile, so a lane and an editor run
 * are compared by the same words: "mode=standard shape=tool fs=namespaces net=off ...".
 */
void wpe_contain_lane_report(const WpeContainLane *lane, char *buf, size_t n)
{
 WpeContainReport report;
 char line[1024];

 contain_lane = lane;                  /* the report reads the system by the lane's own reading */
 wpe_contain_report(wpe_contain_lane_profile(lane), &report);
 contain_lane = NULL;
 if (lane->net == WPE_CONTAIN_LANE_NET_ENDPOINT && strcmp(report.net, "endpoint") == 0) {
  (void)WPE_FMT_SHOWN(report.net_buf, "endpoint:%ld", lane->forward_port);
  report.net = report.net_buf;
 }
 contain_report_text(&report, line, sizeof line);
 wpe_fmt_shown(buf, n, "mode=%s shape=%s %s", wpe_contain_mode_name(wpe_contain_mode()),
               lane->shape == WPE_CONTAIN_SHAPE_CLI ? "cli" : "tool", line);
}

/** contain_lane_env_apply - Give the command every variable the lane named.  Return: 0, or -1 out of memory. */
static int contain_lane_env_apply(WpeContainPlan *plan, const WpeContainLane *lane)
{
 size_t i;

 for (i = 0; i < lane->env.n; i++)
  if (contain_plan_env_add(plan, lane->env.v[i]) != 0)
   return -1;
 return 0;
}

/**
 * wpe_contain_lane_start - Start a lane's command as its shape says.
 * @lane: what it asked for (checked: wpe_contain_lane_check said OK); @spec: the start (argv; the
 * workspace is the lane's); @c, @ended, @data: as wpe_child_start.
 * Return: as wpe_child_start (-1 with errno, EPERM for a start the containment refuses).
 *
 * The one start of a lane's command: the plan the editor's own commands get, the places and variables
 * of the lane on top, no record kept.  What the user gets: a lane and the editor hold a command by the
 * same code, so a result from one is comparable with the other.
 */
int wpe_contain_lane_start(const WpeContainLane *lane, WpeChildSpec *spec, WpeChild *c,
                           WpeChildEndedFn ended, void *data)
{
 const WpeContainProfile *p = wpe_contain_lane_profile(lane);
 WpeContainPlan plan;
 int rc, err;

 spec->origin = WPE_CHILD_ORIGIN_AI;
 spec->cwd = lane->workspace;
 spec->contain = NULL;
 contain_lane = lane;
 rc = wpe_contain_plan_make(&plan, p, spec);
 err = errno;
 contain_lane = NULL;
 if (rc == 0 && contain_lane_env_apply(&plan, lane) != 0) {
  wpe_contain_plan_free(&plan);
  rc = -1;
  err = ENOMEM;
 }
 if (rc != 0) {
  errno = err;
  return -1;
 }
 spec->contain = &plan.child;
 spec->rest = p->rest;
 spec->reach = p->reach;
 rc = wpe_child_start(spec, c, ended, data);
 err = errno;
 wpe_contain_plan_free(&plan);
 spec->contain = NULL;
 errno = err;
 return rc;
}
