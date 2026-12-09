// t1: tests the UTS namespace. Prints a line per check, then
// "t1: PASS", or stops at the first "t1: FAIL".

#include "types.h"
#include "user.h"
#include "param.h"
#include "ns.h"

static char host[HOSTNAMESZ];   // t1's hostname when it starts

// Report a failure from a child; the parent prints the FAIL line.
static void
die(char *why)
{
  printf(1, "t1: %s\n", why);
  exit();
}

static int
named(char *want)
{
  char name[HOSTNAMESZ];

  if(gethostname(name, sizeof(name)) < 0)
    return 0;
  return strcmp(name, want) == 0;
}

// Run f in a child. Return 1 if f returned, 0 if it died. xv6's exit()
// has no status, so the child reports through a pipe.
static int
run(void (*f)(void))
{
  int fd[2], pid;
  char c;

  if(pipe(fd) < 0 || (pid = fork()) < 0){
    printf(1, "t1: FAIL: pipe or fork failed\n");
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
    printf(1, "t1: FAIL: %s\n", check);
    exit();
  }
  printf(1, "t1: %s: ok\n", check);
}

// A new namespace starts as a copy of the old one.
static void
copy(void)
{
  if(unshare(CLONE_NEWUTS) < 0)
    die("unshare failed");
  if(!named(host))
    die("the new namespace does not have the old name");
  if(sethostname("t1-copy") < 0 || !named("t1-copy"))
    die("sethostname failed");
}

// A child shares its parent's namespace: it sees the parent's name,
// and the parent sees the name that the child sets.
static void
share(void)
{
  int pid;

  if(unshare(CLONE_NEWUTS) < 0 || sethostname("t1-parent") < 0)
    die("unshare or sethostname failed");
  if((pid = fork()) < 0)
    die("fork failed");
  if(pid == 0){
    if(named("t1-parent"))
      sethostname("t1-child");
    exit();
  }
  wait();
  if(!named("t1-child"))
    die("the child does not share its parent's namespace");
}

// When the table is full, unshare fails and leaves the caller in its
// namespace. Children unshare one at a time until one fails; those
// that succeed keep their namespaces until we close hold[1].
static void
full(void)
{
  int res[2], hold[2], i, n, pid;
  char c;

  if(unshare(CLONE_NEWUTS) < 0 || sethostname("t1-full") < 0)
    die("unshare or sethostname failed");
  if(pipe(hold) < 0)
    die("pipe failed");
  c = 'y';
  for(n = 0; n < NUTS && c == 'y'; n++){
    if(pipe(res) < 0 || (pid = fork()) < 0)
      die("pipe or fork failed");
    if(pid == 0){
      close(res[0]);
      close(hold[1]);
      if(unshare(CLONE_NEWUTS) == 0){
        write(res[1], "y", 1);
        read(hold[0], &c, 1);   // returns when the parent closes hold[1]
      } else if(named("t1-full") && sethostname("t1-still") == 0){
        write(res[1], "n", 1);
      }
      exit();
    }
    close(res[1]);
    c = 0;
    read(res[0], &c, 1);        // 0 bytes if the child died
    close(res[0]);
  }
  close(hold[1]);
  for(i = 0; i < n; i++)
    wait();
  if(c == 'y')
    die("unshare never failed");
  if(c != 'n' || !named("t1-still"))
    die("a failed unshare moved the process to another namespace");

  // Our slot is still in use, so a new namespace must not get it.
  if((pid = fork()) < 0)
    die("fork failed");
  if(pid == 0){
    if(unshare(CLONE_NEWUTS) == 0)
      sethostname("t1-other");
    exit();
  }
  wait();
  if(!named("t1-still"))
    die("our namespace was given to another process");
}

int
main(void)
{
  int i;

  if(gethostname(host, sizeof(host)) < 0){
    printf(1, "t1: FAIL: gethostname failed\n");
    exit();
  }
  result("a new namespace starts as a copy", run(copy));
  result("a child shares its parent's namespace", run(share));
  result("a failed unshare leaves the process in its namespace",
         run(full));
  // Without the release in exit(), the table fills up.
  for(i = 0; i < 20; i++)
    if(!run(copy))
      break;
  result("20 namespaces, one after another", i == 20);
  result("t1's own name never changed", named(host));
  printf(1, "t1: PASS\n");
  exit();
}
