#include "types.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "mmu.h"
#include "x86.h"
#include "proc.h"
#include "spinlock.h"
#include "ns.h"

struct {
  struct spinlock lock;
  struct proc proc[NPROC];
} ptable;

static struct proc *initproc;

// A UTS namespace holds a hostname. fork shares the parent's, and
// unshare gives the caller a copy. ref counts the processes that point
// to a slot; 0 marks a free slot. nslock protects ref and name.
struct utsns {
  int ref;
  char name[HOSTNAMESZ];
};

// A PID namespace numbers the processes in it and in the namespaces
// nested in it: a process has a pid at each level, from 0 (the host's)
// to its own. The first process in a namespace, pid 1, is its init: it
// adopts the namespace's orphans, and the namespace ends when it exits.
// ref counts the processes (pidns and pidns_kids) and the nested
// namespaces that point to a slot; 0 marks a free slot. nslock
// protects ref; ptable.lock protects nextpid and reaper.
struct pidns {
  int ref;
  int level;                  // 0: the host's
  struct pidns *parent;       // one level up; 0 for the host's
  int nextpid;
  struct proc *reaper;        // pid 1, the init; 0 once it has exited
};

static struct spinlock nslock;
static struct utsns utsns[NUTS];
static struct pidns pidns[NPIDNS];

extern void forkret(void);
extern void trapret(void);

static void wakeup1(void *chan);

// The namespace functions of Parts 1, 3 and 4.
static int unshareuts(void);
static int unsharepid(void);
static int allocpids(struct proc *p, struct pidns *ns);
static int nested(struct pidns *a, struct pidns *ns);
static void pidnsput(struct pidns *ns);
static struct proc *reaperof(struct pidns *ns);
static void killall(struct pidns *ns);

void
pinit(void)
{
  initlock(&ptable.lock, "ptable");
  initlock(&nslock, "ns");
}

// Must be called with interrupts disabled
int
cpuid() {
  return mycpu()-cpus;
}

// Must be called with interrupts disabled to avoid the caller being
// rescheduled between reading lapicid and running through the loop.
struct cpu*
mycpu(void)
{
  int apicid, i;
  
  if(readrflags()&FL_IF)
    panic("mycpu called with interrupts enabled\n");
  
  apicid = lapicid();
  // APIC IDs are not guaranteed to be contiguous. Maybe we should have
  // a reverse map, or reserve a register to store &cpus[i].
  for (i = 0; i < ncpu; ++i) {
    if (cpus[i].apicid == apicid)
      return &cpus[i];
  }
  panic("unknown apicid\n");
}

// Disable interrupts so that we are not rescheduled
// while reading proc from the cpu structure
struct proc*
myproc(void) {
  struct cpu *c;
  struct proc *p;
  pushcli();
  c = mycpu();
  p = c->proc;
  popcli();
  return p;
}

//PAGEBREAK: 32
// Look in the process table for an UNUSED proc.
// If found, change state to EMBRYO and initialize
// state required to run in the kernel.
// Otherwise return 0.
static struct proc* allocproc(struct pidns* ns) {
  struct proc *p;
  char *sp;

  acquire(&ptable.lock);

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++)
    if(p->state == UNUSED)
      goto found;

  release(&ptable.lock);
  return 0;

found:
  if (allocpids(p, ns) < 0) {
    release(&ptable.lock);
    return 0;
  }
  p->state = EMBRYO;

  release(&ptable.lock);

  // Allocate kernel stack.
  if((p->kstack = kalloc()) == 0){
    p->state = UNUSED;
    return 0;
  }
  sp = p->kstack + KSTACKSIZE;

  // Leave room for trap frame.
  sp -= sizeof *p->tf;
  p->tf = (struct trapframe*)sp;

  // Set up new context to start executing at forkret,
  // which returns to trapret.
  sp -= 8;
  *(uint64*)sp = (uint64)trapret;

  sp -= sizeof *p->context;
  p->context = (struct context*)sp;
  memset(p->context, 0, sizeof *p->context);
  p->context->rip = (uint64)forkret;

  return p;
}

//PAGEBREAK: 32
// Set up first user process.
void
userinit(void)
{
  struct proc *p;
  extern char _binary_initcode_start[], _binary_initcode_size[];

  // The host's PID namespace, slot 0. No process runs yet, so we need no lock.
  pidns[0].nextpid = 1;
  p = allocproc(&pidns[0]);
  pidns[0].ref = 2;  // init's pidns and pidns_kids
  pidns[0].reaper = p;
  p->pidns_kids = &pidns[0];

  initproc = p;
  if((p->pml4 = setupkvm()) == 0)
    panic("userinit: out of memory?");
  inituvm(p->pml4, _binary_initcode_start, (uint64)_binary_initcode_size);
  p->sz = PGSIZE;
  memset(p->tf, 0, sizeof(*p->tf));
  p->tf->cs = (SEG_UCODE << 3) | DPL_USER;
  p->tf->ss = (SEG_UDATA << 3) | DPL_USER;
  p->tf->rflags = FL_IF;
  p->tf->rsp = PGSIZE;
  p->tf->rip = 0;  // beginning of initcode.S

  safestrcpy(p->name, "initcode", sizeof(p->name));
  p->cwd = namei("/");
  p->root = namei("/");

  // The first process gets the host's UTS namespace, slot 0. No
  // process runs yet, so we need no lock.
  utsns[0].ref = 1;
  safestrcpy(utsns[0].name, "xv6", HOSTNAMESZ);
  p->uts = &utsns[0];

  // this assignment to p->state lets other cores
  // run this process. the acquire forces the above
  // writes to be visible, and the lock is also needed
  // because the assignment might not be atomic.
  acquire(&ptable.lock);

  p->state = RUNNABLE;

  release(&ptable.lock);
}

// Grow current process's memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint sz;
  struct proc *curproc = myproc();

  sz = curproc->sz;
  if(n > 0){
    if((sz = allocuvm(curproc->pml4, sz, sz + n)) == 0)
      return -1;
  } else if(n < 0){
    if((sz = deallocuvm(curproc->pml4, sz, sz + n)) == 0)
      return -1;
  }
  curproc->sz = sz;
  switchuvm(curproc);
  return 0;
}

// Create a new process copying p as the parent.
// Sets up stack to return as if from system call.
// Caller must set state of returned proc to RUNNABLE.
int
fork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *curproc = myproc();

  // Allocate process.
  if ((np = allocproc(curproc->pidns_kids)) == 0) {
    return -1;
  }

  // Copy process state from proc.
  if((np->pml4 = copyuvm(curproc->pml4, curproc->sz)) == 0){
    kfree(np->kstack);
    np->kstack = 0;
    np->state = UNUSED;
    return -1;
  }
  np->sz = curproc->sz;
  np->parent = curproc;
  *np->tf = *curproc->tf;

  // Clear %rax so that fork returns 0 in the child.
  np->tf->rax = 0;

  for(i = 0; i < NOFILE; i++)
    if(curproc->ofile[i])
      np->ofile[i] = filedup(curproc->ofile[i]);
  np->cwd = idup(curproc->cwd);
  np->root = idup(curproc->root);

  acquire(&nslock);
  np->uts = curproc->uts;  // the child shares the parent's hostname
  np->uts->ref++;
  np->pidns_kids = np->pidns;  // allocproc set pidns
  np->pidns->ref += 2;
  release(&nslock);

  safestrcpy(np->name, curproc->name, sizeof(curproc->name));

  pid = pidin(np, curproc->pidns);  // the child's pid as we see it

  acquire(&ptable.lock);

  if (np->pids[np->pidns->level] == 1)
    np->pidns->reaper = np;  // the first process is the namespace's init
  np->state = RUNNABLE;

  release(&ptable.lock);

  return pid;
}

// Set the hostname of the caller's UTS namespace. Every process in
// the namespace sees the new name.
int
sethostname(char *name)
{
  struct proc *curproc = myproc();
  char buf[HOSTNAMESZ];
  if (strlen(name) >= HOSTNAMESZ) return -1;
  strncpy(buf, name, HOSTNAMESZ);
  acquire(&nslock);
  strncpy(curproc->uts->name, buf, HOSTNAMESZ);
  release(&nslock);
  return 0;
}

// Copy the hostname of the caller's UTS namespace to buf, at most n
// bytes with the final 0.
int
gethostname(char *buf, int n)
{
  struct proc *curproc = myproc();
  char name[HOSTNAMESZ];
  acquire(&nslock);
  safestrcpy(name, curproc->uts->name, n);
  release(&nslock);
  strncpy(buf, name, n);
  return 0;
}

// Move the caller to new namespaces, given by flags. If a later flag
// fails, the earlier ones stay done.
int
unshare(int flags)
{
  if(flags & ~(CLONE_NEWUTS|CLONE_NEWPID))
    return -1;
  if((flags & CLONE_NEWUTS) && unshareuts() < 0)
    return -1;
  if((flags & CLONE_NEWPID) && unsharepid() < 0)
    return -1;
  return 0;
}

// Move the caller to a new UTS namespace that starts as a copy of its
// current one. On failure, the caller stays where it was.
static int
unshareuts(void)
{
  struct proc *curproc = myproc();
  struct utsns *ns, *end = utsns + NUTS;

  acquire(&nslock);
  for (ns = utsns; ns < end; ++ns) {
    cprintf("debug uts unshare: %x <= %x < %x\n", utsns, ns, end);
    if (ns->ref == 0) {
      // relocate refcount
      ns->ref++;
      curproc->uts->ref--;
      // copy hostname
      strncpy(ns->name, curproc->uts->name, HOSTNAMESZ);
      // reassign processes' namespace
      curproc->uts = ns;
      release(&nslock);
      return 0;
    }
  }
  // not found
  release(&nslock);
  return -1;
}

// Put the caller's future children in a new PID namespace, nested in
// the caller's; the first becomes pid 1 there. The caller keeps its own
// namespace and pid. Fails if the caller did this before, or at the
// deepest level.
static int
unsharepid(void)
{
  struct proc *curproc = myproc();
  struct pidns *ns, *parent = curproc->pidns;

  if (curproc->pidns_kids != parent) return -1;
  if (parent->level + 1 >= MAXPIDLVL) return -1;

  acquire(&nslock);

  // find first available ns
  for (ns = pidns; ns < &pidns[NELEM(pidns)]; ns++) {
    if (ns->ref == 0) break;
  }

  if (ns == &pidns[NELEM(pidns)]) {
    release(&nslock);
    return -1;
  }

  ns->level = parent->level + 1;
  ns->parent = parent;
  ns->nextpid = 1;
  ns->reaper = 0;
  ns->ref = 1;  // curproc->pidns_kids

  // The parent's reference count is unchanged:
  // -1 for the old pidns_kids, +1 for ns->parent.
  curproc->pidns_kids = ns;

  release(&nslock);
  return 0;
}

// Give p a pid in ns and in every namespace above it, and make ns its
// namespace. Fails once ns's init has exited: the namespace takes no
// new processes. Called with ptable.lock held.
static int
allocpids(struct proc *p, struct pidns *ns)
{
  struct pidns* q;

  // if any parents have exited (reaper is 0 but pids have run already), exit
  for (q = ns; q; q = q->parent)
    if ((q->reaper == 0) && (q->nextpid > 1)) return -1;

  for (q = ns; q; q = q->parent) p->pids[q->level] = q->nextpid++;
  p->pid = p->pids[0];
  p->pidns = ns;
  return 0;
}

// Is namespace a ns itself, or nested in ns?
static int
nested(struct pidns *a, struct pidns *ns)
{
  for (; a && a->level > ns->level; a = a->parent)
    if (a == ns) return 1;
  return 0;
}

// Return p's pid as seen from ns, or 0 if ns cannot see p: p must live
// in ns or in a namespace nested in it.
int
pidin(struct proc *p, struct pidns *ns)
{
  return nested(p->pidns, ns) ? p->pids[ns->level] : 0;
}

// Drop a reference to ns. A namespace no longer used drops its
// reference to its parent.
static void
pidnsput(struct pidns *ns)
{
  /* HW4 Part 3: write this function; see HW4.md. */
}

// The init that adopts the orphans of a process in ns: ns's own, or,
// once it has exited, the first one above that still runs. The host's
// init never exits. Called with ptable.lock held.
static struct proc*
reaperof(struct pidns *ns)
{
  /* HW4 Part 4: write this function; see HW4.md. */
  return initproc;
}

// ns's init is exiting: kill every process in ns and in the namespaces
// nested in it, and take no new ones. Called with ptable.lock held.
static void
killall(struct pidns *ns)
{
  struct proc *p;

  /* HW4 Part 4: write this function; see HW4.md. */
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait() to find out it exited.
void
exit(void)
{
  struct proc *curproc = myproc();
  struct proc *p;
  int fd;

  if(curproc == initproc)
    panic("init exiting");

  // Close all open files.
  for(fd = 0; fd < NOFILE; fd++){
    if(curproc->ofile[fd]){
      fileclose(curproc->ofile[fd]);
      curproc->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(curproc->cwd);
  iput(curproc->root);
  end_op();
  curproc->cwd = 0;
  curproc->root = 0;

  acquire(&nslock);
  curproc->uts->ref--;  // at 0 the slot is free
  release(&nslock);
  curproc->uts = 0;

  acquire(&ptable.lock);

  // Parent might be sleeping in wait().
  wakeup1(curproc->parent);

  // Pass abandoned children to init.
  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->parent == curproc){
      p->parent = initproc;
      if(p->state == ZOMBIE)
        wakeup1(initproc);
    }
  }

  // Jump into the scheduler, never to return.
  curproc->state = ZOMBIE;
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
wait(void)
{
  struct proc *p;
  int havekids, pid;
  struct proc *curproc = myproc();
  
  acquire(&ptable.lock);
  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      if(p->parent != curproc)
        continue;
      havekids = 1;
      if(p->state == ZOMBIE){
        // Found one. Its parent may be in another namespace, so the references
        // go only now.
        pid = pidin(p, curproc->pidns);
        pidnsput(p->pidns);
        pidnsput(p->pidns_kids);
        p->pidns = 0;
        p->pidns_kids = 0;
        kfree(p->kstack);
        p->kstack = 0;
        freevm(p->pml4);
        p->pid = 0;
        p->parent = 0;
        p->name[0] = 0;
        p->killed = 0;
        p->state = UNUSED;
        release(&ptable.lock);
        return pid;
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || curproc->killed){
      release(&ptable.lock);
      return -1;
    }

    // Wait for children to exit.  (See wakeup1 call in proc_exit.)
    sleep(curproc, &ptable.lock);  //DOC: wait-sleep
  }
}

//PAGEBREAK: 42
// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run
//  - swtch to start running that process
//  - eventually that process transfers control
//      via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();
  c->proc = 0;
  
  for(;;){
    // Enable interrupts on this processor.
    sti();

    // Loop over process table looking for process to run.
    acquire(&ptable.lock);
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      if(p->state != RUNNABLE)
        continue;

      // Switch to chosen process.  It is the process's job
      // to release ptable.lock and then reacquire it
      // before jumping back to us.
      c->proc = p;
      switchuvm(p);
      p->state = RUNNING;

      swtch(&(c->scheduler), p->context);
      switchkvm();

      // Process is done running for now.
      // It should have changed its p->state before coming back.
      c->proc = 0;
    }
    release(&ptable.lock);

  }
}

// Enter scheduler.  Must hold only ptable.lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->ncli, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&ptable.lock))
    panic("sched ptable.lock");
  if(mycpu()->ncli != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched running");
  if(readrflags()&FL_IF)
    panic("sched interruptible");
  intena = mycpu()->intena;
  swtch(&p->context, mycpu()->scheduler);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  acquire(&ptable.lock);  //DOC: yieldlock
  myproc()->state = RUNNABLE;
  sched();
  release(&ptable.lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch here.  "Return" to user space.
void
forkret(void)
{
  static int first = 1;
  // Still holding ptable.lock from scheduler.
  release(&ptable.lock);

  if (first) {
    // Some initialization functions must be run in the context
    // of a regular process (e.g., they call sleep), and thus cannot
    // be run from main().
    first = 0;
    iinit(ROOTDEV);
    initlog(ROOTDEV);
  }

  // Return to "caller", actually trapret (see allocproc).
}

// Atomically release lock and sleep on chan.
// Reacquires lock when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  if(p == 0)
    panic("sleep");

  if(lk == 0)
    panic("sleep without lk");

  // Must acquire ptable.lock in order to
  // change p->state and then call sched.
  // Once we hold ptable.lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup runs with ptable.lock locked),
  // so it's okay to release lk.
  if(lk != &ptable.lock){  //DOC: sleeplock0
    acquire(&ptable.lock);  //DOC: sleeplock1
    release(lk);
  }
  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  if(lk != &ptable.lock){  //DOC: sleeplock2
    release(&ptable.lock);
    acquire(lk);
  }
}

//PAGEBREAK!
// Wake up all processes sleeping on chan.
// The ptable lock must be held.
static void
wakeup1(void *chan)
{
  struct proc *p;

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++)
    if(p->state == SLEEPING && p->chan == chan)
      p->state = RUNNABLE;
}

// Wake up all processes sleeping on chan.
void
wakeup(void *chan)
{
  acquire(&ptable.lock);
  wakeup1(chan);
  release(&ptable.lock);
}

// Kill the process with the given pid.
// Process won't exit until it returns
// to user space (see trap in trap.c).
int
kill(int pid)
{
  struct proc *p;
  if (pid < 1) return -1;
  acquire(&ptable.lock);
  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    // FIXME: this should be the "caller's" namespace
    if (pid == pidin(p, p->pidns->parent)) {
      p->killed = 1;
      // Wake process from sleep if necessary.
      if(p->state == SLEEPING)
        p->state = RUNNABLE;
      release(&ptable.lock);
      return 0;
    }
  }
  release(&ptable.lock);
  return -1;
}

//PAGEBREAK: 36
// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [EMBRYO]    "embryo",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  int i;
  struct proc *p;
  struct utsns *ns;
  struct pidns *pns;
  char *state;
  uint64 pc[10];

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    cprintf("%d %s %s", p->pid, state, p->name);
    if(p->uts)
      cprintf(" uts%d", (int)(p->uts - utsns));
    if(p->pidns && p->pidns->level > 0)
      cprintf(" pid %d in pidns%d", p->pids[p->pidns->level],
              (int)(p->pidns - pidns));
    if(p->state == SLEEPING){
      getcallerpcs((uint64*)p->context->rbp, pc);
      for(i=0; i<10 && pc[i] != 0; i++)
        cprintf(" %p", pc[i]);
    }
    cprintf("\n");
  }
  for(ns = utsns; ns < &utsns[NUTS]; ns++)
    if(ns->ref > 0)
      cprintf("uts%d: ref %d, %s\n", (int)(ns - utsns), ns->ref, ns->name);
  for(pns = pidns; pns < &pidns[NPIDNS]; pns++)
    if(pns->ref > 0)
      cprintf("pidns%d: ref %d, level %d, nextpid %d\n", (int)(pns - pidns),
              pns->ref, pns->level, pns->nextpid);
}
