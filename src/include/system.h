#ifndef __MAY_SYSTEM_H
#define __MAY_SYSTEM_H

#include <string.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <dev/console.h>

#define DIV_ROUND_UP(X, STEP) (((X) + (STEP) - 1) / (STEP))

#define __CONCAT(x, y) x ## y
#define __STRING(x) #x
#define UNUSED __attribute__((unused))

#define ENDL puts("\n")

#endif