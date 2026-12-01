#ifndef MAY_ARCH_IO_H
#define MAY_ARCH_IO_H

/* x86 port I/O. The "memory" clobbers keep the compiler from moving memory
 * accesses across a port access: a driver often stores state (e.g. "expect
 * an interrupt") right before the out that triggers the device. */

#include <stdint.h>

static inline unsigned char inportb(unsigned short port) {
    unsigned char rv;
    __asm__ __volatile__ ("inb %1, %0" : "=a" (rv) : "dN" (port) : "memory");
    return rv;
}

static inline void outportb(unsigned short port, unsigned char data) {
    __asm__ __volatile__ ("outb %1, %0" : : "dN" (port), "a" (data) : "memory");
}

static inline void insw(uint16_t port, void* addr, uint32_t word_cnt) {
    //insw asm write 16bit from port to es:edi mem
    asm volatile ("cld; rep insw"
                  : "+D" (addr), "+c" (word_cnt)
                  : "d" (port) : "memory"
                 );

}

// write to port
// write word_cnt word from addr to port
static inline void outsw(uint16_t port,const void *addr,uint32_t word_cnt) {
    /*
        + means both input and output
        outsw asm write ds:esi 16bit to port
        */
    asm volatile ("cld; rep outsw"
                  : "+S" (addr), "+c" (word_cnt)
                  : "d" (port) : "memory"
                 );

}

#endif
