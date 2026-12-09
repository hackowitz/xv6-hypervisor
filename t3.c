// t3: tests the numbering of the PID namespace. Prints a line per
// check, then "t3: PASS", or stops at the first "t3: FAIL". Run it in
// the host's PID namespace: the nesting check counts levels from there.

#include "types.h"
#include "user.h"
#include "param.h"
#include "ns.h"

static int t3pid;               // t3's pid, in the host's namespace
static int level;               // the namespace level of the caller of deeper()

// Report a failure from a child; the parent prints the FAIL line.
static void
die(char *why)
{
  printf(1, "t3: %s\n", why);
  exit();
}

// Run f in a child. Return the child's pid, as fork returned it, if f
// returned, or 0 if the child died. xv6's exit() has no status, so the
// child reports through a pipe. wait must return what fork returned.
static int
run(void (*f)(void))
{
  int fd[2], pid, w;
  char c;

  if(pipe(fd) < 0 || (pid = fork()) < 0){
    printf(1, "t3: pipe or fork failed\n");
    return 0;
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
  if((w = wait()) != pid){
    printf(1, "t3: fork returned %d, but wait %d\n", pid, w);
    return 0;
  }
  return c == 'y' ? pid : 0;
}

static void
result(char *check, int ok)
{
  if(!ok){
    printf(1, "t3: FAIL: %s\n", check);
    exit();
  }
  printf(1, "t3: %s: ok\n", check);
}

static void
pid2(void)
{
  if(getpid() != 2)
    die("the second process is not pid 2");
}

static void
pid1(void)
{
  if(getpid() != 1)
    die("the first process is not pid 1");
  if(run(pid2) != 2)
    die("pid 1's fork did not return 2");
}

// The caller of unshare keeps its pid; its first child is pid 1 in the
// new namespace, and that one's first child is pid 2.
static void
numbering(void)
{
  int me = getpid(), pid;

  if(unshare(CLONE_NEWPID) < 0)
    die("unshare(CLONE_NEWPID) failed");
  if(getpid() != me)
    die("unshare changed the caller's pid");
  if((pid = run(pid1)) == 0)
    die("pid 1 failed");
  if(pid == 1)
    die("fork returned 1, the child's pid in its own namespace");
}

// kill sees only the caller's namespace: not t3, not pid 0 or -1, but
// pid 2 there.
static void
killer(void)
{
  int pid;

  if(kill(t3pid) == 0 || kill(0) == 0 || kill(-1) == 0)
    die("kill reached a process outside the namespace");
  if((pid = fork()) == 0){
    sleep(1000);
    exit();
  }
  if(pid != 2 || kill(2) < 0 || wait() != 2)
    die("kill 2 did not kill pid 2 in the namespace");
}

static void
isolation(void)
{
  if(unshare(CLONE_NEWPID) < 0)
    die("unshare(CLONE_NEWPID) failed");
  if(run(killer) == 0)
    die("pid 1 failed");
}

// Namespaces nest, down to level MAXPIDLVL - 1. A nested pid 1 is pid 2
// one level up, as the first child of the pid 1 there.
static void
deeper(void)
{
  if(getpid() != 1)
    die("the first process at a nested level is not pid 1");
  if(unshare(CLONE_NEWPID) < 0){
    if(level < MAXPIDLVL - 1)
      die("unshare failed above the deepest level");
    return;
  }
  if(level == MAXPIDLVL - 1)
    die("unshare succeeded at the deepest level");
  level++;
  if(run(deeper) != 2)
    die("a nested pid 1 is not pid 2 one level up");
}

static void
nesting(void)
{
  if(unshare(CLONE_NEWPID) < 0)
    die("unshare(CLONE_NEWPID) failed");
  level = 1;
  if(run(deeper) == 0)
    die("pid 1 failed");
}

// A process gets one new namespace for its children, not two.
static void
twice(void)
{
  if(unshare(CLONE_NEWPID) < 0)
    die("unshare(CLONE_NEWPID) failed");
  if(unshare(CLONE_NEWPID) == 0)
    die("a second unshare(CLONE_NEWPID) succeeded");
}

int
main(void)
{
  int i;

  t3pid = getpid();
  result("pid 1 and 2 in a new namespace", run(numbering));
  result("kill sees only the caller's namespace", run(isolation));
  result("namespaces nest, down to the deepest level", run(nesting));
  result("a second unshare(CLONE_NEWPID) fails", run(twice));
  // Without the references dropped in wait(), the table fills up.
  for(i = 0; i < 20; i++)
    if(run(numbering) == 0)
      break;
  result("20 namespaces, one after another", i == 20);
  result("t3's own pid never changed", getpid() == t3pid);
  printf(1, "t3: PASS\n");
  exit();
}
