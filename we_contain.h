/* we_contain.h -- how the assistant's children are held.
 *
 * Every program the assistant starts (a tool's command, the edit hook, git for
 * the checkpoint and the review, the `claude` CLI, the hosted engine) goes
 * through wpe_contain_start with the profile of what it is.  The profile
 * decides what the child is given: an environment built from a list instead
 * of the editor's own (the provider keys, the agent sockets and the desktop
 * never reach a command), a program path resolved in the parent from a PATH
 * without hostile entries, a file-size limit, no core file and no way to gain
 * privileges.  The refusal of a start with no profile, and of every start
 * under Strict while the system holds neither files nor network, is the start
 * gate of we_child.c; this file only prepares what the gate and the child
 * read.
 *
 * What this holds today, and what it does not: the environment, the limits
 * and no_new_privs.  The files the user can read, the network, the other
 * processes and the desktop are NOT held yet, and the report says so
 * (fs=none net=uncontrolled).
 *
 * Pure C, no display header: the C tests link it with we_child.c and the fd
 * loop.
 */
#ifndef WE_CONTAIN_H
#define WE_CONTAIN_H

#include <stddef.h>
#include "we_child.h"
#include "we_contain_hold.h"
#include "we_contain_lock.h"
#include "we_gitfacts.h"
#include "we_netroutes.h"
#include "we_path.h"
#include "we_treedrop.h"

/* Room for the sentence that explains an engine's refusal: the fixed words
   (about 170 characters), the program's name and a folder as long as a path
   can be, so the folder is never cut off. */
#define WPE_CONTAIN_NOTE_MAX (WPE_PATH_SIZE + 512)
#define WPE_CONTAIN_STEP_MAX 40           /* a step of a start and an errno, for the trace */

/* How strict the user asked the containment to be (Options > AI, AIContain,
   XWPE_AI_CONTAIN). */
#define WPE_CONTAIN_MODE_STANDARD 0   /* contain as far as this system allows, say what is missing */
#define WPE_CONTAIN_MODE_STRICT   1   /* start nothing the system cannot hold as asked */
#define WPE_CONTAIN_MODE_OFF      2   /* the environment and the limits only; the header says so */

/* Which engine's own login variables a profile keeps. */
#define WPE_CONTAIN_ENGINE_NONE    0  /* a command, the hook, git: no login variable at all */
#define WPE_CONTAIN_ENGINE_CLAUDE  1  /* the claude CLI: ANTHROPIC_*, CLAUDE_CODE_* */
#define WPE_CONTAIN_ENGINE_COMMAND 2  /* the user's own hosted command: OPENAI_* and AIHostEnv */

/* What a profile's files look like from inside its sandbox. */
#define WPE_CONTAIN_VIEW_NONE 0   /* the engines, until their own profiles: not in namespaces */
#define WPE_CONTAIN_VIEW_TOOL 1   /* the system, the workspace, what the user granted; an empty home */
#define WPE_CONTAIN_VIEW_HOOK 2   /* the same, and the formatter settings of the config folder */
#define WPE_CONTAIN_VIEW_GIT  3   /* the same, and the repository's own folders and a scratch folder */
#define WPE_CONTAIN_VIEW_HOST 4   /* an engine until its own view: the user's files as they are (its login is among them),
                                     in processes and a network of its own; only the network is held */

/* What its network looks like from inside. */
#define WPE_CONTAIN_NET_NONE  0   /* not held (no namespaces) */
#define WPE_CONTAIN_NET_OFF   1   /* only loopback, in a network namespace of its own */
#define WPE_CONTAIN_NET_OPEN  2   /* the outside world through pasta; the host, the LAN and the link-local ranges blackholed */
#define WPE_CONTAIN_NET_USER  4   /* the user's own network, as in his terminal: this machine, his LAN, the internet; its files are held all the same */
#define WPE_CONTAIN_NET_ENDPOINT 3 /* one port of the host's loopback, the editor's egress proxy; every other route is a blackhole */

/* Which agent a signed commit reaches. */
#define WPE_CONTAIN_SIGN_NONE 0
#define WPE_CONTAIN_SIGN_SSH  1   /* the ssh agent's socket */
#define WPE_CONTAIN_SIGN_GPG  2   /* gpg's folder and the agent's socket */

/* One kind of assistant child. */
typedef struct WpeContainProfile {
 const char *name;               /* "tool", "hook", "git", "git-commit", ... */
 int engine;                     /* WPE_CONTAIN_ENGINE_*: whose login variables it keeps */
 int keeps_ssh_agent;            /* SSH_AUTH_SOCK is kept: a commit signed with ssh */
 int path_skips_workspace;       /* PATH entries inside the workspace are dropped: an
                                    engine must never run a program the workspace planted */
 WpeChildRestPolicy rest;       /* what becomes of what its group leaves running: a
                                    command the model chose keeps a background job
                                    until the editor ends; the editor's own helpers
                                    leave nothing */
 WpeChildReach reach;            /* how far an end of it goes */
 int view;                      /* WPE_CONTAIN_VIEW_*: the files it sees */
 int net;                        /* WPE_CONTAIN_NET_*: the network it is given */
 int signing;                    /* WPE_CONTAIN_SIGN_*: the agent a commit reaches */
 int with_git;                   /* the command is flagged as git work: git's own data is writable
                                    (its config, hooks and the like stay read-only); without it
                                    every repository is read-only as a whole */
 int facts;                      /* WPE_CONTAIN_FACTS_*: git is asked what it reads and runs; it is given
                                    the editor's own GIT_CONFIG_* variables and no override of the hooks
                                    folder, so its answer is the user's git's */
 int git_form;                   /* WPE_CONTAIN_FORM_*: how the editor's own git sees the repository */
 int endpoint;                   /* WPE_CONTAIN_ENDPOINT_*: what a network of kind ENDPOINT reaches */
 int home_read;                  /* the user's home is shown read-only, its credential places hidden (the hooks form only) */
 int git_front;                  /* a hosted session: its git is the helper under that name, which sees a line before it runs */
} WpeContainProfile;

/* What the one forwarded port of an ENDPOINT network leads to. */
#define WPE_CONTAIN_ENDPOINT_PROXY  0   /* the egress proxy: the provider's hosts on 443, with the session's credential */
#define WPE_CONTAIN_ENDPOINT_OLLAMA 1   /* the Ollama filter: the inference requests of the user's local model server, no secret */
#define WPE_CONTAIN_ENDPOINT_LANE   2   /* a lane's own port (xwpe-contain --forward): whatever listens there, nothing for the editor to serve */

/* The forms of the editor's own git (design 1.11).  In every form but the
   hooks form the work tree is read-only, and no form has a real writable git
   folder together with a writable work tree: in the hooks form both are shown
   as overlays whose writes are dropped with the run. */
#define WPE_CONTAIN_FORM_NONE   0   /* not an editor git (a command of the assistant, an engine) */
#define WPE_CONTAIN_FORM_READ   1   /* reads, facts and the checkpoint: the git folder read-only; every write goes to the run's scratch folder */
#define WPE_CONTAIN_FORM_COMMIT 2   /* the user's commit from the review: the git folder writable where git keeps data, and the watch looks after it; no hook runs */
#define WPE_CONTAIN_FORM_HOOKS  3   /* the user's hooks at `c`: the workspace and the git folder are both writable in a private copy
                                       (an overlay) that is dropped with the run; the user's hooks run as git finds them */

#define WPE_CONTAIN_FACTS_NONE 0
#define WPE_CONTAIN_FACTS_REPO 1   /* inside a repository, in the git view */
#define WPE_CONTAIN_FACTS_USER 2   /* outside any repository: the user's own config files, listed */

extern const WpeContainProfile wpe_contain_tool;          /* run_command, list_dir, grep, glob, Build & fix */
extern const WpeContainProfile wpe_contain_tool_web;      /* the same while the web switch is on: the network is open */
extern const WpeContainProfile wpe_contain_tool_git;      /* a command flagged as git work (with_git) */
extern const WpeContainProfile wpe_contain_tool_web_git;  /* the same while the web switch is on */
extern const WpeContainProfile wpe_contain_hook;          /* the post-edit hook */
extern const WpeContainProfile wpe_contain_git;           /* the checkpoint and the review's git reads */
extern const WpeContainProfile wpe_contain_git_commit;    /* the review's stage and commit, with hooks off */
extern const WpeContainProfile wpe_contain_git_hooks;     /* the user's hooks at `c`, in a private copy of the workspace and the git folder */
extern const WpeContainProfile wpe_contain_git_hooks_own; /* the same, asked for by the user after his hooks failed: with his own network and his home to read */
/* Can this system make the private copy the hooks form runs in?  1 when it can.  Where it cannot (macOS,
   a Linux without bubblewrap or with containment off, a folder mounted below the @workspace, given by its real
   path) the hooks are not run, and no start of that form is made unless the user agreed to it: they would run
   on the user's own files. */
int wpe_contain_hooks_copy_held(const char *workspace);
/* Allow (1) or stop allowing (0) the hooks form to start with no copy, on the user's own files.  Only the
   review's commit sets it, around the one start the user answered a question about. */
void wpe_contain_hooks_real_files(int on);
extern const WpeContainProfile wpe_contain_git_commit_ssh;/* the same, signing with ssh: the agent's socket is kept */
extern const WpeContainProfile wpe_contain_git_commit_gpg;/* the same, signing with gpg: its folder and agent are kept */
extern const WpeContainProfile wpe_contain_git_facts;     /* the review's question to git inside a repository */
extern const WpeContainProfile wpe_contain_git_facts_user;/* the same outside one: the user's own config files */
extern const WpeContainProfile wpe_contain_probe;       /* the editor's own question to the system, never a user's command */
extern const WpeContainProfile wpe_contain_cli_text;      /* the `claude -p` backend */
extern const WpeContainProfile wpe_contain_host_claude;   /* the hosted engine, built-in argv */
extern const WpeContainProfile wpe_contain_cli_text_web;  /* the `claude -p` backend while the web switch is on: the open network */
extern const WpeContainProfile wpe_contain_host_claude_web; /* the hosted engine while the web switch is on */
extern const WpeContainProfile wpe_contain_host_command;  /* the hosted engine, the user's command, with AIEgressHosts set */
extern const WpeContainProfile wpe_contain_host_command_own;  /* the same with no list: it has the user's own network */
/* The one that applies now: the user's command has the network of his terminal until he writes something in
   AIEgressHosts, which narrows it to those hosts (also when none of the words is a host: it is then closed). */
const WpeContainProfile *wpe_contain_host_command_now(void);
extern const WpeContainProfile wpe_contain_local_model;   /* an engine that talks to a model server on this machine: its network reaches only the Ollama filter */

/* The names of the environment variables every profile drops, whatever the
   lists say, are in we_contain.c; the engines keep their own login. */

/* The one test seam, read from the environment only (never from a config
   file, so a project folder cannot set it).  It keeps variables whose names
   begin with the suites' stub prefix (XWPE_STUB_) and nothing else, and the
   report names it when set. */
#define WPE_CONTAIN_ENV_PASS     "XWPE_AI_CONTAIN_PASS_ENV"   /* stub name prefixes the list keeps */
/* The user's own settings, each shadowing its config key. */
#define WPE_CONTAIN_ENV_PATH_OK  "XWPE_AI_CONTAIN_PATH_ALLOW" /* AIContainPathAllow: folders an engine's PATH keeps inside the workspace */
#define WPE_CONTAIN_ENV_MODE     "XWPE_AI_CONTAIN"            /* strict | standard | off */
#define WPE_CONTAIN_ENV_LOOKUPS  "XWPE_AI_CONTAIN_LOOKUPS"    /* AIContainLookups: on | off, names looked up in commands on the open network */
#define WPE_CONTAIN_ENV_KEEP     "XWPE_AI_CONTAIN_ENV"        /* names every profile keeps */
#define WPE_CONTAIN_ENV_HOST     "XWPE_AI_HOST_ENV"           /* names the host command keeps */
#define WPE_CONTAIN_ENV_FSIZE    "XWPE_AI_CONTAIN_FSIZE"      /* the file-size limit in bytes (K, M, G) */
#define WPE_CONTAIN_ENV_READ     "XWPE_AI_CONTAIN_READ"       /* AIContainRead: folders every namespace shows read-only */
#define WPE_CONTAIN_ENV_HOST_READ  "XWPE_AI_HOST_READ"        /* AIHostRead: folders the host command reads (read-only) */
#define WPE_CONTAIN_ENV_HOST_WRITE "XWPE_AI_HOST_WRITE"       /* AIHostWrite: folders the host command reads and writes */
#define WPE_CONTAIN_ENV_EGRESS_HOSTS "XWPE_AI_EGRESS_HOSTS"   /* AIEgressHosts: the hosts the user adds to what an engine may reach */
/* The test seam of the egress proxy, read from the environment only (never from a config
   file): "<host>=127.0.0.1:<port>" sends that one listed name to a listener of the test's own,
   the only exception to the refusal of local addresses.  The report names it when set. */
#define WPE_CONTAIN_ENV_EGRESS_SEAM "XWPE_AI_EGRESS_TEST_UPSTREAM"
/* Two more of the same kind, in milliseconds: how long a tunnel may be silent, and how long a
   request may take to arrive or a host to answer, so a test does not wait for the real limits
   (two minutes and fifteen seconds).  They only shorten; a value that is not a positive number
   is ignored.  The report names them when set. */
#define WPE_CONTAIN_ENV_EGRESS_IDLE_MS  "XWPE_AI_EGRESS_TEST_IDLE_MS"
#define WPE_CONTAIN_ENV_EGRESS_SETUP_MS "XWPE_AI_EGRESS_TEST_SETUP_MS"
/* The test seam that gives the claude backend's profile the local-model endpoint (the Ollama
   filter instead of the proxy), so the filter is exercised before an engine that selects it
   exists.  The one value is "ollama"; read from the environment only, and the report names it
   when set. */
#define WPE_CONTAIN_ENV_ENDPOINT        "XWPE_AI_CONTAIN_TEST_ENDPOINT"
#define WPE_CONTAIN_ENDPOINT_NAME_OLLAMA "ollama"
/* The test seam that makes the system answer with less than it has, read from
   the environment only.  "none": no namespaces (the environment and limits
   only), "no-pasta": no way to open the network, "naive-pid1": the sandbox
   without the helper as its first process (the end of a command is then
   reported the way the wrapper reports it, which the end-ladder rows catch).
   The report names it when set. */
#define WPE_CONTAIN_ENV_FORCE    "XWPE_AI_CONTAIN_FORCE"
#define WPE_CONTAIN_ENV_SWAP     "XWPE_AI_CONTAIN_SWAP"   /* test seam: "<before|after>:<place>:<target>", one swap of a place for a link (test runs only) */
#define WPE_CONTAIN_ENV_HELPER   "XWPE_AI_CONTAIN_HELPER" /* test seam: the helper to run instead of the one found, so a row can put it where a command can write it */
#define WPE_CONTAIN_FORCE_NONE      "none"
#define WPE_CONTAIN_FORCE_NO_PASTA  "no-pasta"
#define WPE_CONTAIN_FORCE_NAIVE_PID1 "naive-pid1"
#define WPE_CONTAIN_FORCE_NO_LAYERS "no-layers"   /* bubblewrap or the kernel can lay no layer over a build tool's cache */
#define WPE_CONTAIN_FORCE_LAYERS    "layers"      /* ... or can, for a unit row whose view is never started */
/* "no-bwrap": the system without bubblewrap, so the second layer alone (the
   helper's Landlock and seccomp, on the host's own paths) is what holds the
   command.  "abi=N": the helper uses no more of Landlock than version N, as an
   older kernel would: it masks what this kernel has, it is not an older
   kernel.  "landlock=none" and "seccomp=none": the helper loads no Landlock
   rules, or no system call filter, as on a build or a kernel without them.
   "start-abi=N": only the start of a command (not the helper's probe of the
   system) is capped at version N, so the helper meets a system the editor
   did not expect.  Words are comma separated: "no-bwrap,abi=5".
   "helper-word" (or "helper-word=N"): the helper writes one (N) fixed line on
   its own stream before the command starts, so a row can tell the words of the
   sandbox's programs from the command's output.
   "helper-noexec": the session's copy of a helper that lies where a command can
   write it cannot be run, as in a private folder of this run mounted noexec. */
#define WPE_CONTAIN_FORCE_NO_BWRAP   "no-bwrap"
#define WPE_CONTAIN_FORCE_ABI        "abi="
#define WPE_CONTAIN_FORCE_START_ABI  "start-abi="
#define WPE_CONTAIN_FORCE_NO_LANDLOCK "landlock=none"
#define WPE_CONTAIN_FORCE_NO_FILTER  "seccomp=none"
#define WPE_CONTAIN_FORCE_PROBE_HOLD "probe-hold="   /* "probe-hold=<fifo>": the probe beside the editor reads a byte from the fifo before it starts */
#define WPE_CONTAIN_FORCE_HELPER_WORD "helper-word"
#define WPE_CONTAIN_FORCE_HELPER_NOEXEC "helper-noexec"
#define WPE_CONTAIN_FORCE_OLD_PASTA "old-pasta"   /* a pasta that refuses the options that forward names */

/* The file-size limit: large enough for a big link or a debug build, small
   enough to stop `yes > f`.  0 given by the user means no limit. */
#define WPE_CONTAIN_FSIZE_DEFAULT (8ULL * 1024 * 1024 * 1024)

/* Settings from the user's own config file (the keys are user-only). */
void wpe_contain_mode_set(int mode);
int  wpe_contain_mode_from_name(const char *name);
const char *wpe_contain_mode_name(int mode);
int  wpe_contain_mode(void);               /* the effective mode: the environment wins */
int  wpe_contain_mode_file(void);          /* the mode the file chose, for saving */
void wpe_contain_lookups_set(int on);      /* AIContainLookups: the file's choice (on is the default) */
int  wpe_contain_lookups_from_name(const char *name);   /* "on", "1", "yes", "true" or nothing is 1; any other word is 0 (off) */
const char *wpe_contain_lookups_name(int on);           /* "on" or "off", as the config file writes it */
/* The first value that was no known word, as it was read (the file's line or the variable), once: 1 and the
   word in @word, then 0.  The value was read as off; the pane says so. */
int  wpe_contain_lookups_unread(char *word, size_t n);
int  wpe_contain_lookups(void);            /* the effective choice: the environment wins */
int  wpe_contain_lookups_file(void);       /* what the file chose, for saving */
/* The word the header gives the web switch: "web", or "web(addresses)" when the network is open and
   a command cannot look names up (the user turned lookups off, or the system has nothing to forward). */
const char *wpe_contain_web_word(void);
/* The first file the command line of the latest host view names that exists on the user's side and is not in the
   view, written as he wrote it (the home as ~); "" when none, or when it cannot be told (a word that is the value
   of an option is not blamed).  ~, $HOME and a relative path are read for the sentence only, never for the view.
   The words of an engine that ended at its start name it. */
const char *wpe_contain_not_shown(void);
/* The folder of that file, whole, in @out; the return is 1 when adding it to AIHostRead would be taken (it is not the
   home, not a place the credentials are kept in, not a place the gate refuses), 0 when the file must move to a folder
   of its own first.  Only the program of the command line and, for an interpreter, its script are ever named. */
int wpe_contain_not_shown_folder(char *out, size_t n);
/* Will a command held as @p have the open network (what the system gives it counted: no pasta, no network)? */
int wpe_contain_net_open(const WpeContainProfile *p);
/* Can the editor run a command of its own with the network closed on this system?  0 where nothing holds the
   network (the sandbox is off or forced off, macOS, the BSDs): there a command has the machine's network, the
   web switch whatever it says. */
int wpe_contain_net_can_close(void);
void wpe_contain_keep_names_set(const char *names);   /* AIContainEnv, comma separated, or NULL */
void wpe_contain_host_names_set(const char *names);   /* AIHostEnv, comma separated, or NULL */
void wpe_contain_path_allow_set(const char *folders); /* AIContainPathAllow, colon separated, or NULL */
const char *wpe_contain_path_allow_file(void);
void wpe_contain_read_set(const char *folders);       /* AIContainRead, colon separated, or NULL */
const char *wpe_contain_read_file(void);              /* what the file said, for saving */
void wpe_contain_host_read_set(const char *folders);  /* AIHostRead, colon separated, or NULL */
const char *wpe_contain_host_read_file(void);         /* what the file said, for saving */
void wpe_contain_host_write_set(const char *folders); /* AIHostWrite, colon separated, or NULL */
const char *wpe_contain_host_write_file(void);        /* what the file said, for saving */

/* Why an engine's program was not found when it sits in a workspace folder
   its PATH drops: 1 and the sentence in @buf, else 0. */
/* The real path of the program the engine's start would run (malloc'd), NULL when its PATH does not find it. */
char *wpe_contain_engine_program(const WpeContainProfile *p, const char *name, const char *workspace);
int  wpe_contain_engine_note(const WpeContainProfile *p, const char *name,
                             const char *workspace, char *buf, size_t n);
const char *wpe_contain_keep_names_file(void);        /* what the file said, for saving */
const char *wpe_contain_host_names_file(void);
unsigned long long wpe_contain_fsize_from_text(const char *text, int *ok);

#define WPE_CONTAIN_LANDLOCK_TEXT 96
/* What a profile holds on this system, printable: the same struct the status
   line, the notice and the tests read. */
typedef struct {
 const char *fs;                 /* none | namespaces | landlock | seatbelt(deny-list) */
 const char *net;                /* uncontrolled | off | endpoint | open */
 const char *ipc;                /* none | netns | ... */
 const char *pid;                /* none | ns */
 const char *privs;              /* nonewprivs | none */
 const char *landlock;           /* none | <abi> */
 const char *seccomp;            /* none | libseccomp | table */
 const char *credentials;        /* reachable(files) | inside(env) | none */
 char pass[96];                  /* the PASS_ENV prefixes in force, or "" */
 char refused[96];               /* the PASS_ENV prefixes the builder refused, or "" */
 char forced[32];                /* the test seam's word when set, or "" */
 char egress_seam[256];          /* the egress proxy's test seams (WPE_CONTAIN_ENV_EGRESS_*) that are set, as "NAME=value ...", or "" */
 char why[320];                  /* why the files are not held on this system (the
                                    sysctl, the missing package), or "" */
 char unchecked[96];             /* what a sandbox that is held still cannot do, as a sentence
                                    (WPE_CONTAIN_UNCHECKED_NO_HELPER), or "" */
 int held;                       /* 1 when the files and the network are both held */
 const char *git;                /* "" | rw (git work) | ro (a repository is read-only as a whole) */
 char landlock_buf[WPE_CONTAIN_LANDLOCK_TEXT]; /* what `landlock` points at when the helper reports a version:
                                    "11", or "2(lacks truncate,ioctl-dev,...)" for an older kernel */
 char dns[80];                   /* the open network's names: "" when they resolve, "off" when the user
                                    turned lookups off, "none(<why>)" when no resolver can be forwarded */
 const char *signal;             /* ns | landlock-scope | none: who stops a command signalling the user's programs */
 const char *dev;                /* own | minimal | host: the device files a command sees */
 char holds[WPE_HOLDS_TEXT_MAX]; /* the holds this start has, measured by the helper (we_contain_proto.h), "" when none */
 char net_buf[40];               /* what `net` points at for the step without bubblewrap */
 char ipc_buf[24];               /* ... and `ipc` */
} WpeContainReport;

/* What the open network gives a command for names (one decision for the view, the report and the notice). */
#define WPE_CONTAIN_DNS_OFF     0   /* addresses only: the setting says so (a view built by hand is this too) */
#define WPE_CONTAIN_DNS_FORWARD 1   /* names resolve through one forwarded address to the host's first IPv4 resolver */
#define WPE_CONTAIN_DNS_NONE    2   /* the editor cannot forward one: dns.why says why */
#define WPE_CONTAIN_DNS_HOST    16  /* "255.255.255.255" with its end */
typedef struct {
 int mode;                             /* WPE_CONTAIN_DNS_* */
 char host[WPE_CONTAIN_DNS_HOST];      /* FORWARD: the host's resolver, as pasta is told it */
 const char *why;                      /* NONE: a fixed phrase */
 int sealed;                           /* the command reads our file or nothing as /etc/resolv.conf: the network may stay open */
 int applies;                          /* the profile's network is the open one, so names are judged */
 char file[WPE_PATH_SIZE];             /* the resolver file the command is shown, "" for none */
 char target[WPE_PATH_SIZE];           /* where it is bound inside */
} WpeContainDns;
/* What the watch after a command set aside since the last call, as lines
   (malloc'd; NULL when nothing), and the look at commands that ended without
   being reported (let go, time limit, the editor leaving). */
char *wpe_contain_notes_take(void);
/** wpe_contain_note - Add @line to those lines and have them shown from the loop, so what the editor did for
 *  a hosted session is read while it goes on. */
void wpe_contain_note(const char *line);
/* Call @fn from the loop when a hosted session has made such lines, while it goes on or at its end (NULL: none). */
typedef void (*WpeContainToldFn)(void);
void  wpe_contain_told_set(WpeContainToldFn fn);
/* The editor's quit begins: from now lines are kept for the next editor, which says them. */
void  wpe_contain_leaving(void);
/* Is the workspace (NULL: the editor's) inside a bigger repository? Git work is refused there. */
int wpe_contain_in_outer_repo(const char *workspace);
/* The top folder of the repository the editor's workspace lies inside, into @buf of @n bytes.  Return: 1, or 0
   when there is none above the workspace or its name does not fit or cannot be shown on one line. */
int wpe_contain_outer_repo_top(char *buf, size_t n);
/* Does git work run in the current folder, below the top of its repository, once the user has allowed the top to be
   read?  0 where it stays refused: a linked worktree, a submodule, a home kept as a repository. */
int wpe_contain_outer_git_may_run(void);
/* Do commands see the whole repository above the current folder now: its top was allowed to be read, or no sandbox
   holds their files?  Then there is nothing to offer when git finds no repository in some other folder. */
int wpe_contain_outer_top_shown(void);
#define WPE_CONTAIN_OUTER_REPO_REFUSAL \
 "[AI] git work needs the repository above this folder to be readable: list its top folder with list_dir " \
 "and choose \"Yes for this folder\" (or add it to AIContainRead), then run the command again"
/* The same place, where reading the top cannot be allowed: a linked worktree or a submodule, the home. */
#define WPE_CONTAIN_OUTER_SHUT_REFUSAL \
 "[AI] git work is not available in a folder of this bigger repository; commit with the review's c, " \
 "or open the repository's top folder"
/* How the refusal of a branch change below the top starts, before "; open <top> to change to it". */
#define CONTAIN_GIT_OUTSIDE_WORDS "this branch changes files outside the opened folder"
#define WPE_CONTAIN_PARTIAL_REFUSAL \
 "[AI] git work is not available here: the workspace is larger than the editor can check for repositories, or has a folder of another disk or of the network in it."
#define WPE_CONTAIN_REFTABLE_REFUSAL \
 "[AI] git work is not available in this repository: it keeps its refs in a format the editor cannot check yet."
#define WPE_CONTAIN_NO_STATE_REFUSAL \
 "[AI] git work is not available: the editor has no state folder to keep a record of the command in."
/* Why git work (a command flagged with_git) cannot start in the workspace
   (NULL: the editor's): one of the lines above, or NULL when it can. */
const char *wpe_contain_git_work_refusal(const char *workspace);
/* Is the git scan of the workspace partial (a bound stopped it: repositories
   beyond it are neither protected nor reported)? */
int wpe_contain_git_scan_partial(const char *workspace);
void  wpe_contain_watch_flush(void);
/* A way into the watch's look, for the tests only: @fn runs inside the look at
   the end of a run, while the watch holds the lease token, so a test can start
   the watch's own git run from there.  NULL takes it out. */
typedef void (*WpeContainWatchHook)(void *data);
/* Look at the journals that editors which ended without their end left in the
   state folder, once per state folder, and say what was set aside (the lines
   come out of wpe_contain_notes_take).  Every start of an assistant command
   does this first; the assistant's window may do it earlier, so the user
   hears it when the editor starts. */
void  wpe_contain_journals_replay(void);
void  wpe_contain_watch_hook_set(WpeContainWatchHook fn, void *data);

/* The look is the layer's check of what a command left: the watch's questions to git, before a
   command (the index), after it (what it left) and for a record an ended editor left.  The
   assistant says to the layer how to wait for it: one family, one stop, one time limit.  With no
   waiter set (the layer's own tests) a look is never open and nothing is refused for one. */
#define WPE_CONTAIN_LOOK_BEFORE  0     /* the index before a command */
#define WPE_CONTAIN_LOOK_AFTER   1     /* what a command left */
#define WPE_CONTAIN_LOOK_REPLAY  2     /* what an editor that ended left */
#define WPE_CONTAIN_LOOK_LEAVING 3     /* what a command left, looked at while the editor leaves */

#define WPE_CONTAIN_LOOK_NONE    0     /* no look is open */
#define WPE_CONTAIN_LOOK_WHOLE   1     /* nobody stopped it and no question ran out of time */
#define WPE_CONTAIN_LOOK_STOPPED 2     /* Esc, or the editor's end */
#define WPE_CONTAIN_LOOK_LATE    3     /* a question ran out of time */

/* How the assistant's wait for a command the editor let go ended (the waiter's wait_for). */
#define WPE_CONTAIN_WAIT_OVER    0     /* the layer set the flag it was given: the wait is over */
#define WPE_CONTAIN_WAIT_STOPPED 1     /* Esc, or the editor's end: the start is not made */

typedef struct {
 /* Waits on the loop, as every other wait of the assistant does (the box after its quiet second, Esc,
    the display), until the flag the layer gives through @bind is set.  The layer sets it when the view
    is free, when a running command takes it, or when the bound runs out.  NULL: the layer waits on the
    loop itself, with no box and no key. */
 int  (*wait_for)(void (*bind)(int *done));
 void (*look_begin)(int when);   /* a look begins: WPE_CONTAIN_LOOK_BEFORE .. _LEAVING */
 int  (*look_end)(void);         /* leaves the innermost look; WHOLE, STOPPED or LATE */
 int  (*look_state)(void);       /* the innermost look as it stands, not left; NONE when none is open */
 int  (*look_own)(void);         /* non-zero: the start being made now is a question of the innermost look */
} WpeContainLookWaiter;
void wpe_contain_look_waiter_set(const WpeContainLookWaiter *w);

/* The caller is about to let the command whose shell is @pid go (Esc, the end
   of the task, a wait that ran out): its end is on the owner's ladder with
   nobody called back, so the look at what it left runs from the loop as soon
   as its session is gone, not at the next start, review or exit. */
void  wpe_contain_run_let_go(pid_t pid);
/* As above for an engine's child: the run ends from the loop, never inside the call. */
void  wpe_contain_engine_let_go(pid_t pid);
/* The editor's own end (a quit, SIGTERM, SIGHUP): end the whole session of
   every command still running, wait on the loop with the editor's other
   children until wpe_contain_sessions_gone, then look at what each left. */
void  wpe_contain_end_sessions(void);
int   wpe_contain_sessions_gone(void);
void  wpe_contain_finish_runs(void);
/* The pane sentence for it, or NULL when names resolve. */
const char *wpe_contain_dns_line(char *buf, size_t n);

/* The egress proxy the endpoint network reaches (we_ai_egress.c), one per editor: made at the first
   start that needs it, on the editor's own loop, and closed at the editor's end.  A command in the
   endpoint network reaches the provider's hosts through it, on port 443, with the session's
   credential, and nothing else.  Start returns 0, or -1 when the proxy could not be opened.  The
   port is 0 and the credential "" while it is not running.  Open is how many tunnels and requests
   are in progress. */
/* There are two proxies, because the two kinds of engine have different lists: the Claude engines'
   (the built-in hosts and the user's) and the user's own hosted command's (the user's alone, since
   the editor cannot know its hosts).  @p names the profile the proxy is for. */
int wpe_contain_egress_start(const WpeContainProfile *p);
void wpe_contain_egress_stop(void);
/* The hosts the user adds (AIEgressHosts: names, comma separated; NULL for none), copied as the
   file said them.  A proxy that is running takes the new list at once; XWPE_AI_EGRESS_HOSTS
   (WPE_CONTAIN_ENV_EGRESS_HOSTS) shadows it for the session.  Entries that are not host names
   are dropped when the list is used (wpe_egress_hosts_clean) and wpe_contain_egress_note says so. */
void wpe_contain_egress_hosts_set(const char *list);
const char *wpe_contain_egress_hosts_file(void);   /* what the file said, for saving */
/* Who writes the line that names a host an engine was kept from (the assistant's pane); NULL for nobody.  A
   host is said once a session, and after eight of them one line says the rest are in the trace. */
#define WPE_CONTAIN_REFUSED_LINE_MAX 200
void wpe_contain_refused_say_set(void (*say)(const char *line));
/* What the user needs to hear before an engine of profile @p runs: that no host is named for the
   hosted command (it then has no network), and which entries of AIEgressHosts were dropped and why.
   Return: @buf, or NULL when there is nothing to say. */
const char *wpe_contain_egress_note(const WpeContainProfile *p, char *buf, size_t n);
int wpe_contain_egress_port(const WpeContainProfile *p);
const char *wpe_contain_egress_credential(const WpeContainProfile *p);
int wpe_contain_egress_open(const WpeContainProfile *p);

/* The Ollama filter the endpoint network of a local-model engine reaches (we_ai_egress.c), one per
   editor, made at the first start that needs it and closed at the editor's end.  It relays only
   the inference requests (chat, completions, models, generate, tags, show) to the user's model
   server, and needs no credential.  @fn gives that server's address now (the editor's AIEndpoint);
   without it the default http://localhost:11434 is used.  Start returns 0, or -1 when the filter
   could not be opened.  The port is 0 while it is not running. */
void wpe_contain_ollama_endpoint_set(const char *(*fn)(void));
int wpe_contain_ollama_start(void);
void wpe_contain_ollama_stop(void);
int wpe_contain_ollama_port(void);

void wpe_contain_report(const WpeContainProfile *p, WpeContainReport *r);
void wpe_contain_report_line(const WpeContainProfile *p, char *buf, size_t n);
/* The pane header's word: "contained" when every command the assistant starts
   is held; with what the engine in use has behind it when the tools, hook and git are held and the
   engine is not (@engine: 0 for none, 1 for an engine with its login in
   the user's home, 2 for the user's own hosted command, which is held where it
   is sandboxed, 3 for such an engine as the hosted agent), "UNCONTAINED" when the commands are not held.
   A hosted agent on a system that cannot sandbox it runs as in a terminal: "not sandboxed". */
#define WPE_CONTAIN_WORD_BARE        "not sandboxed"
#define WPE_CONTAIN_WORD_NOT         "UNCONTAINED"
#define WPE_CONTAIN_WORD_NO_HELPER   "contained (no helper)"
#define WPE_CONTAIN_WORD_ENGINE_FREE "contained (engine: as in your terminal)"
#define WPE_CONTAIN_WORD_FILES       "contained (files; your network)"
#define WPE_CONTAIN_IN_USE_HOSTED  3
#define WPE_CONTAIN_IN_USE_NONE    0
#define WPE_CONTAIN_IN_USE_ENGINE  1
#define WPE_CONTAIN_IN_USE_COMMAND 2
const char *wpe_contain_word(int engine);
/* What the report's "pid" says of a sandbox whose first process is not the helper. */
#define WPE_CONTAIN_PID_UNSUPERVISED "ns(unsupervised)"
/* What the report says of a sandbox with no helper: the folders it shows are the ones bubblewrap
   bound, and nothing looks at them again inside before the command runs. */
#define WPE_CONTAIN_UNCHECKED_NO_HELPER "places are not checked (xwpe-contain is missing)"
/* The same when a helper was found but this session cannot run it (its own copy cannot be run). */
#define WPE_CONTAIN_UNCHECKED_COPY "places are not checked (the session's copy of xwpe-contain cannot be run)"
/* The line under the Containment radio in Options > AI: what this system can
   hold ("this system: namespaces, landlock 6, seccomp (libseccomp), pasta"),
   the package to install for a tool it lacks, "none (<system>): environment
   and limits only" when it holds nothing.  A line that does not fit @n ends in
   "...".  The first form reports what a system measured (the tests give their
   own); it starts nothing. */
#define CONTAIN_PROBE_LINE_MAX 160
/* The bytes of the line that fit the row under the Containment radio in Options > AI. */
#define CONTAIN_PROBE_DIALOG_MAX 67
void wpe_contain_probe_line(char *buf, size_t n);
/* 1 while a command of the assistant that nobody stopped holds the workspace: a start that
   needs it now is refused, and says so in what that command prints.  Only reads. */
int  wpe_contain_command_in_workspace(void);
/* The lines the Containment info row prints, index 0 up; returns 0 past the last. */
int  wpe_contain_info_line(int index, char *buf, size_t n);
/* The one sentence the pane says, in the error colour, before the first
   command of a session: what is held and what is not.  Returned once, and
   again for an engine when its network changes (the _web_ form below); NULL
   afterwards (and for a session that already said it), and NULL when
   everything @engine needs is held (the status flash says it then). */
const char *wpe_contain_notice_once(char *buf, size_t n, int engine);   /* @engine as for wpe_contain_word */
/* The same for a session whose web switch is @web: an engine started while it is on has the open network and no
   proxy, and the sentence says that and not that its network reaches only its provider. */
const char *wpe_contain_notice_web_once(char *buf, size_t n, int engine, int web);
/* The line the status row flashes at the first command of a session whose
   profile is held: "contained: namespaces, net off".  @buf, or NULL when the
   tool profile is not held; "not sandboxed" when @engine is the hosted command and it runs bare. */
const char *wpe_contain_flash_line(char *buf, size_t n, int web, int engine);
void wpe_contain_notice_reset(void);      /* the tests: say it again */
/* The note for the profile @p of a hosted program (the claude CLI, the hosted engine, AIHostCommand) that
   starts with no sandbox because this system cannot give one: it runs as it would in a terminal, and on
   Linux the note names what to install.  Said once per session: 0 afterwards, for a profile that is held,
   and when the user's own file says Off. */
int wpe_contain_hosted_note_once(const WpeContainProfile *p, char *buf, size_t n);
/* The note for a home the user listed to read (AIContainRead or a granted folder, or AIHostRead when
   @engine is WPE_CONTAIN_IN_USE_COMMAND): it is shown read-only and the credential places stay hidden,
   and the note names them.  Said once per session: 1 with the text in @buf, then 0. */
int wpe_contain_home_note_once(int engine, char *buf, size_t n);
/* The user listed a place where credentials are kept (~/.ssh, ~/.gnupg, ...) in AIContainRead or a
   granted folder: it stays shown to the assistant's commands, and the pane says so in one line.
   Said once per session: 1 with the text in @buf, then 0.  The hosted command's AIHostRead keeps
   refusing such a place, so it has no note. */
int wpe_contain_credential_note_once(int engine, char *buf, size_t n);
/* The names the user listed in AIContainEnv or AIHostEnv that are of the class never given to a command
   (what the loader, a shell or an interpreter reads to load or run code): the line says which, and why.
   _note: 1 with the line in @buf when there is any; _note_once: the same, once per session, then 0. */
int wpe_contain_env_refused_note(char *buf, size_t n);
int wpe_contain_env_refused_note_once(char *buf, size_t n);
/* The note for a program on the PATH that is a link out of its own folder tree (or into a settings or
   credential folder on the way): the command was not shown where it leads, and the note names that
   folder, the link, and the key to list it under (AIHostRead for the hosted command, AIContainRead
   for the assistant's commands).  For the trace, once per session, after the first start that left one
   out: 1 with the text in @buf, then 0. */
int wpe_contain_link_note_once(char *buf, size_t n);
/* The same for the one program a command asked for and did not find because it lies behind such a link: its
   folder alone.  @p: what the command ran under (wpe_contain_git for the checkpoint's git); @command: its line, or
   NULL; @words: what it printed and nothing else, or NULL; @status: how it ended.  The sign is a sentence of a
   shell, git or make that names the program; after status 0, when a text it printed may hold one, only for a program
   its line names.  In another language than English it is the program's place in the line that says why the command
   ended, and when nothing was printed about a missing program, status 127 and the program's name in the command's
   line.  1 with the text in @buf, once per program and session; call again for the next one until 0. */
int wpe_contain_link_missed(const WpeContainProfile *p, const char *command, const char *words, int status,
                            char *buf, size_t n);
#define WPE_CONTAIN_LINKS_MISSED_MOST 3    /* lines of one command: its output may name more than it asked for */
/* The note for a system where no private layer can be laid over the caches of the build tools: they are
   read-only, so a build that must write there fails, and the note names the tools whose cache he has.
   Said once per session, after the first start that showed one so: 1 with the text in @buf, then 0. */
int wpe_contain_caches_note_once(char *buf, size_t n);
/* Do the mount options of an overlay of these folders fit in one page?  Bubblewrap before
   0.12 passes them in one page (the editor then shows a git folder read-only past it);
   0.13 has no such limit.  1 when they fit, else 0. */
int wpe_contain_overlay_fits(const char *lower, const char *upper, const char *work);

/* ---- lists of paths, the view of the sandbox and the wrapper's argv ------- */

typedef struct WpeContainList {
 char **v;                       /* malloc'd strings */
 size_t n, cap;
} WpeContainList;
void wpe_contain_list_free(WpeContainList *l);
/* Add @path (copied) unless it is already there.  0, or -1 out of memory. */
int  wpe_contain_list_add(WpeContainList *l, const char *path);

/* A second path that serves the same folder or file as a hidden place (a bind of the home made
   elsewhere, a part of it mounted again).  @other is where it can be opened, @first the path
   the gates and the masks know the same thing by.  @by_text: the mount's source was removed or
   replaced since, so no first path can be compared and the mount is covered as it is. */
typedef struct {
 char *other;
 char *first;
 char *place;                    /* the hidden place it is another path of */
 int by_text;
} WpeContainReach;

/* What a sandbox shows its command, every path as the command will see it.
   The folders listed exist on this machine (a bind of a missing source would
   stop bwrap), and the masks are only those that lie inside something bound. */
typedef struct WpeContainView {
 const char *bwrap;              /* the wrapper's program */
 const char *pasta;              /* the network wrapper's program, or NULL when the network is off */
 const char *ip;                 /* the program that refuses routes inside pasta's namespace (OPEN) */
 const WpeNetFacts *net_facts;   /* the machine's addresses and routes the refused table is built from; NULL: read
                                    them from the machine at the start (a view the tests build sets it) */
 int net_ipv6;                   /* the pasta network carries IPv6, so the table lists both families (0 until the
                                    network gets an IPv6 address of its own) */
 const char *helper;             /* xwpe-contain, the sandbox's first process, or NULL for none */
 const char *hosted_check;       /* an engine of the host's files: xwpe-contain, first inside the view, compares every pinned
                                    place and then becomes the engine; NULL for none (contain_argv_hosted_check) */
 const char *helper_found;       /* the helper as it was found on disk, when this session runs its own copy of
                                    it (else NULL): the way down to that file stays held, because a later
                                    session reads the helper there */
 int as_pid1;                    /* the command (or the helper) is the sandbox's first process: no
                                    init of bwrap's own between it and the editor's orders */
 char home[WPE_PATH_SIZE];      /* the user's home folder, emptied inside, or "" */
 char wide_home[WPE_PATH_SIZE]; /* the user's home at its real path in every view (the engines' too): what "holds your home" is judged against, or "" */
 char chdir[WPE_PATH_SIZE];      /* where the command starts, or "" */
 int net;                        /* WPE_CONTAIN_NET_OFF, _OPEN, _ENDPOINT or _USER */
 char user_resolver[WPE_PATH_SIZE]; /* _USER: the system's resolver file when it lies in /run, which the sandbox empties */
 int forward_port;               /* ENDPOINT: the one port of the host's loopback the command reaches (the egress proxy's) */
 int host_files;                 /* the files are the host's own, shown as they are (an engine until its own view): no
                                    system, home or place lists, only the processes, the devices and the network held */
 WpeContainList system;          /* the system folders shown read-only */
 WpeContainList roots;           /* the workspace: shown read-write */
 WpeContainList grants;          /* folders the user granted for reading: read-only */
 WpeContainList rw;              /* more read-write places (the repository's folders, a scratch folder) */
 WpeContainList ro;              /* more read-only places (toolchains, AIContainRead, settings) */
 WpeContainList sockets;         /* a socket, bound read-write (the signing agent) */
 WpeContainList pins;            /* the identity of every place the host's tree gives the sandbox, as "DEV:INO:PATH", once
                                    for each path, in the order the helper will be told them (contain_view_pin) */
 const char *profile_name;       /* the profile's name ("tool", "git"): the test swap seam asks it, nothing else does */
 WpeContainList overlays;       /* git folders shown as read-only with a private upper layer: a write (a filter's
                                    own store, as git-lfs keeps) lands in the upper and is dropped with it */
 WpeContainList caches;          /* the build tools' caches, each shown with a layer in memory over it (contain_caches_make) */
 WpeContainList cache_uppers;    /* the session's upper layer of each cache, same order; none: the layer is the sandbox's own
                                    memory and what a command writes there goes with the command */
 WpeContainList cache_works;     /* the work folder of each of those uppers, same order */
 char layer_lock[WPE_PATH_SIZE]; /* the lock file of the session's layer the helper holds while this sandbox
                                    lives, "" without the layer */
 WpeContainList overlay_uppers;  /* the upper layer of each overlay, same order */
 WpeContainList overlay_works;   /* the work folder of each overlay, same order */
 int overlay_deep;               /* an overlay the hooks' form asked for has options past the mount page
                                    (bubblewrap before 0.12 may then not start): the plan carries it as a note */
 WpeContainList mask_dirs;       /* folders replaced by an empty one, after everything else */
 WpeContainList mask_files;      /* files replaced by an empty one, after everything else */
 WpeContainList sinks;           /* a lane's files that take writes and drop them (--discard), after the masks */
 WpeContainList swap_src;        /* a lane's folders shown where the program keeps its own state (--swap) ... */
 WpeContainList swap_dst;        /* ... and the places they are shown at, same order, after the masks */
 char home_name[WPE_PATH_SIZE];  /* the home as the process names it, when that is a link to v->home */
 WpeContainList mask_probe;     /* the real paths the masks hide, read once for the place gate */
 int mask_probe_made;
 WpeContainList gate_homes;      /* the homes the place gate keeps out (the view's and the password file's), read once */
 WpeContainList gate_bases;      /* ... the XDG bases of those homes, as named and as they really are, read once */
 char gate_config[WPE_PATH_SIZE]; /* ... and the configuration home, "" for none */
 int gate_made;
 WpeContainList gate_refused;    /* target folders of PATH links the gate already said no to (asked once each) */
 WpeContainList names;           /* host files: every name the command may use for a folder, as written ... */
 WpeContainList name_reals;      /* ... and the real path each leads to, in the same order */
 WpeContainList name_dirs;       /* host files: empty folders laid so a ".." in a name climbs them */
 int names_dropped;              /* names the view did not keep (the gate said no, or the disk changed under the walk) */
 char refused_place[WPE_PATH_SIZE]; /* host command: the first listed folder the place gate refused ("" for none) ... */
 const char *refused_why;        /* ... the words that say why, and */
 const char *refused_key;        /* ... the key that listed it */
 char refused_say[WPE_CONTAIN_NOTE_MAX]; /* the whole sentence of a refusal that names two paths ("" for the plan's own format) */
 WpeContainList hidden;          /* the real paths the view keeps hidden at every path that reaches them */
 WpeContainReach *others;        /* the other paths of those places, made once for the view */
 size_t others_n, others_cap;
 int hidden_made;
 char reach_failed[WPE_CONTAIN_NOTE_MAX]; /* the words when the mount table could not be read or understood ("" for none) */
 char engine_dir[WPE_PATH_SIZE];  /* an engine: its own folder, shown in the empty home ("" for none) */
 char notes_spot[WPE_PATH_SIZE];  /* ... the name of its notes file, linked ... */
 char notes_copy[WPE_PATH_SIZE];  /* ... to its copy of it ("" for no link) */
 WpeContainList credential_listed; /* credential places the user named themself in a place list: shown, and said in the pane */
 WpeContainList links;           /* names recreated as links after the masks ... */
 WpeContainList link_targets;    /* ... to these places, in the same order */
 unsigned uid, gid;              /* the user's own numbers inside (0: not asked for) */
 int narrowed;                   /* PATH links shown as the program file alone */
 WpeContainList links_unshown;   /* the folders PATH links lead to that were not shown (out of the link's tree) ... */
 WpeContainList links_unshown_from; /* ... and the link that led to each, same order */
 char room[WPE_PATH_SIZE];       /* a git view: the room of this start ("" for any other view) */
 int room_used_before;           /* ... and whether an earlier start had already been given it */
 WpeContainList rooms_ro;        /* ... and the stores and held rooms it was given to read, by room folder */
 unsigned hook_caches;           /* the hooks' form: one bit for each cache of the table that was shown to it */
 int lock;                       /* WPE_CONTAIN_LOCK_*: the helper restricts itself, and the command, to these places */
 int lock_net_off;               /* ... and refuses the network (a view with no network namespace of its own) */
 int lock_no_unix;               /* ... and refuses unix sockets by system call (the kernel has no rule for them) */
 int lock_abi_cap;               /* ... and uses no more of Landlock than this version (a test seam), 0: no cap */
 int lock_no_landlock;           /* ... loads no Landlock rules (a test seam) */
 int lock_no_filter;             /* ... loads no system call filter (a test seam) */
 WpeContainList protect;        /* helper alone: places inside a writable one that must stay unchanged (the helper tries to change them) */
 WpeContainList additive_ro;     /* ... the folders on the way to them, shown to read and run only */
 WpeContainList additive_rw;     /* ... and each other entry of those folders as "DEV:INO:PATH", granted only while it is that entry */
 WpeContainList additive_roots;  /* ... the writable places that were rewritten that way (not granted whole) */
 char scratch[WPE_PATH_SIZE];    /* helper alone: the command's own scratch folder instead of the host's /tmp, "" for none */
 int streams;                    /* WPE_CONTAIN_STREAMS_*: what the command's standard error is made, the sandbox's own
                                    words staying on descriptor 2 (the helper stream) */
 long marks;                     /* the seam helper-word: lines the helper writes on the helper stream before the command */
 WpeContainDns dns;              /* a pasta network: what the command gets for names (zero: addresses only) */
 WpeContainHold *hold;           /* a view with overlays and a helper: the watch of the way to each lower folder, made
                                    before the pin; the plan takes it over, and the start looks at it once the
                                    helper is ready (we_contain_hold.h) */
 char git_note[WPE_PATH_SIZE];   /* the program before git on the PATH that says why a change failed, "" for none */
 char git_over[WPE_PATH_SIZE];   /* a hosted session: the file its git resolves to, "" when git is left as it is ... */
 char git_inner[WPE_PATH_SIZE];  /* ... the second file of that git, in the folder it puts first on the PATH of what it
                                    starts (an alias, a hook, `git flow`), "" for none ... */
 char git_front[WPE_PATH_SIZE];  /* ... and the program shown in place of both; the real git is at WPE_GITFRONT_REAL */
 char git_door[WPE_PATH_SIZE];   /* ... and the editor's socket the front asks at, "" for none */
} WpeContainView;
/* What the last stage of the sandbox makes of the command's standard error. */
#define WPE_CONTAIN_STREAMS_MERGED 0   /* nothing: the command keeps descriptor 2 (a view the tests build) */
#define WPE_CONTAIN_STREAMS_OUT    1   /* a copy of its standard output: the one stream a result reads */
#define WPE_CONTAIN_STREAMS_NULL   2   /* /dev/null */
#define WPE_CONTAIN_STREAMS_OWN    3   /* descriptor 2 itself, after a mark: the editor reads it */
/* What the helper's own restrictions are made from. */
#define WPE_CONTAIN_LOCK_NONE 0   /* the helper is given none (a view the tests build) */
#define WPE_CONTAIN_LOCK_NS   1   /* the places as the command sees them inside the namespaces */
#define WPE_CONTAIN_LOCK_HOST 2   /* the places on the host: there is no namespace (no bubblewrap) */
void wpe_contain_view_free(WpeContainView *v);
/* Add the user's runtime folders that exist (the one XDG_RUNTIME_DIR names and /run/user/<uid>) to
   the view's masks, so an engine's view never shows the session bus.  Return: 0, or -1 out of memory. */
int wpe_contain_view_host_runtime(WpeContainView *v);

/* How a name reached the owner of the host view's names: it decides the gate and what a refusal does. */
typedef enum {
 WPE_CONTAIN_NAME_LISTED_RO,   /* AIHostRead: mounted read-only; a refusal refuses the start */
 WPE_CONTAIN_NAME_LISTED_RW,   /* AIHostWrite: mounted read-write; a refusal refuses the start */
 WPE_CONTAIN_NAME_PATH,        /* a PATH entry: read-only; refused means not shown */
 WPE_CONTAIN_NAME_TOOLCHAIN,   /* a toolchain home: read-only; only the first four reasons apply */
 WPE_CONTAIN_NAME_WORD,        /* a word of the command line, the program's folder: read-only; refused means not shown */
 WPE_CONTAIN_NAME_EDITOR       /* the workspace's or the home's own name: never a mount, a name only */
} WpeContainNameHow;

/* What the view maker is told that the profile alone does not say: the program as resolved and the PATH
   the child is given (both may be NULL). */
typedef struct WpeContainNamesIn {
 const char *prog;
 const char *path;
} WpeContainNamesIn;


/* The vector that runs @program inside @v: NULL-terminated, each string
   malloc'd (free with wpe_contain_env_free).  The order is the one the masks
   need: the system, a private /tmp, /var/tmp and /run, an empty home, the
   workspace, the granted folders, the read-write and read-only places, and
   last every mask, so a workspace that is the home folder still hides what
   the table hides.  NULL on out of memory. */
char **wpe_contain_ns_argv(const WpeContainView *v, char *const *program);
/* The vector that runs @program under the helper alone, with no namespace (no
   bubblewrap): the helper restricts itself to the view's places on the host.
   Same kind of vector; NULL on out of memory or without a helper in @v. */
char **wpe_contain_host_argv(const WpeContainView *v, char *const *program);
/* Every folder on the way from a writable place of @v down to a hidden place,
   a read-only place or the helper inside it: the vector binds each onto itself
   so no command can rename it.  Appended to the empty list @chains (the caller
   frees it).  0, or -1 on out of memory.  The pin lists these folders too. */
int wpe_contain_view_chains(const WpeContainView *v, WpeContainList *chains);

/* What this system can give.  Probed at the first assistant command of the
   session and kept; asked again when bwrap or pasta changed on disk. */
typedef struct WpeContainSystem {
 int namespaces;                 /* a sandbox of user, pid, ipc, uts and network namespaces starts */
 int pasta;                      /* pasta can give a network namespace the outside world */
 int pasta_forward;              /* ... and takes the options that forward names to the machine's resolver */
 int supervised;                 /* the helper is there: the sandbox ends as it should */
 int naive_pid1;                 /* the test seam: the command is the first process, without the helper */
 int lock;                       /* the helper answered --probe: it restricts the command itself */
 unsigned lock_held;             /* the holds (we_contain_proto.h) the helper measured on itself; the step
                                    without bubblewrap is offered only when the judge finds none missing */
 int lock_abi_cap;               /* the test seam's cap on the version the helper uses, 0 for none */
 int lock_probe_key;             /* what the helper's answer was measured under (the seam's words: a change asks again) */
 int lock_start_cap;             /* the seam's cap on the start alone, 0 for none */
 int lock_no_landlock;           /* the seam: the helper loads no Landlock rules */
 int lock_no_filter;             /* the seam: the helper loads no system call filter */
 char lock_seccomp[16];          /* "libseccomp", "table" or "none", as the helper reports */
 char lock_landlock[16];         /* the Landlock version as the helper wrote it, for the report only */
 char lock_net[40];              /* how the helper holds the network, as it wrote it */
 char lock_ipc[24];              /* ... and the host's sockets */
 char lock_lacks[WPE_LOCK_LOST_MAX];     /* ... the rights its version lacks for a profile that asks no network ("" for none) */
 char lock_lacks_ns[WPE_LOCK_LOST_MAX];  /* ... and for one whose network is a namespace's business */
 char bwrap[WPE_PATH_SIZE];
 char pasta_path[WPE_PATH_SIZE];
 char helper[WPE_PATH_SIZE];     /* the helper this session runs: its own copy of the one found, when that
                                    lies where a command can write it (wpe_contain_helper_run_in) */
 char helper_found[WPE_PATH_SIZE]; /* the helper as it was found on disk, when `helper` is a copy of it, else "" */
 char helper_refusal[WPE_CONTAIN_NOTE_MAX];   /* why the helper that was found cannot be run this session (its copy cannot
                                    be run), as the sentence a start is refused with, or "" */
 char helper_stop[WPE_CONTAIN_STEP_MAX];     /* the step its copy stopped at, for the trace, or "" */
 char ip_path[WPE_PATH_SIZE];    /* the program that blackholes routes for the open network */
 char why[200];                  /* what is missing, as a sentence, or "" */
} WpeContainSystem;
void wpe_contain_system(WpeContainSystem *s);
/* The probe beside the editor: a screen that must not wait for it asks whether the answer is there, and
   starts it with a callback when it is not (see we_contain.c). */
#define WPE_CONTAIN_PROBE_ARG "--contain-probe"   /* the editor started again in its probe mode: see wpe_contain_probe_main */
typedef int (*WpeContainProbeStart)(char *const argv[], size_t max,
                                    void (*done)(void *data, int status, const char *out, size_t len),
                                    void *data);
void wpe_contain_probe_start_set(WpeContainProbeStart fn);
void wpe_contain_self_note(const char *argv0);
int  wpe_contain_probe_main(void);
int  wpe_contain_system_ready(void);
int  wpe_contain_system_begin(void (*done)(void *), void *data);
/* The probe line when the answer is there (1), else "checking the sandbox..." (0) and the probe started
   with @done (NULL for none). */
int  wpe_contain_probe_line_now(char *buf, size_t n, void (*done)(void *), void *data);

/* The helper this session runs, for one found at @found whose folder is, or is not, one a program
   running as the user can write (we_pin.h judges that in a real run; a row gives the answer).  A
   helper in a folder the system owns is used where it lies.  One in a folder a command can write is
   copied once per session into the editor's own folder of this run, which no view shows, and a copy
   that cannot be run refuses the start with the sentence in @why (NULL for none) instead of falling
   back to the file a command can write.  0 with @out filled, or -1 with @why. */
int wpe_contain_helper_run_in(const char *found, int folder_is_the_users, char *out, size_t n,
                              char *why, size_t whyn);
void wpe_contain_helper_copy_reset(void);   /* the tests: a new session, with no copy of the helper yet */

/* The two points of a start where a test replaces a folder of the view with a link, as a program that
   can write the folder above it would: before the view's places are pinned, and after (the second is
   used by the helper's check).  Armed for one start by wpe_contain_test_swap_arm. */
#define WPE_CONTAIN_SWAP_BEFORE_PIN 1
#define WPE_CONTAIN_SWAP_AFTER_PIN  2
/* Arm the swap of @place at @point: the next start renames @place to "@place.aside" and puts a link to
   @target at its name, once.  @place NULL disarms.  For the unit tests only. */
void wpe_contain_test_swap_arm(int point, const char *place, const char *target);
/* The links of the engine's folder @dir over one engine, for the unit tests: its start, its end, and whether the next
   start refuses the link called @rel.  @most: names a list has memory for, 0 for all. */
void wpe_contain_test_links_begin(const char *dir);
void wpe_contain_test_links_end(size_t most);
int wpe_contain_test_links_refused(const char *dir, const char *rel, size_t most);
/* Lower the most places a view may have (the helper's word numbers 65536), or restore it with 0. */
void wpe_contain_test_pins_max(size_t most);

/* The identity git work is committed as: the values of wpe_git_identity_keys the user's own git has in the
   repository, handed for the start that follows (an empty or missing one is not handed).  The environment of the
   next git-work start (a profile with git, not the editor's own git) carries them as settings of git, below what
   the user exported as GIT_AUTHOR_* and GIT_COMMITTER_* and below a command's own -c; the start then forgets
   them.  They are personal data and are written nowhere.  Return: 0, or -1 out of memory. */
int  wpe_contain_git_identity_set(const char *const who[WPE_GIT_IDENTITY_VALUES]);
void wpe_contain_git_identity_clear(void);
size_t wpe_contain_test_env_room(const WpeContainProfile *p);
char **wpe_contain_test_env_make(const WpeContainProfile *p, char *const *from, const char *workspace, int in_sandbox);   /* the room the environment keeps, for the tests */

/* Seams for the unit tests of the names owner (the functions behind them are static). */
int wpe_contain_test_view_make(WpeContainView *v, const WpeContainProfile *p, const WpeContainSystem *sys,
                               const WpeChildSpec *spec, const WpeContainNamesIn *in);
int wpe_contain_test_view_pin(WpeContainView *v);
/* The names decision for a resolver file and a state folder the test names, and the place a resolver
   file is bound at inside; the report's word for a decision.  Return: the mode. */
int wpe_contain_test_dns_decide(WpeContainDns *n, const char *resolv, const char *place, int lookups_on,
                                int can_forward);
int wpe_contain_test_dns_target(const char *resolv, char *out, size_t n);   /* 0 bind, 1 nothing, -1 cannot, -2 where a command can write */
void wpe_contain_test_dns_trust(const char *folder);   /* the one folder whose resolver files count as the system's; NULL: the real list */
int wpe_contain_test_dns_ensure(const WpeContainDns *n);
int wpe_contain_test_dns_own_folder(char *out, size_t n);   /* 1 and the folder of this process for the resolver file */
void wpe_contain_test_dns_own_drop(void);
int wpe_contain_test_masked(const WpeContainView *v, const char *path);
int wpe_contain_test_check_dns(const WpeContainView *v);   /* -1 when a name laid after our file would cover it */
const char *wpe_contain_test_dns_word(const WpeContainDns *n, char *out, size_t size);
int wpe_contain_test_name_ask(WpeContainView *v, const char *raw, WpeContainNameHow how, const char *key);
int wpe_contain_test_names_lay(WpeContainView *v);
const char *wpe_contain_test_name_why_not(WpeContainView *v, const char *real, WpeContainNameHow how);
int wpe_contain_test_root_why_wide(const char *home, const char *path);
int wpe_contain_test_masks_make(WpeContainView *v, const WpeContainProfile *p);
/* The other paths of a hidden place, from the text of a mount table, without asking the system
   whether each is served by its mount (arithmetic only).  @table: its text; @place: the hidden
   place; @id: the ID of the mount that serves it.  Return: 0, or -1 when the table cannot be
   understood (the words are in v->reach_failed). */
int wpe_contain_test_reach_table(const char *table, const char *place, int id, WpeContainView *v);
/* The other paths of every mount that lies inside @home, from the text of a mount table (arithmetic only).
   @home_id: the ID of the mount that serves @home, whose own scan runs first as in a view, or -1 for none.
   Return: 0, or -1 when the table cannot be understood. */
int wpe_contain_test_reach_parts(const char *table, const char *home, int home_id, WpeContainView *v);
/* Read the table of this system (the one reader), through a stream that fails to be read. */
int wpe_contain_test_reach_unreadable(WpeContainView *v);
/* Lay one other path of a hidden place by hand. */
int wpe_contain_test_reach_add(WpeContainView *v, const char *place, const char *other, const char *first, int by_text);
/* Make the hidden places and their other paths of a view, as the view makers do.  0, or -1 out of memory. */
int wpe_contain_test_hidden_make(WpeContainView *v);
/* contain_cover_reach for the tests. */
int wpe_contain_test_cover_reach(WpeContainView *v);
/* contain_hidden_why for the tests: NULL, or the words (the first path or the held one in @first). */
const char *wpe_contain_test_hidden_why(const WpeContainView *v, const char *real, char *first, size_t n);
/* Make the views read this text as the system's mount table (NULL: the system's own again). */
void wpe_contain_test_mounts_text(const char *text);
/* Make the views read the file @path as the system's mount table (NULL: the system's own again). */
void wpe_contain_test_mounts_file(const char *path);
/* How many times a view read the mount table since the last reset. */
unsigned wpe_contain_test_mount_reads(void);
void wpe_contain_test_mount_reads_reset(void);
/* Say once which credential places the user named themself, as the pane does.  See wpe_contain_credential_note_once. */
int wpe_contain_test_credential_listed(WpeContainView *v, const char *real);
int wpe_contain_test_lay_link(WpeContainView *v, const char *spot, const char *target);
int wpe_contain_test_check_names(WpeContainView *v);
int wpe_contain_test_view_verify(WpeContainView *v);
int wpe_contain_test_view_verified(WpeContainView *v, const WpeContainProfile *p);
unsigned wpe_contain_test_system_reads(void);
void wpe_contain_test_gate_counts(unsigned *lookups, unsigned *calls);
void wpe_contain_test_gate_counts_reset(void);
int wpe_contain_test_path_folder_add(WpeContainView *v, const char *folder);
/* Keep a view's left-out PATH link folders for the pane, as a start does.  See wpe_contain_link_note_once. */
void wpe_contain_test_links_unshown_keep(const WpeContainView *v);
const char *const *wpe_contain_test_mask_home(void);
const char *const *wpe_contain_test_mask_config(void);
/* The probe line of a system the caller gives, and @os, its name from uname (for "none (<os>)"). */
void wpe_contain_probe_text(const WpeContainSystem *sys, const char *os, char *buf, size_t n);
/* The text of the hosted-program note for what @sys measured on the system called @os (uname's name).
   Return: 1 when this system cannot sandbox a hosted program, with the note in @buf. */
int wpe_contain_hosted_note_text(const WpeContainSystem *sys, const char *os, char *buf, size_t n);
void wpe_contain_system_forget(void);     /* the tests: probe again */

/* The folders the assistant is working in and the read-only ones the user
   granted: the assistant's own state, given here because this file links
   without it.  @fn returns the number of folders and a malloc'd array of
   malloc'd paths in @dirs. */
typedef int (*WpeContainGrantsFn)(char ***dirs);
void wpe_contain_grants_set(WpeContainGrantsFn fn);
/* The folder the checkpoint and the review work in, besides the one the editor
   was started in; NULL or "" for none. */
void wpe_contain_root_set(const char *dir);
/* Is this real path a place the sandbox hides as a credential, inside one, or a folder that holds one? */
int wpe_contain_holds_credentials(const char *path);
/* The name of the next record the editor keeps for a later editor to replay (we_journal.h), below the
   state folder's watch folder: "<prefix><pid>-<n>".  0, or -1 with no state folder or no room. */
int wpe_contain_journal_path(const char *prefix, char *out, size_t n);
/* ---- the rooms: one private folder per start of the editor's own git ----------------------

   A room is a folder `<run>/rooms/r.XXXXXX` (0700) with three siblings, none inside
   another: `in/` (the editor writes it before the start; the start sees it
   read-only), `out/` (the start writes it; the editor reads the answer from it) and
   `layers/<k>/upper`, `layers/<k>/work` (the kernel's, for overlay k; never shown to
   the start, only given to the sandbox's --overlay as host paths).  Its root is
   never bound.  A git start has exactly one writable folder of the editor's own:
   the `out/` of its room.  Everything else it is given of the editor's is read-only.

   START: made for one start, dropped after that start was reaped and its answer read.
   STORE: a start room that was sealed: its `out/` is read-only to every later start.
   HELD: a room only the editor writes (its `in/`), shown read-only to several starts.
   LAYER: the session's layer over the build tools' caches; it lies in memory, not under the run folder,
   holds `u<i>` and `w<i>` for the i-th cache, and only the editor makes one (contain_layer_take). */
typedef enum { WPE_ROOM_START, WPE_ROOM_STORE, WPE_ROOM_HELD, WPE_ROOM_LAYER } WpeRoomKind;

/* ---- the session's layer over the build tools' caches ------------------------------------ */

/* What is known when a command's view is made. */
typedef struct {
 int asked;                      /* the view is that of a command this editor is starting */
 int held;                       /* a run that is not over has the layer */
 int has_room;                   /* the folder in memory has enough free */
 int made;                       /* a layer exists */
 int same_rights;                /* ... and was made for the same folders to write and to read */
 int unsure;                     /* ... and its last use was not seen to end cleanly */
} WpeContainLayerFacts;

typedef enum {
 WPE_CONTAIN_LAYER_ONE_COMMAND,  /* a layer that goes with the command */
 WPE_CONTAIN_LAYER_SESSION,      /* the session's */
 WPE_CONTAIN_LAYER_ASK,          /* the session's, if a try with its folders starts */
 WPE_CONTAIN_LAYER_ANEW          /* a new session layer: the command may write or read other folders now */
} WpeContainLayerForm;

/* Which layer a command gets over the caches.  Every doubt is the layer of one command, never a refusal. */
WpeContainLayerForm wpe_contain_layer_form(const WpeContainLayerFacts *f);
/* The words of the try that asks whether a sandbox starts with the layers @v names (wpe_contain_env_free). */
char **wpe_contain_layer_try_words(const WpeContainView *v);
/* What is still to be said about downloads that were dropped: 1 with the sentence in @buf, once, else 0. */
int wpe_contain_layer_note_once(char *buf, size_t n);
/* 1 once, when the command that just ended never ran and the downloads it was given are dropped: its owner
   starts it once more. */
int wpe_contain_layer_again(void);
typedef struct {
 char path[WPE_PATH_SIZE];       /* the room's real path, "" when it is not made */
 WpeRoomKind kind;
 int used;                       /* a start was given this room (a START room is given to one) */
 int journal;                    /* a record of the room is on the disk */
 int layers;                     /* how many overlays made their layers in it */
} WpeContainRoom;

#define WPE_ROOM_DROP_MAX WPE_TREE_DROP_MAX   /* the most entries a drop removes; past it the room stays */
/* A test's way to lower that bound (0 or less puts it back), so the room that stays can be made
   with a few files.  Nothing of the editor calls it. */
void wpe_contain_drop_bound_set(long entries);

/* Make a room of @kind (START or HELD) under the run folder; its record is on the disk
   before this returns.  0, or -1 with errno. */
int  wpe_contain_room_make(WpeContainRoom *r, WpeRoomKind kind);
/* The path of the file or folder @leaf (one name, or "" for the folder itself) in `in/`
   or in `out/`.  0, or -1 when the name is not one. */
int  wpe_contain_room_in(const WpeContainRoom *r, const char *leaf, char *buf, size_t n);
int  wpe_contain_room_out(const WpeContainRoom *r, const char *leaf, char *buf, size_t n);
/* Write @len bytes as `in/<leaf>`, whole or not at all.  Refused once a START room was used
   by a start, and always after a seal.  0, or -1. */
int  wpe_contain_room_write_in(WpeContainRoom *r, const char *leaf, const void *bytes, size_t len);
/* Make an empty folder `in/<leaf>` (same rule as above), or `out/<leaf>` for the start to write in. */
int  wpe_contain_room_in_folder(WpeContainRoom *r, const char *leaf);
int  wpe_contain_room_out_folder(WpeContainRoom *r, const char *leaf);
/* The entries a staged tree is written through; each refuses a room that is not HELD, and each
   works below a folder descriptor with no link followed.  @rel_dir is relative to `in/`: "" is
   `in/` itself, and a component that is empty, "." or ".." (or a leading or trailing slash)
   refuses the call.  _in_dir opens `in/<rel_dir>` and makes the missing folders on the way, mode
   0755; the caller closes the descriptor.  _in_copy makes @name as a new file of @mode holding
   what is left of @from_fd; _in_put replaces @name whole with the bytes; _in_link makes @name a
   link to @target.  A name that exists is refused by _copy and _link.  0, or -1. */
int  wpe_contain_room_in_dir(WpeContainRoom *r, const char *rel_dir, int *dirfd);
int  wpe_contain_room_in_copy(WpeContainRoom *r, int dirfd, const char *name, int from_fd, mode_t mode);
int  wpe_contain_room_in_put(WpeContainRoom *r, int dirfd, const char *name, const void *bytes, size_t len, mode_t mode);
int  wpe_contain_room_in_link(WpeContainRoom *r, int dirfd, const char *name, const char *target);
/* A START room whose start was reaped becomes a STORE: its layers are dropped, its `out/` stays,
   read-only to every later start.  0, or -1 (the room is then left as it is; also -1 for a room
   whose start the owner has not seen over yet: a busy room is never sealed). */
int  wpe_contain_room_seal(WpeContainRoom *r);
/* Drop the room: remove it and its record.  A room whose start has not been seen over by the
   owner is busy and is not removed now: the handle is cleared, the drop is owed, and the room
   goes when that start's run ends, so whoever drops need not know whether the start is over.
   A room that cannot be removed stays on the disk with its record for a later editor to drop,
   its place in the editor's table is free, and one line says so at once.  Safe on a room that
   was never made. */
void wpe_contain_room_drop(WpeContainRoom *r);
/* The editor's end: drop every room this editor made and did not drop. */
void wpe_contain_rooms_drop_all(void);
/* What the next start of the editor's git is given: its own START room (written), and the
   NULL-ended list of STORE and HELD rooms it may read.  A git start given nothing is refused. */
void wpe_contain_start_gives(WpeContainRoom *room, const WpeContainRoom *const *read_only);
/* The word of the check that refused the last view (for the tests and the trace), or "". */
const char *wpe_contain_refusal_word(void);
/* The last word on the writable places of a git view (see contain_check_git_writable).  Exposed so
   the unit test can hand it a view with one bad line.  0, or -1 with the word set. */
int  wpe_contain_view_check_git_writable(const WpeContainView *v, const WpeContainProfile *p);
/* The user's own config files git listed (and what they include): shown read-only
   to the next git-facts run, so it reads what the user's git reads.  NULL or 0: none. */
void wpe_contain_facts_files_set(const char *const *files, size_t n);
/* One regular file an include names, shown read-only to git-facts runs too (that file, not its folder, and no
   other profile).  NULL: no longer. */
void wpe_contain_facts_file_also(const char *file);
/* Is @file among the files wpe_contain_facts_files_set gave? */
int  wpe_contain_facts_file_shown(const char *file);
/* The editor's own state folder (saved conversations), which no profile shows. */
void wpe_contain_state_set(const char *dir);

/* The built-in engine runs in an empty home with its own folder (~/.claude, or CLAUDE_CONFIG_DIR).
   _look: say, once a name, what of that folder the user's next session obeys and changed while an engine
   ran; called at the end of a turn (and by the owner at the engine's end).
   _sees: 1 when every running engine can see @path, 0 when one was started without it.
   _writes: 1 when what a running engine writes at @path (a real path, the file may be new) lands in the
   user's file, also when no engine is held; 0 when it would stay in the sandbox's memory or be refused there.
   _may_show: 0 for a folder an engine is not shown even when granted (a credential place, its own). */
void wpe_contain_engine_look(void);
/* Is an engine of profile @p held here: does it get the empty home? */
int wpe_contain_engine_is_held(const WpeContainProfile *p);
int wpe_contain_engine_sees(const char *path);
int wpe_contain_engine_writes(const char *path);
int wpe_contain_engine_may_show(const char *dir);
/* The note for what an engine held this way cannot do (ssh keys, logins): 1 with the line in @buf, once per
   session, when the profile @p is an engine's and it is held. */
int wpe_contain_engine_cannot_note_once(const WpeContainProfile *p, char *buf, size_t n);

/* The attributes of the editor's own git.  Normally the editor's git uses the
   attributes and filters the user set up, so what it shows is what the user's
   git shows.  When a run of the assistant changed an attributes file or a
   filter, diff or merge setting, a filter could name a script that the run
   wrote, and the editor's git would run it while it lists the run's work.  For
   that run every git the editor starts ignores the attributes: it reads them
   from an empty tree, takes no global or system attributes file, and the
   diffs it asks for use no external diff or text conversion.  The one place
   that builds the git environment owns the setting; the review turns it on
   when it finds the change, and the next checkpoint turns it off. */
void wpe_contain_git_attrs_ignore(int on);
int wpe_contain_git_attrs_ignored(void);
/* The words that put before one git command make it ignore attributes (the empty attribute source, no
   system attributes), for a line that must hash a file as the bytes it holds: the hooks' line reads what
   the hooks left so.  The line sets $ET to its repository's empty tree first (its hash is not always
   sha1's).  The one place the words are spelled is we_contain.c. */
const char *wpe_contain_git_noattr_words(void);
/* The user's commit hooks at the review's `c` run only in the hooks form
   (WPE_CONTAIN_FORM_HOOKS): a private copy of the workspace and of the git
   folder that is dropped with the run, so nothing a hook writes reaches the
   real ones.  Every other git of the editor, the commit that follows
   included, is told core.hooksPath=/dev/null, so no hook runs, and to switch
   off the hooks a settings file names: by event for git 2.55 and later, and
   by the names kept here for git 2.54, which knows no switch by event. */
/** wpe_contain_git_names_take - Keep the names of the hooks the settings give a program or an event.
 *  @keys: the @len bytes `git config --name-only --list -z` said.  Return: 0, or -1 when they are cut short
 *  or there is no memory: nothing is kept then, and the caller starts no git. */
int wpe_contain_git_names_take(const char *keys, size_t len);
/** wpe_contain_git_names_forget - Know no hook's name. */
void wpe_contain_git_names_forget(void);
/* The words a `git diff` of the editor takes for that: "" normally. */
const char *wpe_contain_git_diff_flags(void);

/* The held start's last look, the callback a plan hands the child owner (WpeChildContain.hold):
   @ud is the hold's handle (a WpeContainHold *), which is let go here. */
int wpe_contain_hold_look(void *ud, char *place, size_t n);

/* What a prepared child carries, and what frees it. */
typedef struct {
 WpeChildContain child;          /* what wpe_child_start reads; first member */
 char **vec;                     /* the environment, NULL-terminated, each string owned */
 char *prog;                     /* the resolved program path, owned */
 char **wrap;                    /* the sandbox's wrapper vector, or NULL */
 char *wrapper;                  /* the wrapper's program, owned, or NULL */
 char refusal[WPE_CONTAIN_NOTE_MAX]; /* storage of child.refusal when the start is refused */
 int strict_refused;             /* 1 when the refusal is Strict's: the system cannot hold what the profile asks */
 int host_refused;               /* 1 when the refusal is the host plan's: this system cannot hold the command (floor, hidden folder, view) */
 WpeContainList pins;            /* the view's pins ("DEV:INO:PATH"), kept in order so a place can be named from its number */
 WpeContainHold *hold;           /* the held start's watch, until the start looked at it (child.hold_ud points here) */
} WpeContainPlan;

/* The environment a profile gives its child, from @from (the editor's
   environment): a NULL-terminated vector of malloc'd strings, freed with
   wpe_contain_env_free.  @workspace is the folder the child works in (for an
   engine's PATH).  NULL on out of memory. */
char **wpe_contain_env_make(const WpeContainProfile *p, char *const *from,
                            const char *workspace);
void wpe_contain_env_free(char **vec);

/* The program @name resolves to along @path (colon separated), the way a
   shell finds it, without trusting an empty, "." or relative entry: a malloc'd
   absolute path, or NULL when none is there. */
char *wpe_contain_resolve(const char *name, const char *path);
/* The PATH a profile's child gets: @path with the entries it may not trust
   removed (empty, "." and relative ones; for an engine also those inside
   @workspace, but for the user's own when that is his home: see
   wpe_home_hold_keeps).  malloc'd. */
char *wpe_contain_path_make(const WpeContainProfile *p, const char *path,
                            const char *workspace);

/* The git program every git of the editor's own runs: found once along the
   editor's PATH without any folder a command can write (and its own real
   path outside every such folder), kept by device, inode, status-change time
   and size, and looked at again at each call: a replacement, a rewrite in
   place, or a writable place that now holds it (the editor's folder, the
   checkpoint's folder or git's scratch folder moved) is refused.  Writes the
   absolute path to @out and returns 0; returns -1 when there is none (or it
   changed). */
int wpe_contain_git_program(char *out, size_t n);
/* Forget the pinned git, so the next call looks for one again along the
   editor's PATH (a test, or an editor whose PATH was changed on purpose). */
void wpe_contain_git_pin_forget(void);
/* The sentence that says no such git exists (the checkpoint and the review are off). */
#define WPE_CONTAIN_NO_GIT_LINE \
 "[AI] no git outside the workspace was found on your PATH: the checkpoint and the review are off."

/* Prepare @plan for @p and the start @spec describes (argv, cwd).  0, or -1
   with errno (ENOMEM). */
int  wpe_contain_plan_make(WpeContainPlan *plan, const WpeContainProfile *p,
                           const WpeChildSpec *spec);
void wpe_contain_plan_free(WpeContainPlan *plan);
/* The plan's list of the view's pins, as wpe_contain_plan_make keeps it (for the unit tests). */
int  wpe_contain_test_plan_pins(WpeContainPlan *plan, const WpeContainView *v);

/* The one way an assistant child is started: the profile's plan is made in the
   parent, the start is made as the assistant's (origin and containment set
   here and nowhere else), and the plan is freed once the child is forked.
   @p NULL is a start that names no profile, which the start gate refuses.
   Return: as wpe_child_start. */
int  wpe_contain_start(const WpeContainProfile *p, WpeChildSpec *spec, WpeChild *c,
                       WpeChildEndedFn ended, void *data);

/** wpe_contain_git_holds - Did a session of this editor hold the settings of the repository whose common
 *  folder is @common (a real path)? */
int wpe_contain_git_holds(const char *common);
/** wpe_contain_git_door_set - The editor's socket a session's git asks at, or NULL for none. */
void wpe_contain_git_door_set(const char *path);
/** wpe_contain_git_copy_settings - Tell the git this process becomes that it works on a copy of a session's
 *  settings: its hooks are in @hooks, and it leaves no upkeep behind that would still work in the copy when
 *  that is gone.  @hooks NULL takes it all back, for a hook.  Return: 0, or -1 out of memory. */
int wpe_contain_git_copy_settings(const char *hooks);

/* Why the last wpe_contain_start did not make its start.  Set on every exit of
   wpe_contain_start (NONE when it made it), so a caller that reads it right after
   a failed start reads that start's reason and no older one.  Only STRICT is a
   refusal of the sandbox the system gives (the caller types it as one), and so is
   HOST (the host plan's own refusal); busy, a
   record that could not be kept, a plan refusal other than those and a system
   failure (fork, pipe, memory) are not. */
typedef enum {
 WPE_CONTAIN_NOT_MADE_NONE,          /* the start was made */
 WPE_CONTAIN_NOT_MADE_PLAN_STRICT,   /* Strict containment on a system that cannot hold the command */
 WPE_CONTAIN_NOT_MADE_PLAN_HOST,     /* the host plan (no namespace) cannot hold the command here: a floor this host lacks, a credential folder that cannot be hidden, the additive view */
 WPE_CONTAIN_NOT_MADE_PLAN_OTHER,    /* any other refusal the plan carried (workspace path too long, no program, a stderr of its own) */
 WPE_CONTAIN_NOT_MADE_BUSY,          /* a look or another command holds the workspace */
 WPE_CONTAIN_NOT_MADE_RECORD,        /* the record of the run could not be written, or no place was left */
 WPE_CONTAIN_NOT_MADE_SYSTEM,        /* fork, pipe, memory, git work not available, no profile */
 WPE_CONTAIN_NOT_MADE_STOPPED        /* the user pressed Esc, or the editor is ending, while the start waited for a command let go */
} WpeContainNotMade;

/* The reason the last wpe_contain_start did not make its start (NONE when it did). */
WpeContainNotMade wpe_contain_start_not_made(void);

/* The words the plan's refusal gave the last start that it refused (a folder the gate does not allow, a
   proxy that did not open): 1 with @buf filled, 0 when that start carried none.  What the pane says
   when it cannot say more than "could not start". */
int wpe_contain_start_refusal(char *buf, size_t n);

/* The sentence for a start whose command was not run (the helper could not
   execute it, would not hold it, or never answered): the whole result of that
   start, written by the editor from the channel's typed words, never from
   what a sandbox program said.  1 with @buf filled, 0 when the command ran or
   nothing is known.  Traces the outcome, and makes the next start probe
   afresh when no helper answered. */
int  wpe_contain_outcome_text(const WpeChild *c, const char *prog, char *buf, size_t n);

/* The folder an engine of the host's files that ended badly found replaced (the child's own field, set when
   its end was read): 1 with @out filled, 0 when none.  The engine's owner says the sentence. */
int  wpe_contain_changed_folder(const WpeChild *c, char *out, size_t n);

/* ---- a lane's own command line (xwpe-contain, we_contain_face.c) ------------------------------
   The evaluation lanes run a program held by the same code as the editor's own commands.  What a
   lane asks for is a shape (the profile it is held as) and a few places and variables; the
   command line that names them is the face's (we_contain_face.c), the holding is this file's. */

/* The profile a lane's command is held as. */
#define WPE_CONTAIN_SHAPE_TOOL 0   /* a command of the assistant's tools: the system, the workspace, an empty home */
#define WPE_CONTAIN_SHAPE_CLI  1   /* the assistant's CLI engine (cli-text) */

/* The network a lane asks for. */
#define WPE_CONTAIN_LANE_NET_OFF      0   /* only loopback, in a network namespace of its own */
#define WPE_CONTAIN_LANE_NET_ENDPOINT 1   /* one forwarded port of the host (--forward PORT, through pasta) */
#define WPE_CONTAIN_LANE_NET_OPEN     2   /* the outside world through pasta, the host and the LAN blackholed */

/* The options of the command line, spelled once: the face reads them and this file names them in its sentences. */
#define WPE_LANE_OPT_WORKSPACE "--workspace"
#define WPE_LANE_OPT_SHAPE     "--shape"
#define WPE_LANE_OPT_RW        "--rw"
#define WPE_LANE_OPT_RO        "--ro"
#define WPE_LANE_OPT_MASK      "--mask"
#define WPE_LANE_OPT_DISCARD   "--discard"
#define WPE_LANE_OPT_SWAP      "--swap"
#define WPE_LANE_OPT_NET       "--net"
#define WPE_LANE_OPT_FORWARD   "--forward"
#define WPE_LANE_OPT_ENV       "--env"
#define WPE_LANE_OPT_REPORT    "--report"
#define WPE_LANE_OPT_END       "--"

typedef struct WpeContainLane {
 char workspace[WPE_PATH_SIZE];  /* where the command starts and what it may write; absolute */
 int shape;                      /* WPE_CONTAIN_SHAPE_* */
 int net;                        /* WPE_CONTAIN_LANE_NET_* */
 int net_asked;                  /* --net was given: "off" is then a hold the lane asked for, not a default */
 long forward_port;              /* --forward, 0 when not given */
 int report;                     /* print the containment report line before the command runs */
 WpeContainList rw;              /* more places shown read-write */
 WpeContainList ro;              /* more places shown read-only */
 WpeContainList mask;            /* places hidden last */
 WpeContainList discard;         /* files that take writes and drop them: held where the sandbox has mounts, else refused */
 WpeContainList swap;            /* "SRC:DST": SRC shown read-write at DST: held where the sandbox has mounts, else refused */
 WpeContainList env;             /* "NAME=VALUE", given to the command on top of the owner's list */
 WpeContainSystem reading;       /* what wpe_contain_lane_check read of the system: the report and the start use it */
 int reading_valid;              /* reading is set (by a check that said OK) */
} WpeContainLane;

/* What wpe_contain_lane_check says about a lane. */
#define WPE_CONTAIN_LANE_OK          0
#define WPE_CONTAIN_LANE_MISSING     1   /* a folder or place it names is not there */
#define WPE_CONTAIN_LANE_UNAVAILABLE 2   /* it asks for something this build cannot hold */

void wpe_contain_lane_free(WpeContainLane *lane);
const WpeContainProfile *wpe_contain_lane_profile(const WpeContainLane *lane);
/* What wpe_contain_env_name_refused says: 0 when a lane may give the name, else why not. */
#define WPE_CONTAIN_ENV_NOT_A_NAME    1   /* not a plain identifier */
#define WPE_CONTAIN_ENV_RUNS_CODE     2   /* makes the loader or a shell run code the user did not choose */
#define WPE_CONTAIN_ENV_SANDBOX_SETS  3   /* a variable the sandbox sets itself */
#define WPE_CONTAIN_ENV_GIT_FAMILY    4   /* one of git's variables, which the sandbox owns whole */
int  wpe_contain_env_name_refused(const char *name);
/* 1 when @name is in a family the sandbox owns whole (GIT_*, except the identity git reads). */
int  wpe_contain_env_in_owned_family(const char *name);
int  wpe_contain_lane_check(WpeContainLane *lane, char *why, size_t n);
int  wpe_contain_lane_start(const WpeContainLane *lane, WpeChildSpec *spec, WpeChild *c,
                            WpeChildEndedFn ended, void *data);
void wpe_contain_lane_report(const WpeContainLane *lane, char *buf, size_t n);
/* The lane's --rw or --ro names a place where credentials are kept (~/.ssh, ~/.gnupg, ...): it stays
   shown, and the line in @buf says so in the words the pane uses.  1 with the line, else 0. */
int  wpe_contain_lane_credential_note(const WpeContainLane *lane, char *buf, size_t n);

#endif /* WE_CONTAIN_H */
