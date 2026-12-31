/* xwpe-sweep.c -- `xwpe-contain --sweep DEV INO PATH`: remove a folder of the editor's own in a
 * process that goes on by itself.
 *
 * A part of the helper program only.  It restricts nothing and runs no command: it removes one folder,
 * the one with that device and inode, with the editor's own tree walk (we_treedrop.c), which follows no
 * link and leaves another file system alone.
 */
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "we_contain_proto.h"
#include "we_path.h"
#include "we_treedrop.h"

#define SWEEP_MODE      0700        /* the bits of the folders it is asked to remove */
#define SWEEP_NICE      19
#define SWEEP_FDS       65536L      /* the descriptors closed when the system names no limit */
#define SWEEP_ARGC      5

/**
 * sweep_apart - Keep none of the editor's streams and descriptors.
 *
 * What the user gets: the removal outlives the editor and holds nothing of it: no terminal, no lock, no pipe.
 */
static void sweep_apart(void)
{
 long fd, most = sysconf(_SC_OPEN_MAX);
 int nul = open("/dev/null", O_RDWR);

 if (nul >= 0) {
  dup2(nul, STDIN_FILENO);
  dup2(nul, STDOUT_FILENO);
  dup2(nul, STDERR_FILENO);
 }
 if (most < 0 || most > SWEEP_FDS)
  most = SWEEP_FDS;
 for (fd = STDERR_FILENO + 1; fd < most; fd++)
  close((int)fd);
}

/** sweep_alone - The process that removes @path and ends. */
static void sweep_alone(const char *path, dev_t dev, ino_t ino)
{
 char lost[WPE_PATH_SIZE];

 sweep_apart();
 if (chdir("/") != 0)
  _exit(EXIT_FAILURE);
 (void)setpriority(PRIO_PROCESS, 0, SWEEP_NICE);   /* the user's own work comes first */
 _exit(wpe_tree_drop(path, dev, ino, SWEEP_MODE, LONG_MAX, lost, sizeof lost, NULL) < 0);
}

/**
 * wpe_sweep_main - Start the removal of a folder of the editor's and answer at once.
 * @argc, @argv: the helper's command line, `--sweep DEV INO PATH`.
 * Return: 0 when the removing process runs on its own, else 1.
 *
 * What the user gets: a folder with more entries than the editor removes while he waits still leaves
 * memory, also when he has quit meanwhile.  The removing process is in a session of its own before this
 * one answers, so nothing that ends the editor's commands reaches it.
 */
int wpe_sweep_main(int argc, char **argv)
{
 int status = 0;
 pid_t between;

 if (argc != SWEEP_ARGC)
  return 1;
 between = fork();
 if (between == 0) {
  pid_t sweeper;

  if (setsid() < 0)
   _exit(EXIT_FAILURE);
  sweeper = fork();
  if (sweeper == 0)
   sweep_alone(argv[4], (dev_t)strtoull(argv[2], NULL, 10), (ino_t)strtoull(argv[3], NULL, 10));
  _exit(sweeper < 0 ? EXIT_FAILURE : EXIT_SUCCESS);
 }
 if (between < 0 || waitpid(between, &status, 0) != between)
  return 1;
 return WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS ? 0 : 1;
}
