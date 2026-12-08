# HW3 answers

Fill in this file and hand it in with your code (your HW1 and HW2
answers stay in answers.md and answers-hw2.md). Replace each
`(your answer)` with two or three sentences. Keep the question numbers
(part.question), and do not delete the questions.

- **Name:** Noah Jackowitz
- **Machine and environment you tested on** (QEMU with or without KVM, or Bochs): QEMU/KVM on x86 linux
- **How far did you get?** (for example "the guest boots to a shell", or "stuck in part 4"): The guest boots and all test pass (after needing some help from Codex in part 4)


## Part 1: A guest in ring 3

### Question 1.1

> In 64-bit mode the guest kernel cannot run in ring 1 (see "Why not ring 1?"). Suppose it did anyway, with the same shadow page tables. Name one piece of host memory it could then read or write that it cannot from ring 3, and the SDM rule that allows it.

**Answer:** Paging treats all rings $\lt 3$ as priveleged, and so it could read the host kernel in high address space. SDM 5.6.1 explains this explicitly, with several items detailing that data may be read from (if read protection key allows) and written to (if write protection key allows) any supervisor-mode address.

### Question 1.2

> The guest kernel is linked at 4 TB. What would go wrong if it kept the host's `KERNBASE`, 8 TB, and the hypervisor mapped it there in the shadows? Think of the first trap from the guest.

**Answer:** The host's own kernel lives in the guest's memory at 8TB. The first trap from the guest would stay within the guest rather than exiting to the host, and so never successfully exit. I'm guessing this would cause a triple fault almost immediately, on the first memory access.

### Question 1.3

> `pv_enter()` points `TSS.RSP0` just below its own frame. Suppose it left `RSP0` at the top of the kernel stack. Describe what the guest's first exit would overwrite and what would happen when `pv_exit` returns.

**Answer:** It would overwrite the trap frame for `runpv`, which invoked `pvrun` (which invokes `pv_enter` and `pv_exit`) `pv_exit` would incorrectly return into the guest instead of `runpv`.

### Question 1.4

> A host timer tick arrives while the guest runs. List, in order, the functions it passes through in the host kernel until the guest runs again, and say why `pvhandle()` calls `yield()` for it.

**Answer:**
- `trap` traps the interrupt and decides in the first `if` statement to call...
- `pvexit`, which calls...
- `pv_exit`, which returns to `pv_enter`'s caller, ...
- `pvloop`, which calls...
- `pvhandle`, which checks `trapno == T_IRQ0 + IRQ_TIMER` and calls...
- `yield` to give control to the host scheduler, lust like any other user program.

The reason `pvhandle` calls `yield` is because the guest is a user program and needs to behave like one. The host uses timer interrupts to schedule user programs, and the guest is no different.

### Question 1.5

> The hypercall gate has DPL 3, so the guest's user programs can reach it as well as the guest's kernel. Why can't the hypervisor simply give the gate DPL 1 or 2 and let only the guest kernel through? (Which CPL does the guest kernel run at?)

**Answer:** The guest kernel itself is in ring 3, and the DPL must be high enough for the guest kernel to call it, so it must be `DPL=3`. If the CPL were lower (1 or 2), hypercalls from the guest kernel would trigger a general protection fault. I'm guessing this means the `hypercall` implementation in part 3 must check in software whether the calling process is a guest kernel or guest user program, but this is speculation until I reach that part of the assignment.

## Part 2: Shadow page tables

### Question 2.1

> `pvfill()` gives every shadow entry `PTE_U`, including the guest kernel's pages. What keeps the guest's user programs from reading the guest kernel's memory? What would they be able to do if `pvfill()` skipped the mode check in step 3 of the contract? Give an example with xv6's `struct proc`.

**Answer:** The guest kernel itself runs in ring 3 so the paging hardware must actually have the user bit set in the shadow page table. Tp preserve memory safety, the host kernel keeps two separate shadow page tables and manages the permissions in software. If the host did not have this check, the guest user programs could control guest kernel memory and escape. I'm not exactly sure where the `struct proc` plays into this, but the `pv.user` flag is checked by the host and the guest must set this flag for guest user processes.

### Question 2.2

> In the stats line at the beginning of this handout, the guest made 144 `CR3` loads and took 10907 shadow fills, about 75 per load. Most of these refill the guest kernel's own mappings, which are the same in every one of the guest's page tables. Propose a way to keep them across a `CR3` load. What must the guest promise for it to be correct, and which feature of the real CPU does the same (SDM 5.10.2.4)?

**Answer:** The guest kernel must be mapped to the same virtual address range in all guest processes, so they can safely be skipped by a cache invalidation. X86 allows "global paging" for leaves of the pageing structure that are unaffected by paging caches. In software, the page table flushing hypercall could skip these pages with the global flag (bit 8) set.

### Question 2.3

> Suppose `pvwalk()` did not check the table addresses in the guest's entries. Describe what a malicious guest kernel could write in its page tables to make the host read memory outside the guest, and what the host would do with what it read.

**Answer:** The guest addresses are used to index into the host's `pv.mem[]` array. A malicious guest could access memory at an out-of-bounds address to access the host's `pv.hostrsp` (at 3 pages past `NPVPAGES`) and modify the value to return control into the guest on a VM exit, instead of to the hypervisor.

### Question 2.4

> A guest user program reads the byte at 0x40000100000, the guest kernel's first page. Follow the access step by step, from the CPU's fault to the guest kernel's message that kills the program: which shadow is loaded, why it has no entry, what `pvwalk()` and `pvfill()` return, and what `pvhandle()` does next. (Part 4 delivers the fault; you can answer from `pvhandle()`'s code.)

**Answer:**
- `trap` sees the interrupt is `fromguest` and calls...
- `pvexit`, which calls...
- `pvexit`, which calls...
- `pv_exit`, which returns to `pv_enter`'s caller, ...
- `pvloop`, which calls...
- `pvhandle`, which checks `trapno == T_PGFLT` and calls...
- `pvfill`, which looks up the address and permissions via...
- `pvwalk`, which finds the appropriate page and unsets the user permission flag and returns success to...
- `pvfill` checks the permission is not set for teh user process and returns failure to...
- `pvhandle` which sees the guest should page fault and injects the error to the guest with...
- `pvtrap`, which I will write in part 4.

## Part 3: Paravirtualizing the guest kernel

### Question 3.1

> xv6 reads `IF` with `readrflags()` in `mycpu()`, `pushcli()`, `popcli()` and `sched()`. For each, say what would go wrong in the guest with the native version, as if the others had been fixed. Why does the same code work in the host kernel?

**Answer:** `popq` is a sensitive unpriveleged instruction, and so the guest would see host rflags instead of it's own virtual rflags.
- `mycpu()`: The guest kernel would panic when observing the physical IF==1 insteaf of the virtual IF==0
- `pushcli()`: The guest might set the wrong value for `mycpu()->intena` which would cause the matching `popcli` to call `sti()` when it should not
- `popcli()`: The guest would panic if the physical IF==1, even when the vif==0.
- `sched()`: The guest kernel would panic if physical interrupts are enabled but virtual interrupts are not

In each of these cases, this is not a problem on the host, because the rflags read and written with `pushq` and `popq` are the same between the real hardware and the expected values.

### Question 3.2

> `cli()` makes no hypercall. How and when does the hypervisor learn that the guest's interrupts are off? Suppose it delivered the timer interrupt anyway while the guest holds `ptable.lock` in `scheduler()`. What would the guest's timer handler do, and how would the guest fail?

**Answer:** The hypervisor uses the `pvcpu` in shared memory with the guest to observe the virtual interrupt flag. If the host interrupted the guest regardless during the CPU scheduler, `trap` would call `wakeup`, which would attempt to acquire the `&ptable.lock` that is already held by the interrupted `scheduler()` and deadlock the guest kernel.

### Question 3.3

> Suppose `sti()` did not check `pvcpu.pending`. Which interrupts would wait, and for how long at most? Think of a disk request in Part 5: the device finishes it and raises IRQ 14 while the guest is inside `iderw()`, holding `disk.lock`. Which programs in the guest would get slower, and by how much per request?

**Answer:** Maskable interrupts would wait. The guest would wait until the next interrupt; the timer might wait up to `lapic[TICR] == 10000000` clock cycles (~10ms on 1GHz CPU); Programs with device I/O (keybopard input, terminal output, reading/writing files, etc) woudl get slower, by up to 1 timer period (~10ms) per request.

### Question 3.4

> `MOV` from `CR2` is privileged, so `rcr2()` must change anyway. But suppose it were not: would the guest's page-fault handler read the right address from the real `CR2`? Think of what happens between the guest's fault and the moment its handler reads `CR2`, right after a `CR3` load emptied the shadows.

**Answer:** No, the host may have had a page fault during the VM exit, which would occur _after_ the guest's page fault set `CR2` but _before_ injecting the interrupt to the guest. This would cause the guest to see the incorrect value.

## Part 4: Traps and interrupts

### Question 4.1

> `pviret()` keeps only the `FL_GUEST` bits of the guest's `rflags` and forces `FL_IF` on. Name two bits outside `FL_GUEST` that a guest could set if `pviret()` copied `rflags` unmasked, and what each would let it do to the host. Why must `IF` be forced on, rather than copied?

**Answer:** Bits 12-13 set the /O privilege level. If the host set the guest's virtual IOPL, the guest kernel could gain control of host hardawre. Bit 21 sets access to the `CPUID`. if the host did not mask this, the guest could access sensitive CPU information. IF myust be forced on because the guets must be interruptible by the host. If it were copied, the guest's virtual interruptability would be applied to the host hardware.

### Question 4.2

> A program in the guest executes `int $0x82` with `rax` = 5 and `rdi` = the guest-physical address of a page table it built in its own memory. What does the hypervisor do, and what does the guest kernel print? Why is the error code 1042, and what would happen if `pvhcall()` served the hypercall instead?

**Answer:** `int $0x82` is a hypercall, and `rax==5` for `HC_LCR3`. The `if pv(user)` check in `pvhcall` calls `pvtrap` with a general protection fault and error code `T_HCALL * 8 + 2 == 0x412 == 1042`. If `pvhcall` served the hypercall as if by a guest supervisor, the guest user could gain control of all guest-physical memory.

### Question 4.3

> `pvtrap()` builds the frame on `pv.kstack` for a trap from the guest's user mode, but on the current stack for a trap from its kernel mode. Describe what would go wrong if it always used `pv.kstack`, with a timer interrupt that arrives while the guest kernel runs a system call.

**Answer:** The stack frame at `pv.kstack` would already be in use by the system call handler, and would be clobbered by the timer interupt, causing stack corruption. So, if the guest is in kernel mode, the frame is added to the current stack in the kernel instead of the (potentialy) in-use address.

### Question 4.4

> The hypervisor delivers interrupts only when it enters the guest. You type a key while the guest runs a program that loops in user mode without system calls. Which exit lets the guest see the key, and what is the longest it can take? Why is there no such delay for the disk interrupt that `runpv` raises in Part 5?

**Answer:** `pvhandle` returns 0 on device interrups - except timers, which fire every ~10ms. `notify()` in runpv injects interrupt 14 into the guest, so the interrupt occurs when the driver says - not when the guest triggers it.

## Part 5: A virtio disk

### Question 5.1

> Count the exits for one 512-byte block in HW2 (xv6's IDE driver, `idestart()` and `ideintr()`, against `runxv6`) and in HW3. Then use the stats line above: what fraction of all exits went to `runpv`, and what was most of the rest?

**Answer:** I'm not sure how to interpret the question. From reading the source, there are about 13 `inb` and `outb` instructions used by `idestart` and `ideintr`, which would all be VM exits for a virtual device. The virtio `ideintr` makes only 2 hypercalls. About 1% of the exits went to runpv, and most of the rest were either host interrupts or were guest interrupts that were delivered directly back to the guest without exiting to user space.

### Question 5.2

> `dorequest()` copies each descriptor out of guest memory once. Suppose a device ran on another CPU while the guest kept running, and it read `d[1].len` from guest memory once for the range check and once more for the copy. Describe how a malicious guest kernel would use that to make the device write outside the disk image. Why is our `runpv` safe from it even if it read twice?

**Answer:** Since the guest can write the shared memory, it could change the request size after the host validates it but before the write happens. This could be used to read and write unauthorized memory. Our implementation is safe because the guest is stopped during the vm exit.

### Question 5.3

> A bug in `dorequest()` (say, no range check) lets the guest write anywhere in `runpv`'s memory. What is the worst the guest can do to the host then, and which check in the kernel stops it there? Compare with a device model that runs inside the host kernel, as KVM's `vhost` drivers do: what would the same bug allow, and why do hypervisors accept that risk?

**Answer:** The host kernel checks the VM process is owned by the `runpv` process, and `dorequest` runs in the user-level `runpv` process, so a bug in `dorequest` would not compromize the host kernel. Guest memory accesses are checked against the host's `KERNBASE` to the same end. If the driver ran inside the host kernel, a big in the driver could gain superviser control of the host.

### Question 5.4

> `iderw()` writes the available ring entry, then increments `avail.idx`, with barriers. Our device runs only while the guest is stopped. Would the driver still work without the barriers, or with the two stores swapped? Describe a device for which it would not, and what it would do wrong.

**Answer:** Without the barriers, the compiler might move the memory write to _after_ notifying the guest. If the guest were still running on another CPU, this could cause it to read the wrong index after being notified, so we need the synchronize. Since this is not the case, I think it would be safe here. If the stores were swapped, it would probably still work fine.

### Question 5.5

> When `viowrite(VIRTIO_MMIO_QUEUE_NOTIFY, 0)` returns, our device has already finished the request. Could `iderw()` read the used ring right then, and skip the interrupt and its two exits? What would the driver then assume about the device, and which real devices would break it?

**Answer:** No, an asynchronous device might still be working. This might break for a network card or similar.
