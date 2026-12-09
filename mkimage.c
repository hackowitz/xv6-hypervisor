// mkimage dir [name ...]: make dir a root directory for chroot. It gets
// hard links to the programs below, to /console, and to each name given
// (a file in /). Names that exist are kept, so it can run again.

#include "types.h"
#include "stat.h"
#include "user.h"

static char *files[] = {
  "cat", "console", "echo", "grep", "hostname", "kill", "ln", "ls",
  "mkdir", "rm", "sh", "wc",
};

static void
add(char *dir, char *name)
{
  char src[64], dst[64];
  struct stat st;

  if(strchr(name, '/') || strlen(dir) + strlen(name) + 2 > sizeof(dst)){
    printf(2, "mkimage: bad name %s\n", name);
    return;
  }
  strcpy(src, "/");
  strcpy(src + 1, name);
  strcpy(dst, dir);
  strcpy(dst + strlen(dst), "/");
  strcpy(dst + strlen(dst), name);
  if(stat(dst, &st) == 0)
    return;
  if(link(src, dst) < 0)
    printf(2, "mkimage: cannot link %s to %s\n", src, dst);
}

int
main(int argc, char *argv[])
{
  struct stat st;
  int i;

  if(argc < 2){
    printf(2, "usage: mkimage dir [name ...]\n");
    exit();
  }
  if(mkdir(argv[1]) < 0 && (stat(argv[1], &st) < 0 || st.type != T_DIR)){
    printf(2, "mkimage: cannot create %s\n", argv[1]);
    exit();
  }
  for(i = 0; i < sizeof(files)/sizeof(files[0]); i++)
    add(argv[1], files[i]);
  for(i = 2; i < argc; i++)
    add(argv[1], argv[i]);
  exit();
}
