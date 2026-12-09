// t4: tests the init of a PID namespace. Prints a line per check, then
// "t4: PASS", or stops at the first "t4: FAIL".

#include "types.h"
#include "user.h"
#include "ns.h"

static int out[2];              // the killed namespace holds the write end
static int ready[2];            // its pid 1 writes once all are running

// Report a failure from a child; the parent prints the FAIL line.
static void
die(char *why)
{
  printf(1, "t4: %s\n", why);
  exit();
}

// Run f in a child. Return 1 if f returned, 0 if it died. xv6's exit()
// has no status, so the child reports through a pipe.
static int
run(void (*f)(void))
{
  int fd[2], pid;
  char c;

  if(pipe(fd) < 0 || (pid = fork()) < 0){
    printf(1, "t4: pipe or fork failed\n");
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
  wait();
  return c == 'y';
}

static void
result(char *check, int ok)
{
  if(!ok){
    printf(1, "t4: FAIL: %s\n", check);
    exit();
  }
  printf(1, "t4: %s: ok\n", check);
}

// Pid 1 forks A (pid 2); A forks B (pid 3) and exits. B, an orphan,
// must go to pid 1, whose second wait returns it.
static void
adopter(void)
{
  int a, w1, w2;

  if((a = fork()) == 0){
    if(fork() == 0){
      sleep(20);
      exit();
    }
    exit();
  }
  w1 = wait();
  w2 = wait();
  if(a != 2 || w1 != 2 || w2 != 3){
    printf(1, "t4: fork returned %d, the waits %d and %d\n", a, w1, w2);
    die("pid 1 did not get its orphan, pid 3");
  }
}

static void
orphans(void)
{
  if(unshare(CLONE_NEWPID) < 0)
    die("unshare(CLONE_NEWPID) failed");
  if(!run(adopter))
    die("pid 1 failed");
}

// Sleep for 5 seconds, then report that we are still alive.
static void
linger(void)
{
  sleep(500);
  write(out[1], "x", 1);
  exit();
}

// Pid 1 of the namespace: start pid 2 and a nested pid 1, which hold
// the write end of out, then wait to be killed.
static void
container(void)
{
  close(out[0]);
  if(fork() == 0)
    linger();
  if(unshare(CLONE_NEWPID) < 0)
    die("unshare(CLONE_NEWPID) in pid 1 failed");
  if(fork() == 0)
    linger();
  close(out[1]);
  write(ready[1], "r", 1);
  for(;;)
    sleep(100);
}

// The host kills the namespace's pid 1 by the pid fork returned. Every
// process in the namespace, and in the one nested in it, must die with
// it: then no one holds the write end of out, and read returns 0. No
// process can join the namespace afterwards.
static void
killinit(void)
{
  int pid;
  char c;

  if(unshare(CLONE_NEWPID) < 0 || pipe(out) < 0 || pipe(ready) < 0)
    die("unshare or pipe failed");
  if((pid = fork()) == 0){
    container();
    exit();
  }
  close(out[1]);
  close(ready[1]);
  if(pid < 0 || read(ready[0], &c, 1) != 1)
    die("the namespace did not start");
  if(kill(pid) < 0)
    die("the host cannot kill the namespace's pid 1");
  if(read(out[0], &c, 1) != 0)
    die("a process outlived its namespace's pid 1");
  if(wait() != pid)
    die("wait did not return pid 1");
  if((pid = fork()) == 0)
    exit();
  if(pid > 0){
    wait();
    die("fork into a namespace whose pid 1 has exited succeeded");
  }
}

int
main(void)
{
  result("an orphan goes to pid 1", run(orphans));
  result("when pid 1 dies, its namespace dies", run(killinit));
  printf(1, "t4: PASS\n");
  exit();
}
