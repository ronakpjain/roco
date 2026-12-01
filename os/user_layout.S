# Force the writable data segment to start after the eight-page text window.
#
# mkfs.py packs .text/.rodata at 0x00400000 (32 KiB) and .data/.bss at
# 0x00408000 (8 KiB). This object is linked before the program, so aligning
# .data to 32 KiB places the first data byte at the boundary and leaves the
# text pages for code. The section itself is empty.
.section .data
.balign 32768
