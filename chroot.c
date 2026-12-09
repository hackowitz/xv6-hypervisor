// chroot dir cmd [arg ...]: make dir the root directory, then run cmd.

#include "types.h"
#include "user.h"

int
main(int argc, char *argv[])
{
  if(argc < 3){
    printf(2, "usage: chroot dir cmd [arg ...]\n");
    exit();
  }
  if(chroot(argv[1]) < 0){
    printf(2, "chroot: cannot chroot to %s\n", argv[1]);
    exit();
  }
  exec(argv[2], &argv[2]);
  printf(2, "chroot: exec %s failed\n", argv[2]);
  exit();
}
