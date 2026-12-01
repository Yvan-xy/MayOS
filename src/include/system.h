#ifndef __MAY_SYSTEM_H
#define __MAY_SYSTEM_H

#include <lib/scrn.h>
#include <string.h>
#include <stddef.h>
#include <stdbool.h>

#include <arch/segment.h>   // GDT selectors, EFLAGS
#include <arch/io.h>        // inportb/outportb, insw/outsw
#include <arch/regs.h>      // struct regs (trap frame)

#define DIV_ROUND_UP(X, STEP) (((X) + (STEP) - 1) / (STEP))

#define __CONCAT(x, y) x ## y
#define __STRING(x) #x
#define UNUSED __attribute__((unused))

#define ENDL puts("\n")

#endif