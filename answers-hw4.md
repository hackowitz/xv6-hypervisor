# HW4 answers

Fill in this file and hand it in with your code. Replace each
`(your answer)` with two or three sentences. Keep the question numbers
(part.question), and do not delete the questions.

- **Name:** Noah Jackowitz
- **Machine and environment you tested on** QEMU on arch linux with x86 CPU
- **How far did you get?** Parts 1 and 2 pass; part 3 fails, and I did not attempt part 4. I'm on a family vacation and I haven't had the time I would have liked to spend on it on such short notice; I hope the ~3/4 parts done is enough for the ~70% I need, but if not I understand.


## Part 1: The UTS namespace

### Question 1.1

> Why does `fork` share the UTS namespace, while `unshare` gives the caller a copy? What would a container's processes see if `fork` gave every child a copy?

**Answer:** The purpose of `unshare` is to create a new namespace, the purpose of a namespace is to be shared across a process tree. If `fork` gave every child a new namespace, every process (including countainers) would see themselves as the only process, with PID 1.

### Question 1.2

> When can a slot of `utsns[]` be reused? Suppose `exit()` did not drop the reference: after how many `unshare -u` commands (each in a process that exits) does `unshare` fail, and why that number?

**Answer:** Availability is tracked with reference counting; if `ns->ref == 0` the slot is free. If `exit()` did not drop the reference, the slot would never be freed and `unshare` would fail after the 8th (`NUTS`, accounting for the root namespace created by `userinit`) call, since disused namespaces are never freed.

### Question 1.3

> `hostname c1` runs in a child process of the shell. Why does it change the shell's prompt? What does `unshare -u hostname c1` change, and why?

**Answer:** If the shell and the child process share a namespace, modifications to the namespace in the child are visible to the shell. `unshare -u hostname c1` has no visible effect; it creates a new process with a new namespace, which sets the name of the namespace and immediately terminates, leaving the renamed child namespace unused.

### Question 1.4

> Why do `sethostname()` and `gethostname()` copy the name through a local buffer, instead of copying between user memory and `uts->name` while they hold `nslock`? xv6 never pages user memory out; name a kernel in which the shortcut would be a real bug, and what goes wrong.

**Answer:** The kernel should avoid holding a lock while accessing user memory, since the user memory access can cause a page fault. Copying user memory to the kernel stack first, then holding the lock for a kernel-to-kernel copy avoids this possibility. Linux could encounter a real bug here: the user memory access  faults, the kernel process sleeps while waiting for the page, still holding the lock, which violates locking rules. I think this could cause a kernel deadlock or an explicit kernel error depending on the implementation.

### Question 1.5

> Suppose `userinit()` did not set `p->uts`. Follow the first `fork()` and the shell's first prompt: what does the kernel read and write, at which addresses, and why does it not fault? What would change if xv6 linked user programs at 0x1000 and left page 0 unmapped?

**Answer:** `p->uts` points to address 0, and this `p->uts` pointer is shared with child processes. Since the address is mapped, no error occurs, but the first access to this address is by `sh`, which reads the wrong values for `p->uts->name`, and prints garbage. If page 0 was unmapped, this would be a page fault instead of silent unexpected behavior - which seems preferable.


## Part 2: `chroot`, a root directory per process

### Question 2.1

> Why does our `chroot` move the working directory, when Linux's does not? Describe the escape it closes, step by step, as `t2`'s "nested chroot" check runs it.

**Answer:** Linux uses functions `follow_dotdot()` and `follow_dotdot_rcu()`, while XV6 makes special links with name ".." in the filesystem itself. If the cwd is outside the new root, `follow_dotdot*` can check for an excape, while xv6 would blindly follow the link. Our implementation checks at each step of the walk if `ip == root`, which never happens if the initial point is outside the root, wo se must move the cwd to within the new root.

### Question 2.2

> Why is changing `namex()` enough to confine every system call? Name one way a process can still use a file outside its root after it calls `chroot` (hint: not a path name).

**Answer:** `namex` is used to resolve every path name to an inode, and so is a simpler sollution than changing every system call. If a process already has a file open, the file handle will survive a chroot and can be used even if it's path lies outside the new root inode.

### Question 2.3

> Why must the `..` check come before `dirlookup()`? What does `nameiparent("/..")` return with your `namex()`, and why do the callers of `nameiparent()` not mind?

**Answer:** `dirlookup` could panic, when `..` should have no effect. `nameiparent("/..")` returns the root inode for the process. I don't know what `nameiparent` is supposed to do, and it has no docstring, so I can't speak to why this behavior is acceptable or not, except that it's consistent with the behavior of the "true" filesystem root.

### Question 2.4

> Suppose `fork()` did not copy `root`, and `namex()` tested `curproc && curproc->root` instead of `curproc` before using the root. Which processes would be confined, which would not, and why does `t2` check absolute paths in a **child** of the process that called `chroot`?

**Answer:** In my implementation, `chroot`-ed processes would get the true filesystem root, not the processes' root. `t2` checks absolute paths in a child to verify that forked processes inherit the root of their parents, otherwise the chrooted process could excape through it's child.

### Question 2.5

> What does a container in `/ctr/c1` still share with the host? Give one thing it can do to the host's files, and one thing it can do to the host's processes (before Part 3).

**Answer:** It shares files via hardlinks, so it coould still modify shared host files - but not delete or rename them from the host. Teh container can also kill host processes, per the part 3 problem description.


## Part 3: The PID namespace

### Question 3.1

> Why does `CLONE_NEWPID` apply to the caller's children, while `CLONE_NEWUTS` applies to the caller itself?

**Answer:** a PID cannot be changes after process creation, but the namespace can - so newpit must apply to children only, not the caller itself.

### Question 3.2

> Why does `wait()` drop the namespace references, and not `exit()`? Describe a sequence of events that goes wrong if `exit()` drops them.

**Answer:** Bevcause the process's pid must be mapped via it's parent namespaces - so the reference must still be held. If not, the pidns slot might have been freed and reused by a different process, which would use the wrong level values.

### Question 3.3

> xv6's `init` compares `fork`'s return value with `wait`'s. Suppose `fork()` returned the global pid, `np->pid`, but `wait()` returned `pidin()`. What would the init of a container (say, `unshare -p -f init`) do, and why?

**Answer:** The check `wpid != pid` could get unexpected results and exit before cleaning up all orphans.

### Question 3.4

> A process lives in a level-2 namespace. How many pids does it have, and which processes see each of them? Can a process in the level-1 namespace above it `kill` it? Can a process in a sibling level-2 namespace?

**Answer:** There aree 3 pids, one for each level 0-2. Any process than can name it can kill it, per the assignment, so a parent _or_ peer could kill it.

### Question 3.5

> What could a container do to the host if `kill()` matched `p->pid`? And with `pidin()`, but without the check for pid 0?

**Answer:** A container could kill the host's init process at pid 0.


## Part 4: The init of a PID namespace

### Question 4.1

> What would change if orphans in a container went to the host's init, as in plain xv6? Think of a service manager running as the container's init.

**Answer:** (your answer)

### Question 4.2

> Why must `killall()` kill the processes of nested namespaces too? What would a process in a nested namespace see, and who would reap it, if it lived on?

**Answer:** (your answer)

### Question 4.3

> Linux's `zap_pid_ns_processes()` waits until the namespace's processes are gone before the init finishes exiting; ours does not. What can the host observe, for a short while, with ours that it cannot with Linux's? (Hint: `t4`'s pipe.)

**Answer:** (your answer)

### Question 4.4

> After the init of a namespace exits, the process that called `unshare(CLONE_NEWPID)` can no longer fork at all. Why? Is that a reasonable rule, and what does Linux do?

**Answer:** (your answer)
