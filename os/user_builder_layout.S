# Align initialized data and BSS to the compiler image's 512 KiB text window.
# The packed executable carries only the initialized bytes, without this gap.
.section .data
.balign 524288
