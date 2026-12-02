/* Programs start here. The kernel passes argc in x0 and argv in x1, which
 * is where main wants them; the stack starts just below argv. */
    .text
    .global __start
__start:
    mov     x29, #0
    mov     x30, #0
    bl      main
    bl      exit        // with main's return value, still in x0
1:  b       1b
