 .section .rodata
 .balign 4
 .global rp_jp_font
 .global rp_jp_font_end
rp_jp_font:
 .incbin "jp-font.bin"
rp_jp_font_end:
 .section .note.GNU-stack,"",%progbits
