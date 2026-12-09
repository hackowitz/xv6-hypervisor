// t2: tests chroot. Prints a line per check, then "t2: PASS", or
// stops at the first "t2: FAIL". The image is /t2c, which holds the
// file "inside"; the host's /README must not be reachable from it.

#include "types.h"
#include "user.h"
#include "fcntl.h"

// Report a failure from a child; the parent prints the FAIL line.
static void
die(char *why)
{
  printf(1, "t2: %s\n", why);
  exit();
}

static int
can(char *path)
{
  int fd;

  if((fd = open(path, O_RDONLY)) < 0)
    return 0;
  close(fd);
  return 1;
}

// Run f in a child. Return 1 if f returned, 0 if it died. xv6's exit()
// has no status, so the child reports through a pipe.
static int
run(void (*f)(void))
{
  int fd[2], pid;
  char c;

  if(pipe(fd) < 0 || (pid = fork()) < 0){
    printf(1, "t2: FAIL: pipe or fork failed\n");
    exit();
  }
  if(pid == 0){
    close(fd[0]);
    f();
    write(fd[1], "y", 1);
    exit();
  }
  close(fd[1]);
  c = 0;
  read(fd[0], &c, 1);           // 0 bytes if the child died
  close(fd[0]);
  wait();
  return c == 'y';
}

static void
result(char *check, int ok)
{
  if(!ok){
    printf(1, "t2: FAIL: %s\n", check);
    exit();
  }
  printf(1, "t2: %s: ok\n", check);
}

static void
enter(void)
{
  if(chroot("/t2c") < 0)
    die("chroot failed");
}

static void
confined(void)
{
  if(!can("/inside"))
    die("/inside is not the image's file");
  if(can("/README"))
    die("the host's /README is reachable");
}

// Absolute paths start at the new root.
static void
absolute(void)
{
  enter();
  confined();
}

// A child inherits its parent's root. (The process that called chroot
// does not show this: it is confined through its cwd, too.)
static void
inherit(void)
{
  enter();
  if(!run(confined))
    die("the child is not confined");
}

// chroot also moves the working directory to the new root.
static void
cwd(void)
{
  enter();
  if(!can("inside"))
    die("the working directory is not the new root");
}

// ".." at the root stays at the root.
static void
dotdot(void)
{
  enter();
  if(chdir("..") < 0 || !can("inside"))
    die("cd .. left the root");
  if(can("../README") || can("/../README") || can("../../README"))
    die("the host's README is reachable through ..");
}

// A chroot inside the image, followed by "..", cannot climb out either.
static void
nested(void)
{
  int i;

  enter();
  if(mkdir("x") < 0 || chroot("x") < 0)
    die("mkdir x or chroot x failed");
  for(i = 0; i < 5; i++)
    chdir("..");
  if(can("inside") || can("README"))
    die("escaped from x");
}

// The root must be a directory.
static void
file(void)
{
  if(chroot("/README") == 0)
    die("chroot to a file succeeded");
}

static void
cleanup(void)
{
  unlink("/t2c/x");
  unlink("/t2c/inside");
  unlink("/t2c");
}

int
main(void)
{
  int fd;

  cleanup();                    // what an earlier run left behind
  if(!can("/README") || mkdir("/t2c") < 0 ||
     (fd = open("/t2c/inside", O_CREATE|O_RDWR)) < 0){
    printf(1, "t2: FAIL: cannot set up /t2c\n");
    exit();
  }
  close(fd);
  result("absolute paths start at the new root", run(absolute));
  result("a child inherits the root", run(inherit));
  result("chroot moves the working directory to the root", run(cwd));
  result(".. at the root stays at the root", run(dotdot));
  result("a nested chroot cannot climb out", run(nested));
  result("chroot to a file fails", run(file));
  result("t2's own root never changed", can("/README") && !can("/inside"));
  cleanup();
  printf(1, "t2: PASS\n");
  exit();
}
