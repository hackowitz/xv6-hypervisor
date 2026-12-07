// HW3: the paravirtualized guest's disk driver, in place of ide.c.
//
// The guest kernel (xv6 built with -DPARAVIRT) has no IDE controller.
// Its disk is a virtio block device (virtio.h), which runpv emulates,
// and the Makefile builds the guest with this file instead of ide.c.
// The functions keep ide.c's names, so the buffer cache and trap() do
// not change.
//
// A request is a chain of three descriptors in a queue in our memory:
// a header (read or write, and where), the buffer, and a status byte
// for the device to fill. We offer the chain in the available ring and
// write the queue's notify register: one exit, however much the request
// moves. The device returns the chain in the used ring and interrupts
// us (IRQ_IDE). Its registers would be memory-mapped on hardware; we
// reach them with hypercalls.
//
// After xv6-riscv's virtio_disk.c.

#include "types.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "mmu.h"
#include "proc.h"
#include "x86.h"
#include "traps.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"
#include "pvapi.h"
#include "virtio.h"

#define NUM VIRTQ_MAX   // descriptors in our queue

static struct {
  // The queue, which the device finds by the guest-physical addresses
  // we give it, and reads and writes there. The spec's alignments.
  struct virtq_desc desc[NUM] __attribute__((aligned(16)));
  struct virtq_avail avail __attribute__((aligned(2)));
  struct virtq_used used __attribute__((aligned(4)));
  char free[NUM];      // is the descriptor free?
  ushort usedidx;      // the next used entry we will look at
  // For each request in flight, by its first descriptor: its buffer,
  // and the header and status byte its chain points to.
  struct {
    struct buf *b;
    struct virtio_blk_req req;
    uchar status;
  } info[NUM];
  struct spinlock lock;
} disk;

static uint
vioread(int off)
{
  return hypercall(HC_VIOREAD, off, 0, 0);
}

static void
viowrite(int off, uint val)
{
  hypercall(HC_VIOWRITE, off, val, 0);
}

void
ideinit(void)
{
  uint status;
  uint64 cap;
  int i;

  initlock(&disk.lock, "virtio");
  if(vioread(VIRTIO_MMIO_MAGIC_VALUE) != VIRTIO_MAGIC ||
     vioread(VIRTIO_MMIO_VERSION) != 2 ||
     vioread(VIRTIO_MMIO_DEVICE_ID) != VIRTIO_ID_BLOCK)
    panic("ideinit: no virtio disk");

  // The steps of the spec's "Device Initialization": reset the device,
  // tell it we see it and can drive it, agree on features, set up the
  // queue, and tell it to go.
  status = 0;
  viowrite(VIRTIO_MMIO_STATUS, status);
  status |= VIRTIO_STATUS_ACKNOWLEDGE;
  viowrite(VIRTIO_MMIO_STATUS, status);
  status |= VIRTIO_STATUS_DRIVER;
  viowrite(VIRTIO_MMIO_STATUS, status);

  // We need nothing beyond VIRTIO_F_VERSION_1, and accept nothing else.
  viowrite(VIRTIO_MMIO_DEVICE_FEATURES_SEL, 1);
  if(!(vioread(VIRTIO_MMIO_DEVICE_FEATURES) & (1 << (VIRTIO_F_VERSION_1-32))))
    panic("ideinit: not a virtio 1.x device");
  viowrite(VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0);
  viowrite(VIRTIO_MMIO_DRIVER_FEATURES, 0);
  viowrite(VIRTIO_MMIO_DRIVER_FEATURES_SEL, 1);
  viowrite(VIRTIO_MMIO_DRIVER_FEATURES, 1 << (VIRTIO_F_VERSION_1-32));
  status |= VIRTIO_STATUS_FEATURES_OK;
  viowrite(VIRTIO_MMIO_STATUS, status);
  // The device clears FEATURES_OK if it does not accept them.
  if(!(vioread(VIRTIO_MMIO_STATUS) & VIRTIO_STATUS_FEATURES_OK))
    panic("ideinit: features not accepted");

  // Queue 0, the only one a block device needs.
  viowrite(VIRTIO_MMIO_QUEUE_SEL, 0);
  if(vioread(VIRTIO_MMIO_QUEUE_READY))
    panic("ideinit: queue in use");
  if(vioread(VIRTIO_MMIO_QUEUE_NUM_MAX) < NUM)
    panic("ideinit: queue too short");
  viowrite(VIRTIO_MMIO_QUEUE_NUM, NUM);
  viowrite(VIRTIO_MMIO_QUEUE_DESC_LOW, (uint)V2P(disk.desc));
  viowrite(VIRTIO_MMIO_QUEUE_DESC_HIGH, V2P(disk.desc) >> 32);
  viowrite(VIRTIO_MMIO_QUEUE_DRIVER_LOW, (uint)V2P(&disk.avail));
  viowrite(VIRTIO_MMIO_QUEUE_DRIVER_HIGH, V2P(&disk.avail) >> 32);
  viowrite(VIRTIO_MMIO_QUEUE_DEVICE_LOW, (uint)V2P(&disk.used));
  viowrite(VIRTIO_MMIO_QUEUE_DEVICE_HIGH, V2P(&disk.used) >> 32);
  viowrite(VIRTIO_MMIO_QUEUE_READY, 1);
  for(i = 0; i < NUM; i++)
    disk.free[i] = 1;

  status |= VIRTIO_STATUS_DRIVER_OK;
  viowrite(VIRTIO_MMIO_STATUS, status);

  // A block device's configuration starts with its capacity in sectors.
  cap = vioread(VIRTIO_MMIO_CONFIG) |
        (uint64)vioread(VIRTIO_MMIO_CONFIG + 4) << 32;
  if(cap < (uint64)FSSIZE * (BSIZE / 512))
    panic("ideinit: disk too small");
}

// Take three free descriptors for a request. Returns 0, or -1 if
// fewer than three are free.
static int
alloc3(int *idx)
{
  int i, n;

  n = 0;
  for(i = 0; i < NUM && n < 3; i++)
    if(disk.free[i])
      idx[n++] = i;
  if(n < 3)
    return -1;
  for(i = 0; i < 3; i++)
    disk.free[idx[i]] = 0;
  return 0;
}

static void
free3(int *idx)
{
  int i;

  for(i = 0; i < 3; i++)
    disk.free[idx[i]] = 1;
  wakeup(&disk.free[0]);
}

static void
setdesc(int i, uint64 addr, uint len, int flags, int next)
{
  disk.desc[i].addr = addr;
  disk.desc[i].len = len;
  disk.desc[i].flags = flags;
  disk.desc[i].next = next;
}

// Sync buf with disk.
// If B_DIRTY is set, write buf to disk, clear B_DIRTY, set B_VALID.
// Else if B_VALID is not set, read buf from disk, set B_VALID.
void
iderw(struct buf *b)
{
  int idx[3], write;
  struct virtio_blk_req *req;
  // 1. Check the request as ide.c does: panic if b->lock is not held (holdingsleep()), if there is
  // nothing to do (B_VALID set and B_DIRTY clear), or if b->dev is not ROOTDEV (the guest has one
  // disk).
  if (!holdingsleep(&b->lock))
    panic("virtio iderw: buf not locked");
  if ((b->flags & (B_VALID | B_DIRTY)) == B_VALID)
    panic("virtio iderw: nothing to do");
  if (b->dev != ROOTDEV)
    panic("virtio iderw: ide ROOTDEV not present");

  // 2. Take three descriptors. Acquire disk.lock. alloc3(idx) takes three free descriptors and
  // returns 0, or returns -1 if fewer than three are free: then sleep on &disk.free[0] (free3()
  // wakes that channel) and try again.
  acquire(&disk.lock);
  while (alloc3(idx) < 0)
    sleep(&disk.free[0], &disk.lock);

  // 3. Fill in the header in disk.info[idx[0]].req: the type (VIRTIO_BLK_T_OUT if the buffer is
  // dirty, VIRTIO_BLK_T_IN otherwise), reserved 0, and the sector, b->blockno * (BSIZE / 512).
  // Remember the buffer in disk.info[idx[0]].b, and set the status byte, disk.info[idx[0]].status,
  // to 0xff: the device writes 0 on success, so a request it never finished is not mistaken for one
  // that succeeded.
  write = (b->flags & B_DIRTY) != 0;
  req = &disk.info[idx[0]].req;
  req->type = write ? VIRTIO_BLK_T_OUT : VIRTIO_BLK_T_IN;
  req->reserved = 0;
  req->sector = (uint64)b->blockno * (BSIZE / 512);
  disk.info[idx[0]].b = b;
  disk.info[idx[0]].status = 0xff;

  // 4. Chain the three descriptors with setdesc(i, addr, len, flags, next), all addresses
  // guest-physical (V2P()):
  // - idx[0]: the header, sizeof(struct virtio_blk_req) bytes, the device reads it, NEXT is idx[1];
  setdesc(idx[0], V2P(req), sizeof(*req), VIRTQ_DESC_F_NEXT, idx[1]);
  // - idx[1]: b->data, BSIZE bytes, NEXT is idx[2]; for a read, also VIRTQ_DESC_F_WRITE: the device
  // writes the buffer;
  setdesc(
      idx[1], V2P(b->data), BSIZE, VIRTQ_DESC_F_NEXT | (write ? 0 : VIRTQ_DESC_F_WRITE), idx[2]
  );
  // - idx[2]: the status byte, 1 byte, VIRTQ_DESC_F_WRITE, no NEXT.
  setdesc(idx[2], V2P(&disk.info[idx[0]].status), 1, VIRTQ_DESC_F_WRITE, 0);

  // 5. Offer the chain: put idx[0] in the next slot of the available ring,
  // disk.avail.ring[disk.avail.idx % NUM], then increment disk.avail.idx, with __sync_synchronize()
  // before and after the increment. Then notify the device: viowrite(VIRTIO_MMIO_QUEUE_NOTIFY, 0)
  // (queue 0).
  disk.avail.ring[disk.avail.idx % NUM] = idx[0];
  __sync_synchronize();
  disk.avail.idx++;
  __sync_synchronize();
  viowrite(VIRTIO_MMIO_QUEUE_NOTIFY, 0);

  // 6. Wait: sleep on b (with disk.lock) until B_VALID is set and B_DIRTY is clear. ideintr() sets
  // the flags and wakes you.
  while ((b->flags & (B_VALID | B_DIRTY)) != B_VALID)
    sleep(b, &disk.lock);

  // 7. Clean up: clear disk.info[idx[0]].b, give the descriptors back with free3(idx), and release
  // disk.lock.
  disk.info[idx[0]].b = 0;
  free3(idx);
  release(&disk.lock);
}

// Interrupt handler: finish the requests the device has returned.
void
ideintr(void)
{
  struct buf *b;
  int id;

  // 1. Acquire disk.lock.
  acquire(&disk.lock);
  // 2. Acknowledge the interrupt: read VIRTIO_MMIO_INTERRUPT_STATUS and write the value you read to
  // VIRTIO_MMIO_INTERRUPT_ACK. The device then raises the interrupt again for requests it finishes
  // later.
  viowrite(VIRTIO_MMIO_INTERRUPT_ACK, vioread(VIRTIO_MMIO_INTERRUPT_STATUS));
  // 3. Take every new used entry: while disk.usedidx is not disk.used.idx, read the entry at
  // disk.used.ring[disk.usedidx % NUM] (with __sync_synchronize() before, since the device wrote
  // the entry before its index). Its id is the head of a chain you made in iderw(): disk.info[id]
  // has the buffer and the status byte.
  while (disk.usedidx != disk.used.idx) {
    __sync_synchronize();
    id = disk.used.ring[disk.usedidx % NUM].id;
    if (id >= NUM || disk.info[id].b == 0)
      panic("virtio ideintr: invalid request id");
    // - Panic if the status is not VIRTIO_BLK_S_OK.
    if (disk.info[id].status != VIRTIO_BLK_S_OK)
      panic("virtio ideintr: status is not VIRTIO_BLK_S_OK");
    // - Set B_VALID and clear B_DIRTY in the buffer, and wakeup() it.
    b = disk.info[id].b;
    b->flags |= B_VALID;
    b->flags &= ~B_DIRTY;
    wakeup(b);
    // - Increment disk.usedidx.
    disk.usedidx++;
  }
  // 4. Release disk.lock.
  release(&disk.lock);
}
