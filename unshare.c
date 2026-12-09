// unshare [-u] [-p] [-f] cmd [arg ...]: move to new namespaces, then
// run cmd. -u: a new UTS namespace, a copy of the current one. -p: a
// new PID namespace for the children. -f: run cmd in a child, which is
// pid 1 in the new PID namespace, and wait for it.

#include "types.h"
#include "user.h"
#include "ns.h"

static void
usage(void)
{
  printf(2, "usage: unshare [-u] [-p] [-f] cmd [arg ...]\n");
  exit();
}

int
main(int argc, char *argv[])
{
  int i, flags, forkit, pid;

  flags = 0;
  forkit = 0;
  for(i = 1; i < argc && argv[i][0] == '-'; i++){
    if(strcmp(argv[i], "-u") == 0)
      flags |= CLONE_NEWUTS;
    else if(strcmp(argv[i], "-p") == 0)
      flags |= CLONE_NEWPID;
    else if(strcmp(argv[i], "-f") == 0)
      forkit = 1;
    else
      usage();
  }
  if(i == argc)
    usage();
  if(unshare(flags) < 0){
    printf(2, "unshare: failed\n");
    exit();
  }
  if(forkit){
    if((pid = fork()) < 0){
      printf(2, "unshare: fork failed\n");
      exit();
    }
    if(pid > 0){
      while(wait() != pid)
        ;
      exit();
    }
  }
  exec(argv[i], &argv[i]);
  printf(2, "unshare: exec %s failed\n", argv[i]);
  exit();
}
