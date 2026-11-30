SECTIONS
{
    . = 0;
    .text : {
        KEEP(*(.text.sf))
        . = ALIGN(16);
        __thread_entry = .;
        KEEP(*(.text.thread))
        *(.text .text.*)
    }
    /DISCARD/ : { *(.data*) *(.bss*) *(.comment) *(.note*) *(.eh_frame*) *(.debug*) *(.llvm*) }
}
