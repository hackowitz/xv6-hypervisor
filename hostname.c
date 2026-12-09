// hostname [name]: print the hostname, or set it to name.

#include "types.h"
#include "user.h"
#include "ns.h"

int
main(int argc, char *argv[])
{
  char name[HOSTNAMESZ];

  if(argc > 2){
    printf(2, "usage: hostname [name]\n");
    exit();
  }
  if(argc == 2){
    if(sethostname(argv[1]) < 0)
      printf(2, "hostname: cannot set %s\n", argv[1]);
    exit();
  }
  if(gethostname(name, sizeof(name)) < 0){
    printf(2, "hostname: cannot get the hostname\n");
    exit();
  }
  printf(1, "%s\n", name);
  exit();
}
