/* we_optkeys.c -- which option keys a start folder may not set (see we_optkeys.h). */
#include <string.h>
#include <strings.h>
#include "we_optkeys.h"

/* One key a start-folder xwperc may not set. */
typedef struct {
 const char *section;
 const char *key;
} e_opt_user_only;

/* The keys that start a program, choose a command line, name a file or a
   folder the assistant reads, choose where the assistant's requests go and
   which certificates it trusts, name the hosts an engine may reach, name the
   folders a hosted command may read or write, or set the permission dial and
   the web switch.  A project folder anyone can clone (or the assistant itself
   can write) must not choose them, so they are honoured only from the user's
   own config file and from the environment.  Keys added later with the same
   reach belong here too. */
static const e_opt_user_only e_opt_user_only_keys[] = {
 {OPT_SECTION_PROGRAMMING, "AIBackend"},
 {OPT_SECTION_PROGRAMMING, "AIEndpoint"},
 {OPT_SECTION_PROGRAMMING, "AIKeyAddress"},
 {OPT_SECTION_PROGRAMMING, "AIProvider"},
 {OPT_SECTION_PROGRAMMING, "AIProviderName"},
 {OPT_SECTION_PROGRAMMING, "AICAFile"},
 {OPT_SECTION_PROGRAMMING, "AISearchURL"},
 {OPT_SECTION_PROGRAMMING, "AIEditHook"},
 {OPT_SECTION_PROGRAMMING, "AIHostCommand"},
 {OPT_SECTION_PROGRAMMING, "AIHostAdapter"},
 {OPT_SECTION_PROGRAMMING, "AIAgentEngine"},
 {OPT_SECTION_PROGRAMMING, "AIReadRoots"},
 {OPT_SECTION_PROGRAMMING, "AIPolicy"},
 {OPT_SECTION_PROGRAMMING, "AIWeb"},
 {OPT_SECTION_PROGRAMMING, "AIContain"},
 {OPT_SECTION_PROGRAMMING, "AIContainLookups"},
 {OPT_SECTION_PROGRAMMING, "AIContainEnv"},
 {OPT_SECTION_PROGRAMMING, "AIHostEnv"},
 {OPT_SECTION_PROGRAMMING, "AIHostRead"},
 {OPT_SECTION_PROGRAMMING, "AIHostWrite"},
 {OPT_SECTION_PROGRAMMING, "AIEgressHosts"},
 {OPT_SECTION_PROGRAMMING, "AIContainPathAllow"},
 {OPT_SECTION_PROGRAMMING, "AIContainRead"},
 /* The debug adapter is a program the folder would start, as the debugger
    kind is (which the folder is asked about); the info folders are read by
    Help, so a project must not point them at another place. */
 {OPT_SECTION_PROGRAMMING, "DAPAdapter"},
 {OPT_SECTION_GENERAL, "InfoDir"},
 {NULL, NULL}
};

/** e_opt_user_only_section - See we_optkeys.h. */
const char *e_opt_user_only_section(const char *option)
{
 int i;

 if (!option)
  return NULL;
 for (i = 0; e_opt_user_only_keys[i].key; i++)
  if (strcasecmp(e_opt_user_only_keys[i].key, option) == 0)
   return e_opt_user_only_keys[i].section;
 return NULL;
}

/** e_opt_key_is_user_only - See we_optkeys.h. */
int e_opt_key_is_user_only(const char *section, const char *option)
{
 int i;

 if (!section || !option)
  return 0;
 for (i = 0; e_opt_user_only_keys[i].key; i++) {
  if (strncmp(e_opt_user_only_keys[i].section, section, strlen(e_opt_user_only_keys[i].section)) != 0)
   continue;
  if (strcasecmp(e_opt_user_only_keys[i].key, option) == 0)
   return 1;
 }
 return 0;
}
