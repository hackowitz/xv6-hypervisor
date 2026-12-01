#include "types.h"
#include "fs.h"
#include "file.h"
#include "proc.h"


struct pid_namespace {
  struct proc *parent;
};

struct mnt_namespace {
  struct inode *root;
};

struct nsproxy {
  uint refcount;
  struct pid_namespace *pid_ns;
  struct mnt_namespace *mnt_ns;
};

// this should  have a lock, like the `ptable`
#define NSCOUNT 64
struct nsproxy namespaces[NSCOUNT];

// find an available namespace
struct nsproxy *nextns(){
  for (int i=0; i < NSCOUNT; ++i)
    if (namespaces[i].refcount == 0)
      return &namespaces[i];
  panic("namespaces full");

}

// initialize the first namespace (called by userinit)
struct nsproxy *nsinit(){
  struct nsproxy *ns = nextns();
  ns->refcount = 1;
  ns->pid_ns->parent = (struct proc*)0;
  ns->mnt_ns->root = iget(ROOTDEV, ROOTINO);
  return ns;
}
