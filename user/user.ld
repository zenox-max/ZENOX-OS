/* ZenoxOS user program: static ELF64 inside the user window.
 * Segments are page-aligned so each PT_LOAD owns whole pages; the ZenoxOS
 * loader rejects segments that share a page with different permissions. */
ENTRY(_start)

SECTIONS
{
    . = 0x0000400000001000;

    .text : {
        *(.text._start)
        *(.text*)
        *(.ltext*)
    }

    . = ALIGN(0x1000);
    .rodata : {
        *(.rodata*)
        *(.lrodata*)
    }

    . = ALIGN(0x1000);
    .data : {
        *(.data*)
        *(.ldata*)
    }

    . = ALIGN(0x1000);
    .bss : {
        *(.bss*)
        *(.lbss*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
