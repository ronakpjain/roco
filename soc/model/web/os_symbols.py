"""Read linked kernel addresses for the bundled console, not the stub image."""
import json
import re
from pathlib import Path
from subprocess import check_output

os = Path("../../os")
elf = os / "build/roco_os-console.elf"
table = check_output(["riscv64-elf-objdump", "-ht", elf], text=True)
bss = int(re.search(r"\s\.bss\s+\w+\s+(\w+)\s", table)[1], 16)
metadata = {}
for name in ("page_tables", "job_state", "proc_brk"):
    # roco_ld writes section-relative symbol values in the console ELF.
    offset = int(re.search(rf"^(\w+)\s+\w\s+\.bss\s+\w+\s+{name}$", table, re.M)[1], 16)
    metadata[name] = bss + offset
for header, names in [
    ("user/syscall.h", ("JOB_ACTIVE", "JOB_DONE", "JOB_FAULT", "USER_BASE")),
    ("kernel_fs.h", ("FS_RAM_BASE",)),
    ("kernel.c", ("MAX_PROCS",)),
]:
    text = (os / header).read_text()
    for name in names:
        metadata[name] = int(re.search(rf"^#define {name}\s+(0x[\da-fA-F]+|\d+)", text, re.M)[1], 0)
Path("build/web/os.json").write_text(json.dumps(metadata))
