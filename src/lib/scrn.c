#include <lib/scrn.h>
#include <system.h>
#include <dev/serial.h>

/* These define our textpointer, our background and foreground
 *  colors (attributes), and x and y cursor coordinates */
unsigned short *textmemptr;
#define DEFAULT_ATTRIB 0x0F     // white on black
int attrib = DEFAULT_ATTRIB;
int csr_x = 0, csr_y = 0;

/* ANSI escape sequences, so user programs can set colours with printf:
 * ESC [ n;n... m (SGR) sets the attribute; any other ESC [ ... sequence is
 * swallowed. Supported: 0 reset, 1 bright, 30-37/90-97 foreground,
 * 39 default foreground, 40-47 background, 49 default background. */
#define ESC_MAX_PARAMS 4
static enum { ESC_NONE, ESC_START, ESC_PARAMS } esc_state = ESC_NONE;
static int esc_params[ESC_MAX_PARAMS];
static int esc_nparams;

// ANSI colour numbers are ordered differently from VGA's
static const uint8_t ansi_to_vga[8] = {
    BLACK, RED, GREEN, BROWN, BLUE, MAGENTA, CYAN, LIGHT_GREY
};

static void apply_sgr(void) {
    int i;
    for (i = 0; i < esc_nparams; i++) {
        int p = esc_params[i];
        if (p == 0) {
            attrib = DEFAULT_ATTRIB;
        } else if (p == 1) {
            attrib |= 0x08;
        } else if (p >= 30 && p <= 37) {
            attrib = (attrib & 0xF0) | ansi_to_vga[p - 30];
        } else if (p >= 90 && p <= 97) {
            attrib = (attrib & 0xF0) | (ansi_to_vga[p - 90] + 8);
        } else if (p == 39) {
            attrib = (attrib & 0xF0) | (DEFAULT_ATTRIB & 0x0F);
        } else if (p >= 40 && p <= 47) {
            attrib = (ansi_to_vga[p - 40] << 4) | (attrib & 0x0F);
        } else if (p == 49) {
            attrib = (DEFAULT_ATTRIB & 0xF0) | (attrib & 0x0F);
        }
    }
}

/* Feed c to the escape-sequence parser; true if it was part of one. */
static bool handle_escape(unsigned char c) {
    switch (esc_state) {
    case ESC_NONE:
        if (c == 0x1b) {
            esc_state = ESC_START;
            return true;
        }
        return false;
    case ESC_START:
        if (c == '[') {
            esc_state = ESC_PARAMS;
            esc_nparams = 1;
            esc_params[0] = 0;
            return true;
        }
        esc_state = ESC_NONE;   // not a CSI sequence: drop the ESC, print c
        return false;
    case ESC_PARAMS:
        if (c >= '0' && c <= '9') {
            esc_params[esc_nparams - 1] = esc_params[esc_nparams - 1] * 10 + (c - '0');
        } else if (c == ';') {
            if (esc_nparams < ESC_MAX_PARAMS) {
                esc_params[esc_nparams++] = 0;
            }
        } else if (c >= 0x40 && c <= 0x7e) {    // final byte
            if (c == 'm') {
                apply_sgr();
            }
            esc_state = ESC_NONE;
        } else {
            // not a CSI sequence after all (e.g. a newline after a stray
            // "ESC ["): drop it and print c, so one program's broken output
            // can't swallow what others print next
            esc_state = ESC_NONE;
            return false;
        }
        return true;
    }
    return false;
}

/* Scrolls the screen */
void scroll(void) {
    unsigned blank, temp;

    /* A blank is defined as a space... we need to give it
     *  backcolor too */
    blank = 0x20 | (attrib << 8);

    /* Row 25 is the end, this means we need to scroll up */
    if (csr_y >= 25) {
        /* Move the current text chunk that makes up the screen
         *  back in the buffer by a line */
        temp = csr_y - 25 + 1;
        memcpy(textmemptr, textmemptr + temp * 80, (25 - temp) * 80 * 2);

        /* Finally, we set the chunk of memory that occupies
         *  the last line of text to our 'blank' character
         */
        memsetw(textmemptr + (25 - temp) * 80, blank, 80);
        csr_y = 25 - 1;
    }
}

/* Updates the hardware cursor: the little blinking line
 *  on the screen under the last character pressed! */
void move_csr(void) {
    unsigned temp;

    /* The equation for finding the index in a linear
     *  chunk of memory can be represented by:
     *  Index = [(y * width) + x] */
    temp = csr_y * 80 + csr_x;

    /* This sends a command to indicies 14 and 15 in the
     *  CRT Control Register of the VGA controller. These
     *  are the high and low bytes of the index that show
     *  where the hardware cursor is to be 'blinking'. To
     *  learn more, you should look up some VGA specific
     *  programming documents. A great start to graphics:
     *  http://www.brackeen.com/home/vga */
    outportb(0x3D4, 14);
    outportb(0x3D5, temp >> 8);
    outportb(0x3D4, 15);
    outportb(0x3D5, temp);
}

/* Clears the screen */
void cls() {
    unsigned blank;
    int i;

    /* Again, we need the 'short' that will be used to
     *  represent a space with color */
    blank = 0x20 | (attrib << 8);

    /* Sets the entire screen to spaces in our current
     *  color */
    for (i = 0; i < 25; i++)
        memsetw(textmemptr + i * 80, blank, 80);

    /* Update out virtual cursor, and then move the
     *  hardware cursor */
    csr_x = 0;
    csr_y = 0;
    move_csr();
}

/* Puts a single character on the screen */
void putch(unsigned char c) {
    unsigned short *where;
    unsigned att = attrib << 8;

    serial_putc(c);
    if (handle_escape(c)) {
        return;
    }
    att = attrib << 8;      // an escape sequence may have changed it

    /* Handle a backspace, by moving the cursor back one space */
    if (c == 0x08) {
        if (csr_x == 0 && csr_y == 0) {    // nothing before the first cell
            return;
        }
        if (csr_x != 0) {
            csr_x--;
        } else {
            csr_x = 80 - 1;
            csr_y--;
        }
        c = ' ';
        where = textmemptr + (csr_y * 80 + csr_x);
        *where = c | att; /* Character AND attributes: color */
    }
    /* Handles a tab by incrementing the cursor's x, but only
     *  to a point that will make it divisible by 8 */
    else if (c == 0x09) {
        csr_x = (csr_x + 8) & ~(8 - 1);
    }
    /* Handles a 'Carriage Return', which simply brings the
     *  cursor back to the margin */
    else if (c == '\r') {
        csr_x = 0;
    }
    /* We handle our newlines the way DOS and the BIOS do: we
     *  treat it as if a 'CR' was also there, so we bring the
     *  cursor to the margin and we increment the 'y' value */
    else if (c == '\n') {
        csr_x = 0;
        csr_y++;
    }
    /* Any character greater than and including a space, is a
     *  printable character. The equation for finding the index
     *  in a linear chunk of memory can be represented by:
     *  Index = [(y * width) + x] */
    else if (c >= ' ') {
        where = textmemptr + (csr_y * 80 + csr_x);
        *where = c | att; /* Character AND attributes: color */
        csr_x++;
    }

    /* If the cursor has reached the edge of the screen's width, we
     *  insert a new line in there */
    if (csr_x >= 80) {
        csr_x = 0;
        csr_y++;
    }

    /* Scroll the screen if needed, and finally move the cursor */
    scroll();
    move_csr();
}

/* Uses the above routine to output a string... */
void puts(const char *text) {
    while (*text) {
        putch(*text++);
    }
}

/* Print Int in hex, as 0x followed by 8 digits */
void put_int(uint32_t num) {
    char buf[11];
    int i;
    buf[0] = '0';
    buf[1] = 'x';
    for (i = 0; i < 8; i++) {
        buf[2 + i] = "0123456789ABCDEF"[(num >> (28 - 4 * i)) & 0xf];
    }
    buf[10] = 0;
    puts(buf);
}

/* Sets the forecolor and backcolor that we will use */
void settextcolor(unsigned char forecolor, unsigned char backcolor) {
    /* Top 4 bytes are the background, bottom 4 bytes
     *  are the foreground color */
    attrib = (backcolor << 4) | (forecolor & 0x0F);
}

/* Sets our text-mode VGA pointer, then clears the screen for us */
void init_video(void) {
    textmemptr = (unsigned short *)0xC00B8000;
    cls();
}