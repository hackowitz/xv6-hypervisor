// Namespaces, shared by the kernel and user programs.

// Flags of unshare().
#define CLONE_NEWUTS  0x1     // a new UTS namespace: the hostname
#define CLONE_NEWPID  0x2     // a new PID namespace for the children

#define HOSTNAMESZ    16      // bytes in a hostname, with the final 0
