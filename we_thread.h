/**
 * we_thread.h -- the one way the editor starts a thread of its own.
 *
 * A thread inherits the signal mask it is made under.  The signals a program
 * sends the editor (its end, a resize, a child that ended, Ctrl-C) are the
 * editor's own thread's, so a new thread holds them.  The signals of a fault
 * belong to whichever thread faulted: held, they end the process without its
 * crash handler and leave the terminal raw.  A thread whose stack is used up
 * needs a stack of its own for that handler, so each gets one.
 *
 * Shared by the editor and by the small test programs that build one source
 * of it alone, hence inline.
 */
#ifndef WE_THREAD_H
#define WE_THREAD_H

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

/** Room for the crash handler on a thread whose own stack is used up. */
#define WPE_THREAD_SIGNAL_STACK (64 * 1024)

/** What a new thread is told, and the stack its crash handler runs on. */
typedef struct
{
 void *(*run)(void *);
 void *arg;
 char stack[WPE_THREAD_SIGNAL_STACK];
} WpeThreadStart;

/** wpe_thread_main - The new thread: take the signal stack, do the work, give
    it back. */
static inline void *wpe_thread_main(void *data)
{
 WpeThreadStart *start = data;
 stack_t have, own;
 int mine = 0;
 void *result;

 memset(&own, 0, sizeof own);
 own.ss_sp = start->stack;
 own.ss_size = sizeof start->stack;
 if (sigaltstack(NULL, &have) == 0 && (have.ss_flags & SS_DISABLE))
  mine = (sigaltstack(&own, NULL) == 0);        /* a sanitizer sets its own */
 result = start->run(start->arg);
 own.ss_flags = SS_DISABLE;
 if (!mine || sigaltstack(&own, NULL) == 0)
  free(start);
 return result;
}

/** wpe_thread_faults_only - The mask of a new thread: everything but the
    signals of a fault. */
static inline void wpe_thread_faults_only(sigset_t *held)
{
 sigfillset(held);
 sigdelset(held, SIGSEGV);
 sigdelset(held, SIGBUS);
 sigdelset(held, SIGILL);
 sigdelset(held, SIGFPE);
 sigdelset(held, SIGABRT);
 sigdelset(held, SIGTRAP);
}

/**
 * wpe_thread_start - Start a thread that a crash in it still gives the user
 * the terminal back.
 * @thread: receives its id; @detached: nobody will join it; @run, @arg: its
 * work.
 *
 * The caller's signal mask is given back.
 * Return: 0 when the thread runs, else pthread_create's answer or ENOMEM.
 */
static inline int wpe_thread_start(pthread_t *thread, int detached, void *(*run)(void *), void *arg)
{
 WpeThreadStart *start = malloc(sizeof *start);
 pthread_attr_t attr;
 sigset_t mask, before;
 int rc;

 if (start == NULL)
  return ENOMEM;
 start->run = run;
 start->arg = arg;
 rc = pthread_attr_init(&attr);
 if (rc == 0)
 {
  if (detached)
   rc = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  if (rc == 0)
  {
   wpe_thread_faults_only(&mask);
   pthread_sigmask(SIG_SETMASK, &mask, &before);
   rc = pthread_create(thread, &attr, wpe_thread_main, start);
   pthread_sigmask(SIG_SETMASK, &before, NULL);
  }
  pthread_attr_destroy(&attr);
 }
 if (rc != 0)
  free(start);
 return rc;
}

#endif
