# Force the writable data segment to start after the sixteen-page text window.
#
# Large programs link this object instead of user_layout.S. mkfs.py packs
# .text/.rodata at 0x00400000 (64 KiB) and .data/.bss at 0x00410000 (16 KiB).
# This object is linked before the program, so aligning .data to 64 KiB places
# the first data byte at the extended-layout boundary. The section is empty.
.section .data
.balign 65536
