/* virtio block devices on the virtio-mmio transport, version 2 ("modern":
 * QEMU needs -global virtio-mmio.force-legacy=false).
 *
 * One request at a time, each three descriptors: the request header, the
 * data and the status byte. The data goes through a bounce page, so the
 * caller's buffer can be anywhere in the kernel. */
#include <system.h>
#include <lib/sync.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <dev/block.h>
#include <dev/virtio.h>
#include <kernel/memory.h>
#include <kernel/interrupt.h>

#define MMIO_MAGIC                  0x000
#define MMIO_VERSION                0x004
#define MMIO_DEVICE_ID              0x008
#define MMIO_DEVICE_FEATURES        0x010
#define MMIO_DEVICE_FEATURES_SEL    0x014
#define MMIO_DRIVER_FEATURES        0x020
#define MMIO_DRIVER_FEATURES_SEL    0x024
#define MMIO_QUEUE_SEL              0x030
#define MMIO_QUEUE_NUM_MAX          0x034
#define MMIO_QUEUE_NUM              0x038
#define MMIO_QUEUE_READY            0x044
#define MMIO_QUEUE_NOTIFY           0x050
#define MMIO_INTERRUPT_STATUS       0x060
#define MMIO_INTERRUPT_ACK          0x064
#define MMIO_STATUS                 0x070
#define MMIO_QUEUE_DESC_LOW         0x080
#define MMIO_QUEUE_DESC_HIGH        0x084
#define MMIO_QUEUE_DRIVER_LOW       0x090
#define MMIO_QUEUE_DRIVER_HIGH      0x094
#define MMIO_QUEUE_DEVICE_LOW       0x0a0
#define MMIO_QUEUE_DEVICE_HIGH      0x0a4
#define MMIO_CONFIG                 0x100   // virtio-blk: u64 capacity in sectors

#define MAGIC_VALUE         0x74726976      // "virt"
#define DEVICE_BLOCK        2

#define STATUS_ACKNOWLEDGE  1
#define STATUS_DRIVER       2
#define STATUS_DRIVER_OK    4
#define STATUS_FEATURES_OK  8

#define DESC_F_NEXT         1
#define DESC_F_WRITE        2       // the device writes this buffer

#define BLK_T_IN            0       // read
#define BLK_T_OUT           1       // write

#define QUEUE_SIZE          4       // a power of two; a request takes 3
#define BOUNCE_SECTORS      (PG_SIZE / SECTOR_SIZE)
#define MAX_DEVICES         8

struct virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};

struct virtq_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[QUEUE_SIZE];
};

struct virtq_used {
    uint16_t flags;
    uint16_t idx;
    struct {
        uint32_t id;
        uint32_t len;
    } ring[QUEUE_SIZE];
};

struct blk_req_header {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
};

/* The queue page: the rings, the request header and the status byte. */
#define DESC_OFFSET     0
#define AVAIL_OFFSET    64
#define USED_OFFSET     128
#define HEADER_OFFSET   256
#define STATUS_OFFSET   512

struct virtio_blk {
    struct block_device blk;    // first: read/write cast back to this
    volatile uint32_t* regs;
    uint32_t irq;
    uint64_t capacity;          // sectors
    uint8_t* queue;             // the queue page
    uint8_t* bounce;            // the data page
    volatile struct virtq_desc* desc;
    volatile struct virtq_avail* avail;
    volatile struct virtq_used* used;
    uint16_t used_seen;         // used->idx after our last request
    lock lock;                  // one request at a time
    volatile bool expecting;    // a request is out: its interrupt ups `done`
    semaphore done;             // binary: one up per request
};

static struct virtio_blk* devices[MAX_DEVICES];
static int device_count;

static inline uint32_t reg_read(struct virtio_blk* d, uint32_t off) {
    return d->regs[off / 4];
}

static inline void reg_write(struct virtio_blk* d, uint32_t off, uint32_t val) {
    d->regs[off / 4] = val;
}

static void reg_write64(struct virtio_blk* d, uint32_t off_low, uint64_t val) {
    reg_write(d, off_low, (uint32_t)val);
    reg_write(d, off_low + 4, (uint32_t)(val >> 32));
}

/* Transfer cnt sectors at lba between the disk and the bounce page. */
static void blk_request(struct virtio_blk* d, uint32_t type, uint32_t lba, uint32_t cnt) {
    ASSERT(cnt > 0 && cnt <= BOUNCE_SECTORS && (uint64_t)lba + cnt <= d->capacity);
    struct blk_req_header* header = (void*)(d->queue + HEADER_OFFSET);
    volatile uint8_t* status = d->queue + STATUS_OFFSET;
    header->type = type;
    header->reserved = 0;
    header->sector = lba;
    *status = 0xff;

    d->desc[0].addr = virt_to_phys(header);
    d->desc[0].len = sizeof(*header);
    d->desc[0].flags = DESC_F_NEXT;
    d->desc[0].next = 1;
    d->desc[1].addr = virt_to_phys(d->bounce);
    d->desc[1].len = cnt * SECTOR_SIZE;
    d->desc[1].flags = DESC_F_NEXT | (type == BLK_T_IN ? DESC_F_WRITE : 0);
    d->desc[1].next = 2;
    d->desc[2].addr = virt_to_phys((void*)status);
    d->desc[2].len = 1;
    d->desc[2].flags = DESC_F_WRITE;
    d->desc[2].next = 0;

    d->avail->ring[d->avail->idx % QUEUE_SIZE] = 0;     // the chain starts at desc 0
    arch_dma_barrier();         // the descriptors before the index
    d->avail->idx++;
    arch_dma_barrier();         // the index before the notification
    d->expecting = true;
    reg_write(d, MMIO_QUEUE_NOTIFY, 0);

    /* The device interrupts once the request is in the used ring, maybe
     * before we get here: then the semaphore is already up. */
    sema_down(&d->done);
    arch_dma_barrier();         // the index and data after the interrupt
    if (d->used->idx != (uint16_t)(d->used_seen + 1)) {
        PANIC("virtio-blk: interrupt without a finished request");
    }
    d->used_seen++;
    if (*status != 0) {
        printk("%s: request at sector %d failed (status %d)\n", d->blk.name, lba, *status);
        PANIC("virtio-blk: I/O error");
    }
}

static void blk_read(struct block_device* dev, uint32_t lba, void* buf, uint32_t cnt) {
    struct virtio_blk* d = (struct virtio_blk*)dev;
    lock_acquire(&d->lock);
    while (cnt > 0) {
        uint32_t n = cnt < BOUNCE_SECTORS ? cnt : BOUNCE_SECTORS;
        blk_request(d, BLK_T_IN, lba, n);
        memcpy(buf, d->bounce, n * SECTOR_SIZE);
        buf = (uint8_t*)buf + n * SECTOR_SIZE;
        lba += n;
        cnt -= n;
    }
    lock_release(&d->lock);
}

static void blk_write(struct block_device* dev, uint32_t lba, const void* buf, uint32_t cnt) {
    struct virtio_blk* d = (struct virtio_blk*)dev;
    lock_acquire(&d->lock);
    while (cnt > 0) {
        uint32_t n = cnt < BOUNCE_SECTORS ? cnt : BOUNCE_SECTORS;
        memcpy(d->bounce, buf, n * SECTOR_SIZE);
        blk_request(d, BLK_T_OUT, lba, n);
        buf = (const uint8_t*)buf + n * SECTOR_SIZE;
        lba += n;
        cnt -= n;
    }
    lock_release(&d->lock);
}

static void virtio_irq(uint32_t irq) {
    int i;
    for (i = 0; i < device_count; i++) {
        struct virtio_blk* d = devices[i];
        if (d->irq != irq) {
            continue;
        }
        uint32_t st = reg_read(d, MMIO_INTERRUPT_STATUS);
        reg_write(d, MMIO_INTERRUPT_ACK, st);
        if ((st & 1) && d->expecting) {     // the used ring changed
            d->expecting = false;
            sema_up(&d->done);
        }
    }
}

/* Feature negotiation and queue setup (virtio 1.x, section 3.1.1). */
static bool device_init(struct virtio_blk* d) {
    uint8_t status = 0;
    reg_write(d, MMIO_STATUS, 0);   // reset
    reg_write(d, MMIO_STATUS, status |= STATUS_ACKNOWLEDGE);
    reg_write(d, MMIO_STATUS, status |= STATUS_DRIVER);

    reg_write(d, MMIO_DEVICE_FEATURES_SEL, 1);
    if (!(reg_read(d, MMIO_DEVICE_FEATURES) & 1)) {     // VIRTIO_F_VERSION_1 (bit 32)
        return false;
    }
    reg_write(d, MMIO_DRIVER_FEATURES_SEL, 0);
    reg_write(d, MMIO_DRIVER_FEATURES, 0);
    reg_write(d, MMIO_DRIVER_FEATURES_SEL, 1);
    reg_write(d, MMIO_DRIVER_FEATURES, 1);
    reg_write(d, MMIO_STATUS, status |= STATUS_FEATURES_OK);
    if (!(reg_read(d, MMIO_STATUS) & STATUS_FEATURES_OK)) {
        return false;
    }

    reg_write(d, MMIO_QUEUE_SEL, 0);
    if (reg_read(d, MMIO_QUEUE_NUM_MAX) < QUEUE_SIZE) {
        return false;
    }
    reg_write(d, MMIO_QUEUE_NUM, QUEUE_SIZE);
    reg_write64(d, MMIO_QUEUE_DESC_LOW, virt_to_phys((void*)d->desc));
    reg_write64(d, MMIO_QUEUE_DRIVER_LOW, virt_to_phys((void*)d->avail));
    reg_write64(d, MMIO_QUEUE_DEVICE_LOW, virt_to_phys((void*)d->used));
    reg_write(d, MMIO_QUEUE_READY, 1);

    reg_write(d, MMIO_STATUS, status |= STATUS_DRIVER_OK);
    d->capacity = reg_read(d, MMIO_CONFIG) | (uint64_t)reg_read(d, MMIO_CONFIG + 4) << 32;
    return true;
}

void virtio_mmio_probe(volatile void* regs, uint32_t irq) {
    volatile uint32_t* r = regs;
    if (r[MMIO_MAGIC / 4] != MAGIC_VALUE || r[MMIO_DEVICE_ID / 4] != DEVICE_BLOCK) {
        return;     // nothing there, or not a disk
    }
    if (r[MMIO_VERSION / 4] != 2 || device_count == MAX_DEVICES) {
        printk("virtio-mmio: ignoring a disk (transport version %d)\n", r[MMIO_VERSION / 4]);
        return;
    }

    struct virtio_blk* d = kmalloc(sizeof(*d));
    uint8_t* pages = get_kernel_pages(2);
    if (d == NULL || pages == NULL) {
        PANIC("virtio_mmio_probe: out of memory");
    }
    d->regs = r;
    d->irq = irq;
    d->queue = pages;
    d->bounce = pages + PG_SIZE;
    d->desc = (void*)(d->queue + DESC_OFFSET);
    d->avail = (void*)(d->queue + AVAIL_OFFSET);
    d->used = (void*)(d->queue + USED_OFFSET);
    d->used_seen = 0;
    lock_init(&d->lock);
    sema_init(&d->done, 0);
    if (!device_init(d)) {
        printk("virtio-mmio: a disk without virtio 1.0 support, ignored\n");
        reg_write(d, MMIO_STATUS, 0);
        kfree(d);
        free_kernel_pages(pages, 2);
        return;
    }

    snprintf(d->blk.name, sizeof(d->blk.name), "vd%c", 'a' + device_count);
    d->blk.boot_disk = false;
    d->blk.read = blk_read;
    d->blk.write = blk_write;
    devices[device_count++] = d;
    irq_register(irq, virtio_irq);
    printk("   disk %s: %d MB (virtio-mmio)\n", d->blk.name, (uint32_t)(d->capacity / 2048));
    block_register(&d->blk);
}
