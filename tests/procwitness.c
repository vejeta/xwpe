/* procwitness.c -- a process whose whole state a row knows before it asks.
 *
 * A row that asks the owner of the process table (tests/procinfo.py) what
 * another process holds needs a process whose answer it knows in advance:
 * which descriptors of which kind, which threads under which names with which
 * signals blocked, which signals ignored and caught, which session and group,
 * which folder it works in.  This program is that process.  It puts the state
 * up, prints one line per fact, and waits for its input to close, so a row
 * reads the facts, asks the owner about the same pid, and compares the two.
 *
 * Two modes, one per use:
 *
 *   procwitness hold --dir FOLDER [--session] [--cwd]
 *      holds the descriptors it prints one line each for -- the three it was
 *      started with, a regular file, a folder, a pipe, a local socket pair, a
 *      TCP socket listening on the loopback and a UDP socket beside it, a pty
 *      pair -- two named threads with a signal mask each, one ignored and one
 *      caught signal, with --session a session of its own, with --cwd the
 *      folder it holds as its working folder.  The last line is "ready"; the
 *      process then ends when its input closes.
 *
 *   procwitness report fds NUMBER...   what each descriptor of this process is
 *   procwitness report limits          the core-file limit as "core=SOFT HARD"
 *   procwitness report privileges      "privileges=fixed|free|none"
 *   procwitness report terminal        "terminal=PATH|none"
 *
 * Every answer comes from a call this process makes about itself (fstat,
 * getsockname, isatty, ttyname, getrlimit, sigaction, pthread_sigmask,
 * getsid, getcwd), so the same program answers the same way on Linux, macOS,
 * FreeBSD, NetBSD and OpenBSD and needs no /proc, which only Linux has.  The
 * one fact no POSIX call carries is a thread's name: each system spells that
 * call its own way and one system has none, so the line says "nameset yes" or
 * "nameset no" and a row asserts what that system's own tool shows.
 *
 * Nothing here reads a clock and nothing sleeps.  A slow host changes no
 * answer, and the process leaves when its reader leaves.
 *
 * Exit: 0 the report was printed and the input closed, 1 a fact could not be
 * put up (stderr names it), 2 the arguments are neither mode.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef HAVE_SYS_PRCTL_H
# include <sys/prctl.h>
#endif
#ifdef HAVE_SYS_PROCCTL_H
# include <sys/procctl.h>
#endif

/* FreeBSD keeps pthread_set_name_np() in a header of its own, and a compile
   without it warns of an implicit declaration and names no thread on the one
   system that needs the header.  The build measures no fact for it, so the
   compiler is asked where it can answer, and the header is taken on trust
   where it cannot: FreeBSD, the one system this program calls the function
   on, has always shipped it. */
#if defined(__FreeBSD__)
# if defined(__has_include)
#  if __has_include(<pthread_np.h>)
#   include <pthread_np.h>
#  endif
# else
#  include <pthread_np.h>
# endif
#endif

#ifndef PATH_MAX
# define PATH_MAX 4096
#endif

#define WITNESS_PATH_SIZE   PATH_MAX
#define HELD_FILE_NAME      "held.txt"
#define HELD_FOLDER_NAME    "held.d"
#define HELD_FILE_MODE      0600
#define HELD_FOLDER_MODE    0700
#define MAIN_THREAD_NAME    "main"
#define THREAD_A_NAME       "wit-a"
#define THREAD_B_NAME       "wit-b"
#define THREAD_COUNT        2
#define READY_WORD          "ready"
#define WORD_NONE           "none"
#define READ_CHUNK          512
#define LISTEN_BACKLOG      1
#define NUMBER_SIZE         32
#define EXIT_SETUP          1
#define EXIT_USAGE          2

/* The kind of a descriptor, in the word a reader of the process table gives
   the same thing: a row compares words, not the numbers of one system. */
#define KIND_CLOSED         "closed"
#define KIND_NULL           "null"
#define KIND_PIPE           "pipe"
#define KIND_FILE           "file"
#define KIND_FOLDER         "folder"
#define KIND_TERMINAL       "terminal"
#define KIND_DEVICE         "device"
#define KIND_INTERNET       "internet"
#define KIND_LOCAL          "local"
#define KIND_SOCKET         "socket"
#define KIND_OTHER          "other"

/* What a limit says when it has no bound, in the word a row's own resource
   module gives RLIM_INFINITY. */
#define LIMIT_UNLIMITED     "unlimited"

/* Whether this process may still gain privileges. */
#define PRIVILEGES_FIXED    "fixed"
#define PRIVILEGES_FREE     "free"

/* What this process does with a signal it does not leave at its default. */
#define DISPOSITION_IGNORED 1
#define DISPOSITION_CAUGHT  2
#define DISPOSITION_DEFAULT 3

/** One signal the report names, by the name without the SIG prefix. */
typedef struct
{
 int number;
 const char *name;
} WitnessSignal;

static const WitnessSignal signals_of_interest[] = {
 {SIGHUP, "HUP"},   {SIGINT, "INT"},   {SIGQUIT, "QUIT"}, {SIGPIPE, "PIPE"},
 {SIGALRM, "ALRM"}, {SIGTERM, "TERM"}, {SIGCHLD, "CHLD"}, {SIGXFSZ, "XFSZ"},
 {SIGXCPU, "XCPU"}, {SIGUSR1, "USR1"}, {SIGUSR2, "USR2"}, {SIGWINCH, "WINCH"},
};

#define SIGNAL_COUNT (sizeof signals_of_interest / sizeof signals_of_interest[0])

/** One thread of the witness: the name and the mask it was planned with, and
    what the thread read back of itself, so the report is the thread's own
    answer and not the plan's. */
typedef struct
{
 const char *name;
 int blocks_usr1;
 int blocks_chld;
 pthread_t id;
 sigset_t mask;
 int name_is_set;
} WitnessThread;

/** Everything the hold mode holds: the descriptors and the names it gives
    them, in one place, so the report and the facts cannot come apart. */
typedef struct
{
 char folder[WITNESS_PATH_SIZE];
 char file_name[WITNESS_PATH_SIZE];
 char held_folder[WITNESS_PATH_SIZE];
 char slave_name[WITNESS_PATH_SIZE];
 int file_fd;
 int folder_fd;
 int pipe_read;
 int pipe_write;
 int local_a;
 int local_b;
 int tcp_fd;
 int udp_fd;
 int pty_master;
 int pty_slave;
} WitnessHold;

static pthread_mutex_t witness_lock = PTHREAD_MUTEX_INITIALIZER;
/* One condition per side that waits, so a signal cannot wake the wrong one:
   the main thread waits for the threads to be ready, the threads wait for the
   process to end. */
static pthread_cond_t threads_are_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t witness_is_over = PTHREAD_COND_INITIALIZER;
static int threads_ready;
static int witness_is_ending;

/** refuse - Name the fact that could not be put up and end: a report missing
 * one of its facts would be believed, and a row would compare a reader
 * against a process that is not the one it was told about. */
static void refuse(const char *what)
{
 fprintf(stderr, "procwitness: %s: %s\n", what, strerror(errno));
 exit(EXIT_SETUP);
}

/** usage - The two modes on stderr, with a status no answer carries. */
static void usage(void)
{
 fprintf(stderr,
         "usage: procwitness hold --dir FOLDER [--session] [--cwd]\n"
         "       procwitness report fds NUMBER...\n"
         "       procwitness report limits\n"
         "       procwitness report privileges\n"
         "       procwitness report terminal\n");
 exit(EXIT_USAGE);
}

/** is_the_null_device - Does @st describe /dev/null?  A terminal and /dev/null
 * are both character devices, and the row that asks what its standard error
 * is needs the two told apart on a system with no /proc to read. */
static int is_the_null_device(const struct stat *st)
{
 static dev_t null_device;
 static int known;
 struct stat null_stat;

 if (!known)
 {
  if (stat("/dev/null", &null_stat) != 0)
   return 0;
  null_device = null_stat.st_rdev;
  known = 1;
 }
 return st->st_rdev == null_device;
}

/** kind_of_socket - The kind of a socket, by the family its own name gives:
 * an internet socket, a local one, or one of a family no row asks about. */
static const char *kind_of_socket(int fd)
{
 struct sockaddr_storage address;
 socklen_t length = sizeof address;

 memset(&address, 0, sizeof address);
 if (getsockname(fd, (struct sockaddr *)&address, &length) != 0)
  return KIND_SOCKET;
 if (address.ss_family == AF_INET || address.ss_family == AF_INET6)
  return KIND_INTERNET;
 if (address.ss_family == AF_UNIX)
  return KIND_LOCAL;
 return KIND_SOCKET;
}

/** kind_of_character_device - The kind of a character device: /dev/null, a
 * terminal, or another device. */
static const char *kind_of_character_device(int fd, const struct stat *st)
{
 if (is_the_null_device(st))
  return KIND_NULL;
 if (isatty(fd) == 1)
  return KIND_TERMINAL;
 return KIND_DEVICE;
}

/** kind_of_descriptor - What one descriptor of this process holds, in the word
 * a reader of the process table gives the same thing.  A descriptor this
 * process does not hold is "closed", which is an answer and not an error: the
 * row asks about numbers it did not give. */
static const char *kind_of_descriptor(int fd)
{
 struct stat st;

 if (fstat(fd, &st) != 0)
  return KIND_CLOSED;
 if (S_ISREG(st.st_mode))
  return KIND_FILE;
 if (S_ISDIR(st.st_mode))
  return KIND_FOLDER;
 if (S_ISFIFO(st.st_mode))
  return KIND_PIPE;
 if (S_ISSOCK(st.st_mode))
  return kind_of_socket(fd);
 if (S_ISCHR(st.st_mode))
  return kind_of_character_device(fd, &st);
 if (S_ISBLK(st.st_mode))
  return KIND_DEVICE;
 return KIND_OTHER;
}

/** print_identity - The device and the inode of @fd: the two numbers a reader
 * answers "is this descriptor THAT file" with on all five systems, where two
 * of them give no path at all. */
static void print_identity(int fd)
{
 struct stat st;

 if (fstat(fd, &st) != 0)
 {
  printf("dev=0 ino=0");
  return;
 }
 printf("dev=%llu ino=%llu",
        (unsigned long long)st.st_dev, (unsigned long long)st.st_ino);
}

/** print_descriptor_name - The name of a descriptor, when there is one to
 * give: the path the witness opened, or, for a terminal it did not open by
 * name, the path ttyname gives.  A reader that has no path on its system is
 * compared by device and inode instead. */
static void print_descriptor_name(int fd, const char *kind, const char *name)
{
 if (name == NULL && strcmp(kind, KIND_TERMINAL) == 0)
  name = ttyname(fd);
 if (name != NULL)
  printf(" name=%s", name);
}

/** report_descriptor - One line for one descriptor this process holds: its
 * number, its kind, what the witness made it for, and its identity. */
static void report_descriptor(int fd, const char *role, const char *name)
{
 const char *kind = kind_of_descriptor(fd);

 printf("fd %d %s role=%s ", fd, kind, role);
 print_identity(fd);
 print_descriptor_name(fd, kind, name);
 printf("\n");
}

/** report_internet_socket - One line for a socket on the loopback: its
 * protocol, address and the port the system gave it, which is what a reader
 * matches an internet socket of a process by. */
static void report_internet_socket(int fd, const char *role, const char *protocol)
{
 struct sockaddr_in address;
 socklen_t length = sizeof address;
 char address_text[INET_ADDRSTRLEN];
 int port = 0;

 memset(&address, 0, sizeof address);
 address_text[0] = '\0';
 if (getsockname(fd, (struct sockaddr *)&address, &length) == 0)
 {
  port = (int)ntohs(address.sin_port);
  inet_ntop(AF_INET, &address.sin_addr, address_text, sizeof address_text);
 }
 printf("fd %d %s role=%s ", fd, kind_of_descriptor(fd), role);
 print_identity(fd);
 printf(" proto=%s addr=%s port=%d\n", protocol, address_text, port);
}

/** join_held - The path of a file the witness holds, FOLDER/NAME, refused
 * whole when it does not fit: a cut path would hold another file open than
 * the one the row asks about. */
static void join_held(char *out, size_t size, const char *folder, const char *name)
{
 int written = snprintf(out, size, "%s/%s", folder, name);

 if (written < 0 || (size_t)written >= size)
 {
  errno = ENAMETOOLONG;
  refuse("the path of a held file");
 }
}

/** absolute_folder - The folder the witness was given, as an absolute path:
 * the names it prints are the names a reader of the process table prints, and
 * those are absolute. */
static void absolute_folder(char *out, size_t size, const char *folder)
{
 char here[WITNESS_PATH_SIZE];

 if (folder[0] == '/')
 {
  join_held(out, size, "", folder + 1);
  return;
 }
 if (getcwd(here, sizeof here) == NULL)
  refuse("getcwd");
 join_held(out, size, here, folder);
}

/** hold_file_and_folder - A regular file and a folder, both made inside the
 * folder the witness was given and both held open: the question "does this
 * process hold THIS file open" is the one a reader answers by a device and an
 * inode, and these are the file and the folder the row asks about. */
static void hold_file_and_folder(WitnessHold *hold)
{
 join_held(hold->held_folder, sizeof hold->held_folder, hold->folder, HELD_FOLDER_NAME);
 join_held(hold->file_name, sizeof hold->file_name, hold->folder, HELD_FILE_NAME);
 if (mkdir(hold->held_folder, HELD_FOLDER_MODE) != 0 && errno != EEXIST)
  refuse("the folder to hold open");
 hold->file_fd = open(hold->file_name, O_RDWR | O_CREAT | O_TRUNC, HELD_FILE_MODE);
 if (hold->file_fd < 0)
  refuse("the file to hold open");
 hold->folder_fd = open(hold->held_folder, O_RDONLY);
 if (hold->folder_fd < 0)
  refuse("the folder to hold open");
}

/** hold_pipe - Both ends of a pipe, so a reader that names a pipe by its inode
 * has two descriptors of the same object to be right about. */
static void hold_pipe(WitnessHold *hold)
{
 int pair[2];

 if (pipe(pair) != 0)
  refuse("pipe");
 hold->pipe_read = pair[0];
 hold->pipe_write = pair[1];
}

/** hold_local_socket_pair - A local socket pair: the two descriptors a reader
 * must not report as internet sockets, which is the mistake a row that counts
 * a debugger's connections would make. */
static void hold_local_socket_pair(WitnessHold *hold)
{
 int pair[2];

 if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
  refuse("socketpair");
 hold->local_a = pair[0];
 hold->local_b = pair[1];
}

/** prepare_loopback_address - The loopback address and port 0, so the system
 * picks the port and nothing outside this machine can reach the socket. */
static void prepare_loopback_address(struct sockaddr_in *address)
{
 memset(address, 0, sizeof *address);
 address->sin_family = AF_INET;
 address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 address->sin_port = 0;
}

/** hold_loopback_tcp_listener - A TCP socket listening on the loopback.  The
 * witness connects to nothing, so the internet sockets a reader finds are this
 * one and the UDP one beside it, and no other process is reached. */
static void hold_loopback_tcp_listener(WitnessHold *hold)
{
 struct sockaddr_in address;

 hold->tcp_fd = socket(AF_INET, SOCK_STREAM, 0);
 if (hold->tcp_fd < 0)
  refuse("socket");
 prepare_loopback_address(&address);
 if (bind(hold->tcp_fd, (struct sockaddr *)&address, sizeof address) != 0)
  refuse("bind");
 if (listen(hold->tcp_fd, LISTEN_BACKLOG) != 0)
  refuse("listen");
}

/** hold_loopback_udp_socket - A UDP socket bound to the loopback, so its port
 * is one the system gave and the report can name it. */
static void hold_loopback_udp_socket(WitnessHold *hold)
{
 struct sockaddr_in address;

 hold->udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
 if (hold->udp_fd < 0)
  refuse("socket");
 prepare_loopback_address(&address);
 if (bind(hold->udp_fd, (struct sockaddr *)&address, sizeof address) != 0)
  refuse("bind");
}

/** hold_pty_pair - A pty's two ends.  The slave is the terminal a reader must
 * tell from another character device, and its name is the one fact only this
 * system's own tool can give, so the report carries what ptsname said.  Both
 * ends are opened with O_NOCTTY: a session leader that takes a terminal it
 * opened would answer a question the row did not ask. */
static void hold_pty_pair(WitnessHold *hold)
{
 char *slave_name;

 hold->pty_master = posix_openpt(O_RDWR | O_NOCTTY);
 if (hold->pty_master < 0)
  refuse("posix_openpt");
 if (grantpt(hold->pty_master) != 0)
  refuse("grantpt");
 if (unlockpt(hold->pty_master) != 0)
  refuse("unlockpt");
 slave_name = ptsname(hold->pty_master);
 if (slave_name == NULL)
  refuse("ptsname");
 if (strlen(slave_name) >= sizeof hold->slave_name)
 {
  errno = ENAMETOOLONG;
  refuse("the name of the pty");
 }
 snprintf(hold->slave_name, sizeof hold->slave_name, "%s", slave_name);
 hold->pty_slave = open(hold->slave_name, O_RDWR | O_NOCTTY);
 if (hold->pty_slave < 0)
  refuse("the slave of the pty");
}

/** become_a_session_leader - A session of its own, so a reader of the process
 * table has a session to give that is not the row's own. */
static void become_a_session_leader(void)
{
 if (setsid() < 0)
  refuse("setsid");
}

/** work_in_the_held_folder - The folder the witness holds open as its working
 * folder, which is the answer a reader gives for "where does this process
 * work" and the one a row can check from the outside. */
static void work_in_the_held_folder(const WitnessHold *hold)
{
 if (chdir(hold->held_folder) != 0)
  refuse("chdir");
}

/** note_the_hangup - Catch SIGHUP and do nothing: the process stays, and a
 * reader of the process table must name the signal as caught. */
static void note_the_hangup(int signum)
{
 (void)signum;
}

/** ignore_sigusr2 - SIGUSR2 goes nowhere, so a reader must name it as
 * ignored and a row that sends it sees the witness stay. */
static void ignore_sigusr2(void)
{
 struct sigaction act;

 memset(&act, 0, sizeof act);
 sigemptyset(&act.sa_mask);
 act.sa_handler = SIG_IGN;
 if (sigaction(SIGUSR2, &act, NULL) != 0)
  refuse("sigaction for SIGUSR2");
}

/** catch_sighup - SIGHUP is caught, so a reader must name it as caught and a
 * row that sends it sees the witness stay. */
static void catch_sighup(void)
{
 struct sigaction act;

 memset(&act, 0, sizeof act);
 sigemptyset(&act.sa_mask);
 act.sa_handler = note_the_hangup;
 if (sigaction(SIGHUP, &act, NULL) != 0)
  refuse("sigaction for SIGHUP");
}

/** block_sigusr1_in_the_main_thread - The main thread's mask, exactly
 * SIGUSR1: the two threads beside it block other signals, so a reader that
 * answers per thread has three answers to give and cannot use the process's. */
static void block_sigusr1_in_the_main_thread(void)
{
 sigset_t mask;

 sigemptyset(&mask);
 sigaddset(&mask, SIGUSR1);
 if (pthread_sigmask(SIG_SETMASK, &mask, NULL) != 0)
  refuse("pthread_sigmask of the main thread");
}

/** name_this_thread - Give the calling thread the name @name, spelled the way
 * this system spells it.  One where the system took the name, zero where it has
 * no such call: a thread's name is the one fact of the report no POSIX call
 * carries, so the report says which of the two a row is looking at. */
static int name_this_thread(const char *name)
{
#if defined(__linux__)
 return pthread_setname_np(pthread_self(), name) == 0;
#elif defined(__APPLE__)
 pthread_setname_np(name);
 return 1;
#elif defined(__FreeBSD__)
 pthread_set_name_np(pthread_self(), name);
 return 1;
#elif defined(__NetBSD__)
 pthread_setname_np(pthread_self(), "%s", (void *)name);
 return 1;
#else
 (void)name;
 return 0;
#endif
}

/** block_the_planned_signals - This thread's own mask, exactly the signals its
 * plan names.  A thread inherits the mask of the thread that made it, so each
 * one sets its own and the report says what each really has. */
static void block_the_planned_signals(const WitnessThread *plan)
{
 sigset_t mask;

 sigemptyset(&mask);
 if (plan->blocks_usr1)
  sigaddset(&mask, SIGUSR1);
 if (plan->blocks_chld)
  sigaddset(&mask, SIGCHLD);
 if (pthread_sigmask(SIG_SETMASK, &mask, NULL) != 0)
  refuse("pthread_sigmask of a thread");
}

/** read_back_the_mask - What this thread's mask really is, into the plan the
 * main thread prints: the report is a reading, not the intention. */
static void read_back_the_mask(WitnessThread *plan)
{
 if (pthread_sigmask(SIG_SETMASK, NULL, &plan->mask) != 0)
  refuse("pthread_sigmask reading a thread");
}

/** thread_hold - One thread of the witness: it takes its name, blocks the
 * signals it was planned with, says it is ready, and stays until the process
 * ends, so the state the report names is the state a reader finds. */
static void *thread_hold(void *argument)
{
 WitnessThread *plan = argument;

 plan->name_is_set = name_this_thread(plan->name);
 block_the_planned_signals(plan);
 read_back_the_mask(plan);
 pthread_mutex_lock(&witness_lock);
 threads_ready++;
 pthread_cond_signal(&threads_are_ready);
 while (!witness_is_ending)
  pthread_cond_wait(&witness_is_over, &witness_lock);
 pthread_mutex_unlock(&witness_lock);
 return NULL;
}

/** wait_until_the_threads_are_ready - Wait for both threads to have their name
 * and their mask, without a clock: the "ready" line is printed only when every
 * fact of the report is in place, so a row that reads it asks a reader about a
 * process that is whole. */
static void wait_until_the_threads_are_ready(void)
{
 pthread_mutex_lock(&witness_lock);
 while (threads_ready < THREAD_COUNT)
  pthread_cond_wait(&threads_are_ready, &witness_lock);
 pthread_mutex_unlock(&witness_lock);
}

/** plan_the_threads - The two threads the report names: one blocks SIGCHLD,
 * the other SIGCHLD and SIGUSR1, and neither blocks what the main thread
 * blocks. */
static void plan_the_threads(WitnessThread *threads)
{
 memset(threads, 0, sizeof(WitnessThread) * THREAD_COUNT);
 threads[0].name = THREAD_A_NAME;
 threads[0].blocks_chld = 1;
 threads[1].name = THREAD_B_NAME;
 threads[1].blocks_chld = 1;
 threads[1].blocks_usr1 = 1;
}

/** start_threads - Make the two threads and wait until both are ready. */
static void start_threads(WitnessThread *threads)
{
 int i;

 for (i = 0; i < THREAD_COUNT; i++)
  if (pthread_create(&threads[i].id, NULL, thread_hold, &threads[i]) != 0)
   refuse("pthread_create");
 wait_until_the_threads_are_ready();
}

/** end_the_threads - Let the two threads leave and wait for them, so the
 * process ends with nothing of its own running and a reader that asks
 * afterwards finds no thread of the witness left. */
static void end_the_threads(WitnessThread *threads)
{
 int i;

 pthread_mutex_lock(&witness_lock);
 witness_is_ending = 1;
 pthread_cond_broadcast(&witness_is_over);
 pthread_mutex_unlock(&witness_lock);
 for (i = 0; i < THREAD_COUNT; i++)
  pthread_join(threads[i].id, NULL);
}

/** nameset_word - Whether the system took the name a thread asked for, in the
 * word the report carries. */
static const char *nameset_word(int name_is_set)
{
 if (name_is_set)
  return "yes";
 return "no";
}

/** print_thread_line - One line of the thread report: the name, the signals
 * that thread really blocks, and whether the system took the name. */
static void print_thread_line(const char *name, const sigset_t *mask, int name_is_set)
{
 size_t i;
 int named = 0;

 printf("thread %s blocks", name);
 for (i = 0; i < SIGNAL_COUNT; i++)
  if (sigismember(mask, signals_of_interest[i].number) == 1)
  {
   printf(" %s", signals_of_interest[i].name);
   named = 1;
  }
 if (!named)
  printf(" %s", WORD_NONE);
 printf(" nameset %s\n", nameset_word(name_is_set));
}

/** report_threads - One line per thread of this process, the main thread
 * first: what a reader that answers per thread must give, on a system that
 * answers at all. */
static void report_threads(const WitnessThread *threads)
{
 sigset_t mask;
 int i;

 if (pthread_sigmask(SIG_SETMASK, NULL, &mask) != 0)
  refuse("pthread_sigmask of the main thread");
 print_thread_line(MAIN_THREAD_NAME, &mask, 0);
 for (i = 0; i < THREAD_COUNT; i++)
  print_thread_line(threads[i].name, &threads[i].mask, threads[i].name_is_set);
}

/** disposition_of - What this process does with signal @number: ignored,
 * caught by a handler of its own, or left at its default. */
static int disposition_of(int number)
{
 struct sigaction act;

 memset(&act, 0, sizeof act);
 if (sigaction(number, NULL, &act) != 0)
  return DISPOSITION_DEFAULT;
 if (act.sa_handler == SIG_IGN)
  return DISPOSITION_IGNORED;
 if (act.sa_handler != SIG_DFL)
  return DISPOSITION_CAUGHT;
 return DISPOSITION_DEFAULT;
}

/** print_signal_line - One line naming every signal of this process in the
 * @wanted disposition, or "none" when there is none.  What the process
 * inherited from the row that started it is part of its real state and is
 * named too, so the line is the answer a reader of the process table must
 * give and not only the two signals the witness set. */
static void print_signal_line(const char *head, int wanted)
{
 size_t i;
 int named = 0;

 printf("%s", head);
 for (i = 0; i < SIGNAL_COUNT; i++)
  if (disposition_of(signals_of_interest[i].number) == wanted)
  {
   printf(" %s", signals_of_interest[i].name);
   named = 1;
  }
 if (!named)
  printf(" %s", WORD_NONE);
 printf("\n");
}

/** report_signals - The signals this process ignores and the ones it catches,
 * read back with sigaction. */
static void report_signals(void)
{
 print_signal_line("signal ignored", DISPOSITION_IGNORED);
 print_signal_line("signal caught", DISPOSITION_CAUGHT);
}

/** report_process_facts - The process's own numbers and its working folder:
 * what a reader of the process table gives for the same pid, on every system. */
static void report_process_facts(void)
{
 char here[WITNESS_PATH_SIZE];

 if (getcwd(here, sizeof here) == NULL)
  refuse("getcwd");
 printf("pid %ld\n", (long)getpid());
 printf("ppid %ld\n", (long)getppid());
 printf("group %ld\n", (long)getpgid(0));
 printf("session %ld\n", (long)getsid(0));
 printf("cwd %s\n", here);
}

/** report_held_descriptors - One line per descriptor this process holds,
 * including the three it was started with: a row compares the list with the
 * descriptors a reader finds, so a descriptor the witness did not print would
 * read as one the reader invented. */
static void report_held_descriptors(const WitnessHold *hold)
{
 report_descriptor(STDIN_FILENO, "stdin", NULL);
 report_descriptor(STDOUT_FILENO, "stdout", NULL);
 report_descriptor(STDERR_FILENO, "stderr", NULL);
 report_descriptor(hold->file_fd, "held-file", hold->file_name);
 report_descriptor(hold->folder_fd, "held-folder", hold->held_folder);
 report_descriptor(hold->pipe_read, "pipe-read", NULL);
 report_descriptor(hold->pipe_write, "pipe-write", NULL);
 report_descriptor(hold->local_a, "local-a", NULL);
 report_descriptor(hold->local_b, "local-b", NULL);
 report_internet_socket(hold->tcp_fd, "tcp-listen", "tcp");
 report_internet_socket(hold->udp_fd, "udp", "udp");
 report_descriptor(hold->pty_master, "pty-master", NULL);
 report_descriptor(hold->pty_slave, "pty-slave", hold->slave_name);
}

/** wait_for_the_input_to_close - Block in read(2) until this process's input
 * ends.  No clock and no sleep: the row that started the witness closes the
 * pipe when it has read what it needed, and the witness leaves then, on a host
 * of any speed. */
static void wait_for_the_input_to_close(void)
{
 char buffer[READ_CHUNK];

 for (;;)
 {
  ssize_t got = read(STDIN_FILENO, buffer, sizeof buffer);

  if (got == 0)
   return;
  if (got < 0 && errno != EINTR)
   return;
 }
}

/** take_the_folder_argument - The value of --dir, copied whole or refused.
 * Returns the index of the argument that was taken. */
static int take_the_folder_argument(int argc, char **argv, int at,
                                    char *folder, size_t size)
{
 if (at + 1 >= argc)
  usage();
 if (strlen(argv[at + 1]) >= size)
 {
  errno = ENAMETOOLONG;
  refuse("the folder to hold a file in");
 }
 snprintf(folder, size, "%s", argv[at + 1]);
 return at + 1;
}

/** read_hold_arguments - What the hold mode was asked for: the folder to hold
 * a file in, and whether the witness is to be a session leader of its own and
 * work in the folder it holds.  An argument that is not one of the three takes
 * the usage line. */
static void read_hold_arguments(int argc, char **argv, char *folder, size_t size,
                                int *want_session, int *want_cwd)
{
 int i;

 folder[0] = '\0';
 for (i = 0; i < argc; i++)
 {
  if (strcmp(argv[i], "--dir") == 0)
   i = take_the_folder_argument(argc, argv, i, folder, size);
  else if (strcmp(argv[i], "--session") == 0)
   *want_session = 1;
  else if (strcmp(argv[i], "--cwd") == 0)
   *want_cwd = 1;
  else
   usage();
 }
 if (folder[0] == '\0')
  usage();
}

/** hold_mode - Put the whole state up, print it, and wait for the input to
 * close.  This is the process a reader of the process table is proven
 * against. */
static int hold_mode(int argc, char **argv)
{
 WitnessHold hold;
 WitnessThread threads[THREAD_COUNT];
 char folder[WITNESS_PATH_SIZE];
 int want_session = 0;
 int want_cwd = 0;

 memset(&hold, 0, sizeof hold);
 read_hold_arguments(argc, argv, folder, sizeof folder, &want_session, &want_cwd);
 if (want_session)
  become_a_session_leader();
 absolute_folder(hold.folder, sizeof hold.folder, folder);
 hold_file_and_folder(&hold);
 hold_pipe(&hold);
 hold_local_socket_pair(&hold);
 hold_loopback_tcp_listener(&hold);
 hold_loopback_udp_socket(&hold);
 hold_pty_pair(&hold);
 if (want_cwd)
  work_in_the_held_folder(&hold);
 ignore_sigusr2();
 catch_sighup();
 block_sigusr1_in_the_main_thread();
 plan_the_threads(threads);
 start_threads(threads);
 report_process_facts();
 report_held_descriptors(&hold);
 report_threads(threads);
 report_signals();
 printf("%s\n", READY_WORD);
 fflush(stdout);
 wait_for_the_input_to_close();
 end_the_threads(threads);
 return EXIT_SUCCESS;
}

/** descriptor_number - The number in @text, or the usage line when it is not
 * one: a report about a descriptor nobody named would be an answer about
 * nothing. */
static int descriptor_number(const char *text)
{
 char *end;
 long value = strtol(text, &end, 10);

 if (end == text || *end != '\0' || value < 0 || value > INT_MAX)
  usage();
 return (int)value;
}

/** report_descriptors - What each named descriptor of this process is, one
 * line "fdN=KIND" per number.  A stand-in the editor runs answers for its own
 * descriptors, which is a question only Linux answers from the outside. */
static int report_descriptors(int argc, char **argv)
{
 int i;

 for (i = 0; i < argc; i++)
 {
  int fd = descriptor_number(argv[i]);

  printf("fd%d=%s\n", fd, kind_of_descriptor(fd));
 }
 return EXIT_SUCCESS;
}

/** limit_text - A limit in decimal, or the word for no bound, so a row
 * compares the line with the number its own resource module gives. */
static const char *limit_text(rlim_t value, char *out, size_t size)
{
 if (value == RLIM_INFINITY)
  return LIMIT_UNLIMITED;
 snprintf(out, size, "%llu", (unsigned long long)value);
 return out;
}

/** report_limits - The core-file limit of this process as "core=SOFT HARD":
 * the stand-in a row puts where the editor starts a program answers with its
 * own limit, which no row needs another process's /proc for. */
static int report_limits(void)
{
 struct rlimit limit;
 char soft[NUMBER_SIZE];
 char hard[NUMBER_SIZE];

 if (getrlimit(RLIMIT_CORE, &limit) != 0)
  refuse("getrlimit");
 printf("core=%s %s\n",
        limit_text(limit.rlim_cur, soft, sizeof soft),
        limit_text(limit.rlim_max, hard, sizeof hard));
 return EXIT_SUCCESS;
}

/** privileges_of_this_process - Whether this process can still gain
 * privileges.  Linux answers with prctl and FreeBSD with procctl; a system
 * with neither has no such fact and says so, so a row asserts the build fact
 * instead of dropping what it wanted to know. */
static const char *privileges_of_this_process(void)
{
#if HAVE_DECL_PR_SET_NO_NEW_PRIVS
 int fixed = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0);

 if (fixed < 0)
  return WORD_NONE;
 return fixed ? PRIVILEGES_FIXED : PRIVILEGES_FREE;
#elif HAVE_DECL_PROC_NO_NEW_PRIVS_CTL
# ifdef PROC_NO_NEW_PRIVS_STATUS
 int status = 0;

 if (procctl(P_PID, 0, PROC_NO_NEW_PRIVS_STATUS, &status) != 0)
  return WORD_NONE;
 /* The other answer is PROC_NO_NEW_PRIVS_DISABLE, which is not zero. */
 return status == PROC_NO_NEW_PRIVS_ENABLE ? PRIVILEGES_FIXED : PRIVILEGES_FREE;
# else
 return WORD_NONE;
# endif
#else
 return WORD_NONE;
#endif
}

/** report_privileges - Whether this process may still gain privileges, as
 * "privileges=fixed|free|none". */
static int report_privileges(void)
{
 printf("privileges=%s\n", privileges_of_this_process());
 return EXIT_SUCCESS;
}

/** report_terminal - The terminal of this process's input, or "none": the
 * controlling terminal a reader of the process table names for the same pid,
 * answered from inside by ttyname. */
static int report_terminal(void)
{
 const char *name = ttyname(STDIN_FILENO);

 if (name == NULL)
  name = WORD_NONE;
 printf("terminal=%s\n", name);
 return EXIT_SUCCESS;
}

/** report_mode - The one question of @argv, answered about this process. */
static int report_mode(int argc, char **argv)
{
 if (argc < 1)
  usage();
 if (strcmp(argv[0], "fds") == 0)
  return report_descriptors(argc - 1, argv + 1);
 if (strcmp(argv[0], "limits") == 0)
  return report_limits();
 if (strcmp(argv[0], "privileges") == 0)
  return report_privileges();
 if (strcmp(argv[0], "terminal") == 0)
  return report_terminal();
 usage();
 return EXIT_USAGE;
}

int main(int argc, char **argv)
{
 /* A row reads the report through a pipe, where stdout would otherwise hold
    every line until the process ends and the row would wait for a "ready"
    that is already written. */
 setvbuf(stdout, NULL, _IOLBF, 0);
 if (argc < 2)
  usage();
 if (strcmp(argv[1], "hold") == 0)
  return hold_mode(argc - 2, argv + 2);
 if (strcmp(argv[1], "report") == 0)
  return report_mode(argc - 2, argv + 2);
 usage();
 return EXIT_USAGE;
}
