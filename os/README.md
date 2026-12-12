# roco_os

A small freestanding RV32 operating system for the dual-hart SoC in `../soc`.
Machine-mode startup prepares memory and releases hart 1. Each hart enters
the same supervisor kernel, installs an Sv32 page table for its current
process, and runs a separately linked user program. User `ecall` traps go
directly to S mode and return to user mode with `sret`.

## Source map

| Path | Responsibility |
| --- | --- |
| `boot.S` | M-mode entry, BSS clear, hart 1 mailbox, timer forwarding |
| `supervisor.S` | S-mode trap frame, context restore, paging, spinlocks |
| `kernel.c` | Process slots, scheduling, Sv32 mappings, syscalls, crash reports |
| `fs.c` | RAM filesystem arena, inodes, path lookup, and block allocation |
| `kernel_install.c`, `kernel_install.h`, `install_trampoline.S` | ROCO packet validation and warm boot from SDRAM |
| `kernel_flash.c`, `kernel_flash.h` | Erase, program, and verify the W25Q128 OS slot |
| `kernel_fs.h` | Kernel-facing filesystem API and error codes |
| `user/syscall.h`, `user/syscall.S` | User syscall numbers, wrappers, and memory layout |
| `user/lib.c`, `user/lib.h` | Freestanding string, printing, line, and heap runtime |
| `user/start.S`, `user_layout.S`, `user_large_layout.S` | User entry point and linker section layouts |
| `user/shell.c` | Shell line input, history, and command dispatch |
| `user/shell_fs.c` | Filesystem commands (`ls`, `cat`, `cd`, `df`, ...) |
| `user/shell_jobs.c` | Job, process, and timer commands (`run`, `ps`, `kill`, ...) |
| `user/vi.c`, `user/vi_buffer.*`, `user/vi_screen.*` | Standalone modal editor, undo history, and ANSI terminal |
| `user/cc.c`, `user/native_cc.*`, `user/native_emit.*` | Native user-program C compiler and RV32 emitter |
| `user/mkboot.c` | Wrap a flat image in a ROCO boot packet |
| `user/editor.c`, `user/editor.h` | Line editor for the shell's legacy script runner |
| `user/hello.c`, `worker.c`, `countdown.c`, `primes.c`, `chain.c`, `spin.c`, `alloc.c` | Bundled programs |
| `tests/user_probe.S` | Isolation probe used by the probe image |
| `rootfs/*.manifest` | Filesystem contents for the default, probe, and console images |
| `tools/mkfs.py` | Pack manifests, text files, and ELFs into the rootfs image |
| `tools/mkkernel.py` | Preprocess the kernel C and pad the boot platform for `cc -K` |
| `tools/mklink.py`, `user/ldkernel.c` | Prepare relocations from ELF objects and apply them in the guest |
| `tools/mksyms.py` | Generate crash-report symbol tables from linker maps |
| `tools/test_boot.py` | Boot and console transcript checks |
| `Makefile`, `Doxyfile` | Build, test, console, and documentation entry points |

## Build and run

With Doxygen installed, run `make docs` and open `build/docs/html/index.html`.
The HTML includes this overview, the kernel core and filesystem groups, the
user syscall ABI, runtime, shell, and editor groups, and browsable C sources.
Generating it does not build the OS.

```sh
cmake -S ../cc -B ../cc/build
cmake --build ../cc/build
make
make test
```

The target build uses `roco_cc`, `roco_as`, and `roco_ld` from `../cc`; no
RISC-V GCC or binutils are needed. Rebuild the host tools after changing
`cc/` before rebuilding the OS. Packaging uses Python 3. `make test`
uses the SoC's Verilator UART boot testbench and checks that both programs
exit successfully and print their own messages, in either order:

```text
hart 0 user hello
hart 1 user worker
```

The same target also boots an isolation image and checks that a user load
from a supervisor-only page faults on hart 1. It then boots the console
image, feeds it commands over UART, and checks the resulting transcript.
The inputs and expected output are in `tools/test_boot.py`.

## Simulated console

The shell is a user program with four parts:

| File | Responsibility |
| --- | --- |
| `user/shell.c` | UART line input, command history, and dispatch |
| `user/shell_fs.c` | File and directory commands, including the startup `/motd` read |
| `user/shell_jobs.c` | Job launch, display names, status, and timer commands |
| `user/editor.c` | Line editing and legacy script execution |

The command modules use the same user syscall wrappers as programs under
`/bin`. They do not access kernel data directly.

```sh
make console
```

Wait for `roco_os> `, then try:

```text
run countdown &
run worker 0 &
hart
jobs
wait
exit
```

The shell runs in user mode on hart 0. Either hart can time-slice
`worker` and `countdown` in separate user address spaces. On hart 0 the
shell gets its own time slice and normally reads UART input. It can hand
the console to a foreground program on hart 0. The timer slice is 20,000
`mtime` ticks; `yield()` can hand off
early. `run <worker|countdown> [0|1] &` returns immediately and defaults to
hart 1 when no hart is specified. There is one instance
slot for each bundled program; duplicate active launches are rejected.
`jobs` reports both slots and `wait` waits for all active jobs. A fresh
launch resets that program's writable data and stack. Both programs
are bundled at build time.

`make console` lets the guest handle keystrokes immediately. The shell
echoes input, uses Up/Down for history, and clears the input line on Ctrl-C.
`exit` or Ctrl-D closes the shell and waits for running jobs before the
simulator stops and restores the host terminal.

You can also pipe commands from a script:

```sh
printf 'run countdown &\nhart\nwait\nexit\n' | make console
```

`make test` also checks the shell transcript over the simulated UART.

### Vim-style editor

Run `vi [FILE]` in the console. The editor opens an existing file, starts
a new buffer for a missing file, or opens an unnamed buffer when no path is
supplied. It uses a fixed 80×24 ANSI viewport and edits up to 4 KiB.
Files are in RAM and remain available until the next reset.

| Mode | Keys |
| --- | --- |
| Normal | `h j k l` or arrows; `w b e`; `0 ^ $`; `gg`, `G`, and numeric counts |
| Insert | `i I a A o O` enter insert mode; Escape returns to normal mode |
| Edit | `d`, `c`, or `y` followed by a motion; `dd`, `cc`, `yy` for whole lines; `x` deletes; `p`/`P` paste |
| Visual | `v` selects characters, `V` selects lines; move, then `d`, `c`, or `y` |
| History and search | `u` undoes, Ctrl-R redoes; `/text` or `?text` searches literally; `n`/`N` repeat |
| Commands | `:w [FILE]`, `:wq`, `:x`, `:q`, `:q!`, `:e [FILE]`, `:e!`, `:NUMBER`, and `:help` |
| Substitute | `:s/old/new/` on the current line or `:%s/old/new/g` throughout the buffer |

For example, type `vi /tmp/hello.txt`, press `i`, type the text, press
Escape, then enter `:wq`. `cat /tmp/hello.txt` reads back the saved file.
Use quotes at the shell prompt for filenames with spaces. The editor
implements a Vim-style command set; it has one buffer and one unnamed
register and searches for literal text.

### Compile a program in the guest

Use `vi /tmp/hello.c` to save this file:

```c
int main(void)
{
    puts("Hello from the guest compiler.");
    return 0;
}
```

Then compile and run it from the console:

```text
cc /tmp/hello.c /tmp/hello
run /tmp/hello
```

`cc SOURCE OUTPUT` runs on the guest and writes a Roco executable containing
RV32 machine code. It accepts one translation unit up to 120 KiB. Its
bootstrap subset supports functions, integer and pointer expressions, fixed
arrays, scalar globals, and `if`, `while`, `do`, and `for`. Use a preprocessed
translation unit for inputs that use headers or macros. `cc -B SOURCE OUTPUT`
selects the larger executable layout for the result.

### Bootstrap the compiler on Roco

`make selfhost-console` boots an image with a seed `/bin/cc` and
`/src/cc.i`, the preprocessed source of the actual compiler and its
runtime. At the guest prompt:

```text
cc -B /src/cc.i /tmp/cc1
run /tmp/cc1 0 -- -B /src/cc.i /tmp/cc2
```

Both commands compile source to RV32 machine code on Roco. The host builds
the initial seed and prepares the source file when packaging the boot image.
`make test-selfhost-model` runs both builds in the software SoC, compares
`cc1` and `cc2` byte for byte, and runs programs compiled by both generations.
`make test-selfhost` runs the bootstrap under Verilator and compares guest
file sizes and hashes over UART. `make test-model` runs the boot, isolation,
console, and workbench tests in the software SoC. The guest compiler emits
user programs directly.

### Link a bootable kernel in the guest

`make build-console` boots a development image with `/bin/ldkernel` and
`/examples/kernel.rlk`. The bundle contains unpatched sections and relocation
records derived from the host-built boot, supervisor, kernel, filesystem,
and default-rootfs objects. Run:

```text
run ldkernel 0 -- /examples/kernel.rlk /tmp/roco_os.bin
```

The guest applies the RV32 relocations and writes a flat image for the UART
bootloader, which loads it at `0x10000000`. The development image uses the
shell and linker, and the result boots the default hello/worker system.
`make test-relink` exports the guest's image over UART, compares it
byte-for-byte against `roco_ld`, and boots the exported image in the
simulator. Object compilation, assembly, and bundle preparation still run on
the host; the guest currently performs the final relocation and image-writing
stage.

### Compile and install a kernel in the guest

`make kernel-console` starts the software SoC with the kernel build tools.
The host builds this initial OS image and its `cc` seed. It also prepares
`/src/kernel.i` by preprocessing `kernel.c`, `fs.c`, `kernel_install.c`, and
`kernel_flash.c` together. `/src/boot.bin` contains host-assembled startup and
trap code plus the target root filesystem, including host-built user programs.
`/src/boot.sym` supplies the addresses of the symbols imported from that
platform image. Inside Roco, `cc` compiles the preprocessed kernel C to RV32
and combines it with the platform image.

```text
cc -K /src/kernel.i /src/boot.bin /src/boot.sym /tmp/os.bin
run mkboot 0 -- /tmp/os.bin /tmp/os.pkt
install /tmp/os.pkt
```

`mkboot` adds the standard `ROCO` header and payload CRC. `install` validates
the packet before rebooting into it from SDRAM, with no host upload. The new
kernel mounts its own bundled RAM filesystem. Its shell, worker, and
countdown programs are installed; the build tools and source files are in the
initial build image. Stop any background jobs before installing.

Use `install -f /tmp/os.pkt` in place of `install` to persist the image on a
flash-enabled SoC. The installer writes and verifies the payload before
committing the header in the reserved W25Q128 OS slot. Reset or power-cycle
to boot the installed image again. Changes to the RAM filesystem are
volatile. Hold user button 0 through reset to force the UART loader.

To try persistent installation in the software SoC, run these from `os/`:

```sh
make build/roco_os-kernel-build.bin soc-model
python3 tools/console.py ../soc/model/roco-model \
    --bin build/roco_os-kernel-build.bin --flash build/os.flash
# After installing with -f and exiting, start a fresh machine:
python3 tools/console.py ../soc/model/roco-model --flash build/os.flash
```

`make test-kernel-model` verifies the SDRAM install through the guest
console. `make test-kernel-flash-model` verifies persistent installation and
cold boot in a fresh software SoC. `make test-kernel-flash-rtl` replays the
installed packet into the Verilator SoC, so the SPI reader and boot loader
are checked against the guest-built image; it takes a few minutes.

### Line editor and scripts

`edit` opens a single RAM-only document (12 lines of up to 79 characters).
Type a line to append it. `.list` shows numbered lines, `.set N text`
replaces a line, `.del N` deletes one, `.clear` empties the document, and
`.quit` returns to the shell without discarding the document. `.save` can
write it to the [RAM filesystem](#filesystem), but neither the document
nor saved changes survive a reset.

Try typing this at the console:

```text
edit
print result:
set 40
add 2
show
repeat 2 hello
.quit
script
```

`script` runs the document from the top. Blank lines and `#` comments
are ignored. `set` and `add` operate on a single decimal accumulator
(0 through 999999), `show` prints it, and `repeat N text` prints text up
to 20 times. An invalid statement stops execution and reports the line
number. Scripts run in the shell task; background jobs still get their
own time slices.

## Images and manifests

`tools/mkfs.py` builds each image's filesystem from a manifest. The base
manifest declares `/bin`, `/dev`, `/examples`, `/home`, `/home/user`, and
`/tmp` plus the startup text files; the variant manifests add executables:

| Manifest | Programs | Kernel behavior |
| --- | --- | --- |
| `rootfs/default.manifest` | `hello`, `worker` | Fixed hart 0/hart 1 programs |
| `rootfs/probe.manifest` | `hello`, `probe` | Hart 1 runs the isolation probe |
| `rootfs/console.manifest` | `shell`, `worker`, `countdown`, `primes`, `chain`, `spin`, `alloc`, `vi`, `cc` | Shell plus two job slots |
| `rootfs/build.manifest` | `shell`, `worker`, `countdown`, `ldkernel` | Guest kernel linker and its object bundle |
| `rootfs/selfhost.manifest` | `shell`, `worker`, `countdown`, `cc` | Compiler seed and preprocessed compiler source |
| `rootfs/kernel-build.manifest` | `shell`, `worker`, `countdown`, `cc`, `mkboot` | Kernel build inputs and installation tools |
| `rootfs/kernel-target.manifest` | `shell`, `worker`, `countdown` | Console filesystem bundled with the guest-built kernel |

Manifest entries are `dir /path`, `txt /path host-file`, `exe /path
host-elf`, `exe-large /path host-elf`, `exe-builder /path host-elf`, or
`include another.manifest`.
Paths are absolute and every
parent directory must be declared; the packer sorts entries so directories
are created first. It rejects duplicate paths, recursive includes, and
oversized images. The kernel admits at most 63 non-root entries, 8192 bytes
of packed names, and 384 KiB of packed file data.

An executable entry is a four-word header followed by word-aligned text and
initialized data. Header flags 1, 3, and 5 select the original, extended,
and compiler layouts respectively. The packer requires `.text` to start at `0x00400000` and
rejects any allocated section other than `.text`, `.rodata`, `.data`, or
`.bss`.

## Filesystem

The kernel image embeds a small RAM filesystem built from
`rootfs/base.manifest` by `tools/mkfs.py`. At boot the kernel copies every
manifest entry into 512-byte blocks in a 2 MiB SDRAM arena; directories,
file data, and free space all live there until the next reset. There are 64
inodes and 4096 blocks.

The shell works with paths the way you would expect:

```text
roco_os> ls /examples
roco_os> cat /readme.txt
roco_os> mkdir /home/user/work
roco_os> cd /home/user
roco_os> pwd
roco_os> edit /home/user/notes.txt
roco_os> df
```

`edit [path]` opens a file into the 12-line editor, or resumes the
current document with no path. `.save [path]` writes the document back,
`.clear` empties it, `.quit` leaves the editor without discarding it, and
`script` still runs the document as before.
`read` on console descriptor 0 never blocks the kernel: it drains what is
available, or returns `-2` when the input queue is empty. Descriptors 1 and
2 are output-only.

User programs use these calls:

| Number | Call | Result |
| --- | --- | --- |
| 7 | `open(path, flags)` | File descriptor, or `-1` |
| 8 | `close(fd)` | `0`, or `-1` |
| 9 | `seek(fd, offset, whence)` | New offset, or `-1` |
| 10 | `stat(path, info)` | `0`, or `-1` |
| 11 | `fstat(fd, info)` | `0`, or `-1` |
| 12 | `unlink(path)` | `0`, or `-1` |
| 13 | `mkdir(path)` | `0`, or `-1` |
| 14 | `rmdir(path)` | `0`, or `-1` |
| 15 | `rename(from, to)` | `0`, or `-1` |
| 16 | `readdir(fd, index, name, cap)` | Entry type, `0` at the end, or `-1` |
| 17 | `fsinfo(info)` | `0`, or `-1` |
| 18 | `chdir(path)` | `0`, or `-1` |
| 19 | `getcwd(buffer, cap)` | `0`, or `-1` |
| 20 | `getpid()` | Process id |
| 21 | `getppid()` | Parent process id (`0`) |
| 22 | `exec(path)` | Replaces the program, or `-1` |
| 23 | `spawn(path, hart)` | Job slot (1 or 2), `JOB_BUSY`, or `-1` |
| 32 | `spawnv(path, hart, argv)` | `spawn` with a supplied argument vector |
| 33 | `execv(path, argv)` | `exec` with a supplied argument vector |
| 34 | `spawnfg(path, hart, argv)` | Start a job with immediate console ownership |
| 35 | `replace_file(staged, path)` | Atomically publish a staged regular file |

`open` flags are `O_RDONLY`, `O_WRONLY`, `O_RDWR`, `O_CREAT`, `O_TRUNC`,
and `O_APPEND`; `seek` origins are `SEEK_SET`, `SEEK_CUR`, and `SEEK_END`.
`stat` fills four words: type (`FS_FILE`, `FS_DIR`, `FS_DEV`), size in
bytes, inode number, and block count. `fsinfo` fills four words: total and
free blocks, then total and free inodes. Every process has its own
descriptors and working directory; descriptors 0, 1, and 2 start as
console input, console output, and console output.


## Programs and processes

User programs live in the filesystem, not in the kernel image. Each image
manifest lists them as `exe` entries: the default image ships
`/bin/hello` and `/bin/worker`, the probe image swaps in `/bin/probe`,
and the console image ships a shell plus `worker`, `countdown`, `primes`,
`chain`, `spin`, and `alloc`. The kernel loads a program's text and data
from its file into the slot's backing RAM at boot and whenever the slot is
reused.

The shell runs anything under `/bin`, either by its bare name or by path:

```text
roco_os> run primes &
roco_os> run /bin/chain &
roco_os> run /bin/worker 0 -- example "two words"
```

`run` with `&` returns immediately and reports the job slot; without
`&` the job runs in the foreground and its console output is shown
instead of dropped. `jobs` and `wait` work as before, showing the spawned
program's name. At most two background
jobs fit; a third reports no free slot until one finishes. A job that
`exec()`s another path keeps its slot, files, and working directory but
starts the new program from its entry point with a fresh stack.
Programs can declare `int main(int argc, char **argv)`. The kernel copies
the arguments onto the new stack, bounds an explicit vector to 32 entries
and 1 KiB of strings (including terminators), and supplies the executable
path as `argv[0]` when the caller omits the vector. The shell passes
arguments after `--` and supports quotes and backslash escaping there.

`/bin/primes` prints primes up to 100 and records them in
`/tmp/primes.txt`, since background jobs cannot write to the console.
`/bin/chain` writes `/tmp/chained.txt` and then execs `/bin/worker`.
`/bin/spin` yields forever until the shell kills it.

`sleep <ticks>` parks the calling task for at least that many `mtime`
ticks; `uptime` prints the low 32 bits of `mtime`. The shell keeps the
last eight commands: Up recalls older entries and Down moves back toward
a blank line. `sbrk` moves the
program break inside the program's 8 KiB or 16 KiB heap, and the user runtime builds
`malloc`, `free`, and `calloc` on top of it; `/bin/alloc` exercises the
allocator and records `/tmp/alloc.ok`. `ps` lists every
process id with its state, and `kill <pid>` stops a job (or clears a
finished one) at any time:

```text
roco_os> run spin &
roco_os> ps
pid 1 shell: active on hart 0.
pid 2 spin: active on hart 1.
roco_os> kill 2
roco_os> ps
pid 1 shell: active on hart 0.
pid 2 spin: idle.
pid 3 countdown: idle.
roco_os> jobs
No job yet.
```

## Crash reports

A trap the kernel cannot resume prints a self-contained report before the
hart halts: the mode, hart, process and cause, the faulting addresses, the
whole register file, and a backtrace. A user-mode fault in a job slot is
reported the same way and then retires that job, so the shell survives.

```text
*** roco_os panic: user-mode fault on hart 0, pid 1 (/bin/shell)
    cause 15 (store page fault)  epc 004013cc  tval 0040c000
 zero 00000000 ra 00401414 sp 0040efc0 gp 00408800
 ...
    user stack 0040efc0..00410000
      #0 004013cc  level3+0x2c
      #1 00401414  level2+0x24
      #2 00401458  level1+0x24
      #3 004014bc  main+0x44
```

Backtraces follow the frame records roco_cc emits (`[s0+12]` holds the
return address, `[s0+8]` the caller's `s0`). Names come from symbol tables
that `tools/mksyms.py` builds from the linker's `-Map` output: the kernel
is linked twice, once for the map, and every user program link writes
`build/user-<name>.map`. A corrupted frame chain falls back to listing
stack words that point into text.

## Boot and trap entry points

`boot.S` runs in M mode. Hart 0 clears kernel BSS and calls `kernel_init()`
to mount the root filesystem and prepare user mappings before releasing
hart 1. Both harts call `supervisor_main()` in S mode with a private stack.

`supervisor.S` switches to that stack with `sscratch`, saves registers and
`sepc`, and passes the frame, `scause`, and the previous privilege bit to
`supervisor_trap()`. The `TF_*` offsets in `kernel.c` describe the same
frame in 32-bit words; the assembly offsets are in bytes. A syscall
usually returns through the same frame, while a timer interrupt can
schedule a different user context before `sret`.

## Boot artifacts

`build/roco_os.elf` has kernel symbols, `build/roco_os.bin` is the flat
board image, and `build/roco_os.packet.hex` is the UART packet for simulation.
To upload on hardware with the SoC bootloader waiting for a packet:

```sh
python3 ../soc/scripts/boot.py --bin build/roco_os.bin --port /dev/tty.YOUR_DEVICE
```

This upload command requires `pyserial` and returns after the `K`
acknowledgment. User output follows on the same 115200-baud UART.

## User programs

The default image runs `user/hello.c` (hart 0) and `user/worker.c`
(hart 1); the console image runs the `user/shell.c` shell on hart 0 with
`worker`, `countdown`, `primes`, `chain`, `spin`, and `alloc` available
under `/bin`.
Each program is linked at `0x00400000`; each hart sees its own physical
backing pages at the same virtual addresses. The filesystem packer rejects
programs that do not fit the following layout:

| Virtual range | User permissions | Contents |
| --- | --- | --- |
| `0x00400000` to `0x00407fff` | Read, execute | `.text`, `.rodata` (32 KiB) |
| `0x00408000` to `0x00409fff` | Read, write | `.data`, zeroed `.bss` (8 KiB) |
| `0x0040a000` to `0x0040bfff` | Read, write | 8 KiB heap |
| `0x0040c000` to `0x0040cfff` | Unmapped | Stack guard |
| `0x0040d000` to `0x0040ffff` | Read, write | 12 KiB stack |

The extended layout is available to larger tools such as `vi`. It keeps
the same entry address and permissions with 64 KiB of text, 16 KiB of
static data at `0x00410000`, a 16 KiB heap at `0x00414000`, an unmapped
guard page at `0x00418000`, and a 12 KiB stack at `0x00419000`. Link these
programs with `user_large_layout.S` and pack them as `exe-large`.

The compiler layout keeps the same entry and permissions with 512 KiB of
text, 64 KiB of static data at `0x00480000`, a 128 KiB heap at `0x00490000`,
a guard page at `0x004b0000`, and a 60 KiB stack at `0x004b1000`. Link tools
that need this layout with `user_builder_layout.S` and pack them as
`exe-builder`.

The kernel, backing-page aliases, and MMIO are supervisor-only. The
kernel validates user buffer ranges before reading through its own aliases.
The UART is a shared console guarded by a spinlock; only the console owner
may write. Background jobs that need output must redirect it to a file, so
their lines never interrupt a shell prompt or a foreground command.

Physical allocations stay within the first 8 MiB of SDRAM mapped by the
kernel and modeled by the boot simulator:

| Physical range | Contents |
| --- | --- |
| `0x10000000` | Kernel image, BSS, and Sv32 page tables |
| `0x10080000` | Slot 0 user backing slab (112 KiB) |
| `0x1009c000` | Slot 1 user backing slab (112 KiB) |
| `0x100b8000` | Slot 2 user backing slab (112 KiB, console image only) |
| `0x100fd000` | Hart 1 supervisor stack (8 KiB, grows down) |
| `0x100ff000` | Hart 0 supervisor stack (8 KiB, grows down) |
| `0x10100000` | Slot 0 compiler backing slab (768 KiB) |
| `0x101c0000` | Slot 1 compiler backing slab (768 KiB) |
| `0x10280000` | Slot 2 compiler backing slab (768 KiB) |
| `0x10400000` | 2 MiB filesystem arena |

`user/syscall.h` declares the wrappers implemented in `user/syscall.S`.
The syscall ABI puts the number in `a7` and up to four arguments in
`a0`–`a3`, then issues `ecall`. The result comes back in `a0`.

| Number | Call | Result |
| --- | --- | --- |
| 1 | `write(fd, buf, len)` | Bytes written, or `-1` for a bad descriptor or buffer |
| 2 | `read(fd, buf, len)` | Bytes read, `0` at end of file, `SYS_AGAIN` if no console input is ready |
| 3 | `exit(status)` | Never returns; returning from `main` does the same thing |
| 4 | `yield()` | `0`; a console task gives up the rest of its time slice if another task is runnable |
| 5 | `gethart()` | `0` or `1` |
| 6 | `readchar()` | Next UART byte for the hart 0 shell (or the default hart 0 program); `-1` if unavailable |
| 22 | `exec(path)` | Replaces the program, or `-1` (keeps running the old one) |
| 23 | `spawn(path, hart)` | Job slot, `JOB_BUSY`, or `-1` |
| 30 | `syscall(SYS_RUN_JOB, id, hart)` | Shell only: submits a job, returns `0`, `JOB_BUSY`, or `-1` |
| 31 | `syscall(SYS_JOB_STATUS, id, 0)` | Shell only: returns idle, `JOB_ACTIVE + hart`, or completion status |

The file calls are documented under [Filesystem](#filesystem). Unknown calls
return `-1`. In the default image the system stops when both programs
exit successfully, or immediately on a nonzero exit or an unhandled trap.
In the console image a nonzero job exit or a delegated user-mode fault is
reported as job status rather than stopping the shell. The scheduler saves
RV32 integer registers and the program counter; vector jobs are not
supported.
