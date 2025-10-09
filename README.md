# Task 4: Dynamic Task Loading with Metadata Table

## Table of Contents
1. [Design Overview](#design-overview)
2. [Implementation Details](#implementation-details)
3. [How It Works Step-by-Step](#how-it-works-step-by-step)
4. [Key Data Structures](#key-data-structures)
5. [Developer Reference](#developer-reference)

---

## Design Overview

### Objectives
- **Compact Image**: Remove large padding gaps between kernel and user ELFs so the image stays compact
- **Name-based Discovery**: Provide a shared metadata table so the kernel can discover tasks by name instead of numeric IDs
- **Reproducible Boot**: Keep the boot process reproducible and easy to debug for future tasks

### Builder Philosophy
- Parse every PT_LOAD segment in order and append raw bytes directly after the previous payload; only the boot block retains sector padding
- Capture byte-accurate offsets, sizes, and ELF entry points in `task_info_t`, then append that array at the end of the image
- Store kernel sector count, app-info offset/size, and task count in reserved boot-block slots without disturbing the `0x55AA` signature

### Kernel Philosophy
- During boot, read the metadata table once, cache it in `tasks[]`, and list available names to the console
- When a user chooses an app, perform sector-aligned reads through a bounce buffer so partially aligned ELFs load safely
- After copying file bytes, zero any declared `.bss` slack, issue a `fence.i`, and jump to the recorded entry point

### Developer Experience
- `task_info_t` lives in a shared header and is used by both the toolchain and the kernel to avoid divergent layouts
- `make image` always rebuilds `createimage` with host-friendly includes so the struct definition remains a single source of truth
- Debug helpers (`--extended` flag, `make asm`) make it straightforward to inspect layout decisions and verify offsets on demand

---

## Implementation Details

### 1. Shared Task Metadata Structure

**File**: `include/os/task.h:26`

```c
typedef struct {
    char     name[TASK_NAME_LEN];  // 32 bytes: application name
    uint32_t offset;                // Byte offset in image file
    uint32_t filesz;                // Bytes to copy from image (actual file content)
    uint32_t memsz;                 // Total bytes in memory (filesz + BSS)
    uint64_t entry;                 // ELF entry point virtual address
} task_info_t;  // Total: 56 bytes
```

**Key Design Decisions**:
- **Name field**: Allows kernel to look up tasks by human-readable names
- **Offset**: Byte-level precision (not sector-aligned) for compact packing
- **filesz vs memsz**: Supports BSS sections that must be zero-initialized
- **Cross-compilation support**: Conditionally includes `<stdint.h>` for host build vs `<type.h>` for kernel

### 2. Boot Block Metadata Layout

**Location**: Last 16 bytes of boot sector (512-byte block)

```
Offset from start of boot block:
  496 (0x1F0): appinfo_offset (4 bytes) - byte offset to task_info_t array
  500 (0x1F4): appinfo_size   (4 bytes) - size of task_info_t array in bytes
  508 (0x1FC): os_size        (2 bytes) - kernel size in sectors
  510 (0x1FE): task_num       (2 bytes) - number of tasks
  512 (0x200): signature      (2 bytes) - 0xAA55 magic number
```

**Why these locations?**
- Positioned at end of boot sector to avoid conflicts with boot code
- Aligned to natural boundaries for easy reading
- Preserves boot signature at traditional offset 0x1FE

### 3. Image Building Process

**File**: `tools/createimage.c:76`

**Step-by-step image construction**:

1. **Open output image file**
   - Creates `build/image`

2. **Process bootblock** (files[0])
   - Read ELF header and program headers
   - Write all PT_LOAD segments sequentially
   - **Pad to exactly 512 bytes** (sector boundary) at `createimage.c:143`
   - This ensures boot sector is properly formatted

3. **Process kernel** (files[1])
   - Read ELF header and program headers at `createimage.c:105`
   - Write all PT_LOAD segments immediately after bootblock
   - Track `nbytes_kernel` for metadata at `createimage.c:125`
   - **No padding** - kernel ends where last segment ends

4. **Process user tasks** (files[2..n])
   - For each task:
     - Record `start_phyaddr` (current position in image) at `createimage.c:96`
     - Read and write all PT_LOAD segments
     - Calculate at `createimage.c:147`:
       - `offset = start_phyaddr`
       - `filesz = phyaddr - start_phyaddr`
       - `entry = ELF e_entry`
       - `memsz = max(segment_end) - entry`
     - Store in `taskinfo[taskidx]`
     - Extract filename as task name
     - **No padding** - tasks are tightly packed

5. **Append task_info_t array** at `createimage.c:163`
   - Write entire `taskinfo` array at current offset
   - Record `appinfo_offset` and `appinfo_size`

6. **Pad to sector boundary** at `createimage.c:171`
   - Ensures entire image is sector-aligned for SD card writes

7. **Write metadata to boot block** at `createimage.c:174` (via `write_img_info`)
   - Seek back to boot sector offsets
   - Write appinfo_offset, appinfo_size, kernel_sectors, task_num
   - Write 0xAA55 signature

**Result**: Compact image with no internal padding, metadata table at end, boot sector contains pointers.

### 4. Kernel Initialization

**File**: `init/main.c:41` - Function `init_task_info()`

**Step-by-step metadata loading**:

1. **Read boot block metadata** at `init/main.c:43`
   ```c
   uint32_t appinfo_size   = *(uint32_t *)BOOT_INFO_ADDR(496);
   uint32_t appinfo_offset = *(uint32_t *)BOOT_INFO_ADDR(500);
   short    task_num       = *(short *)BOOT_INFO_ADDR(510);
   ```
   - Direct memory reads from boot block (already in memory at 0x50200000)

2. **Validate parameters** at `init/main.c:50`
   - Clamp `task_num` to `TASK_MAXNUM` (16)
   - Clamp `appinfo_size` to prevent buffer overflow
   - Handle edge case: task_num = 0

3. **Calculate sector-aligned read parameters** at `init/main.c:62`
   ```c
   uint32_t sector        = appinfo_offset / 512;
   uint32_t sector_offset = appinfo_offset % 512;
   uint32_t bytes_to_read = sector_offset + appinfo_size;
   uint32_t sector_cnt    = NBYTES2SEC(bytes_to_read);
   ```
   - **Why**: BIOS SD read requires sector alignment
   - Must read entire sectors, then extract relevant bytes

4. **Read via bounce buffer** at `init/main.c:74`
   ```c
   static uint8_t raw_info_buf[SECTOR_SIZE * 8];
   bios_sd_read(raw_info_buf, sector_cnt, sector);
   memcpy(tasks, raw_info_buf + sector_offset, appinfo_size);
   ```
   - Reads multiple sectors into temporary buffer
   - Copies only the task_info_t bytes to `tasks[]` array

5. **Display available tasks** at `init/main.c:78`
   - Iterates through `tasks[]` and prints each name
   - Provides user feedback during boot

### 5. Task Loading by Name

**File**: `kernel/loader/loader.c:8` - Function `load_task_img()`

**Step-by-step task loading**:

1. **Name lookup** at `loader.c:10`
   ```c
   for (int i = 0; i < task_num; ++i) {
       if (strcmp(tasks[i].name, taskname) == 0) {
           idx = i;
           break;
       }
   }
   ```
   - Linear search through task array
   - Returns 0 if not found at `loader.c:19`

2. **Setup loading parameters** at `loader.c:22`
   ```c
   uint32_t sector        = info->offset / SECTOR_SIZE;
   uint32_t sector_offset = info->offset % SECTOR_SIZE;
   uint32_t remaining     = info->filesz;
   uint64_t dest          = info->entry;
   ```

3. **Handle first partial sector** at `loader.c:28` (if task starts mid-sector)
   ```c
   if (sector_offset != 0) {
       bios_sd_read(sector_buf, 1, sector);  // Read one sector
       uint32_t chunk = SECTOR_SIZE - sector_offset;
       if (chunk > remaining) chunk = remaining;
       memcpy((void *)dest, sector_buf + sector_offset, chunk);
       // Update dest, remaining, sector
   }
   ```
   - **Why**: Task data may start at non-sector-aligned offset
   - Uses 512-byte bounce buffer to read partial sector
   - Copies only the relevant bytes

4. **Read full sectors directly** at `loader.c:38`
   ```c
   if (remaining >= SECTOR_SIZE) {
       uint32_t full_blocks = remaining / SECTOR_SIZE;
       bios_sd_read(dest, full_blocks, sector);  // Direct DMA
       // Update dest, remaining, sector
   }
   ```
   - **Optimization**: Bulk transfer for sector-aligned data
   - No intermediate buffer needed

5. **Handle last partial sector** at `loader.c:46`
   ```c
   if (remaining > 0) {
       bios_sd_read(sector_buf, 1, sector);
       memcpy((void *)dest, sector_buf, remaining);
   }
   ```
   - Handles trailing bytes less than one sector

6. **Zero-fill BSS section** at `loader.c:51`
   ```c
   if (info->memsz > info->filesz) {
       memset((void *)(info->entry + info->filesz), 0,
              info->memsz - info->filesz);
   }
   ```
   - **Critical**: Uninitialized global variables must be zeroed
   - BSS section not stored in file, created at runtime

7. **Instruction fence** at `loader.c:55`
   ```c
   asm volatile("fence.i" ::: "memory");
   ```
   - **Why**: Synchronizes instruction cache after code loading
   - RISC-V requires explicit fence for self-modifying code scenarios

8. **Return entry point** at `loader.c:57`
   - Kernel calls this as function pointer: `void (*handler)() = (void (*)())entry;`

### 6. User Interaction

**File**: `init/main.c:123` - Function `main()`

**Interactive shell loop**:

1. **Prompt user**
   ```
   Select app> _
   ```

2. **Read input with line editing** at `init/main.c:125`
   - Supports backspace (ASCII 8 or 127) at `init/main.c:135`
   - Echo characters to console
   - Handles Enter (CR/LF) at `init/main.c:130`
   - Buffer limit: 64 characters

3. **Attempt to load task** at `init/main.c:151`
   ```c
   uint64_t entry = load_task_img(input_buf);
   if (entry == 0) {
       // Display error + list available tasks
   }
   ```

4. **Execute task** at `init/main.c:162`
   ```c
   void (*handler)() = (void (*)())entry;
   handler();
   ```
   - Direct function call to loaded code
   - Task runs until completion (no multitasking yet)

5. **Return to prompt**
   - After task completes, loop continues

---

## How It Works Step-by-Step

### Complete Flow from Build to Execution

#### Phase 1: Image Building (Host Machine)

```
make all
  ├─> Compile bootblock.S → build/bootblock (entry 0x50200000)
  ├─> Compile kernel sources → build/main (entry 0x50201000)
  ├─> Compile user tasks → build/print, build/hello, etc. (entry 0x52000000)
  └─> Run createimage tool:

      1. Write bootblock (512 bytes, padded)
         Image: [bootblock: 0-511]

      2. Write kernel immediately after
         Image: [bootblock: 0-511][kernel: 512-???]

      3. Write task "print" immediately after kernel
         taskinfo[0] = {name="print", offset=???, filesz=???, memsz=???, entry=0x52000000}
         Image: [bootblock][kernel][print]

      4. Write task "hello" immediately after
         taskinfo[1] = {name="hello", offset=???, filesz=???, memsz=???, entry=0x52000000}
         Image: [bootblock][kernel][print][hello]

      5. Write taskinfo array at end
         appinfo_offset = current position
         appinfo_size = 56 * task_count
         Image: [bootblock][kernel][print][hello][taskinfo array]

      6. Pad to sector boundary
         Image: [bootblock][kernel][print][hello][taskinfo array][padding]

      7. Write metadata to boot sector offsets 496-511:
         [496-499]: appinfo_offset
         [500-503]: appinfo_size
         [508-509]: kernel_sectors
         [510-511]: task_num
         [510-511]: 0xAA55 signature (at 510-511 offset)
```

#### Phase 2: Bootloader Execution (RISC-V Target)

```
U-Boot loads bootblock from SD card to 0x50200000
  ↓
bootblock.S executes:
  1. Read kernel_sectors from 0x50200000 + 508
  2. Calculate kernel size in bytes
  3. Read kernel from SD sector 1 to memory 0x50201000
  4. Jump to 0x50201000
```

#### Phase 3: Kernel Initialization

```
head.S (_start):
  1. Clear BSS section
  2. Setup stack at 0x50500000
  3. Call main()

main():
  1. init_jmptab() - setup BIOS function table
  2. init_task_info():

     a. Read from boot block memory:
        appinfo_offset = *(uint32_t *)(0x50200000 + 496) = e.g., 12345
        appinfo_size   = *(uint32_t *)(0x50200000 + 500) = e.g., 112 (2 tasks * 56)
        task_num       = *(short *)(0x50200000 + 510)    = e.g., 2

     b. Calculate sector read parameters:
        sector        = 12345 / 512 = 24
        sector_offset = 12345 % 512 = 57
        bytes_to_read = 57 + 112 = 169
        sector_cnt    = (169 + 511) / 512 = 1

     c. Read sectors into bounce buffer:
        bios_sd_read(raw_info_buf, 1, 24)
        → raw_info_buf now contains sector 24 (512 bytes)

     d. Extract task_info_t array:
        memcpy(tasks, raw_info_buf + 57, 112)
        → tasks[0] = {name="print", offset=1024, filesz=2048, ...}
        → tasks[1] = {name="hello", offset=3072, filesz=1536, ...}

     e. Display available apps:
        "Available apps:"
        "  - print"
        "  - hello"

  3. Enter interactive loop:
     "Select app> "
```

#### Phase 4: Task Loading and Execution

```
User types: "print<Enter>"

main() calls load_task_img("print"):

  1. Lookup "print" in tasks[] → found at index 0
     info = &tasks[0]
       offset = 1024
       filesz = 2048
       memsz  = 2560
       entry  = 0x52000000

  2. Calculate sector parameters:
     sector        = 1024 / 512 = 2
     sector_offset = 1024 % 512 = 0  (sector-aligned!)
     remaining     = 2048
     dest          = 0x52000000

  3. First partial sector check:
     sector_offset == 0, so skip

  4. Read full sectors:
     full_blocks = 2048 / 512 = 4
     bios_sd_read(0x52000000, 4, 2)
     → Loads 2048 bytes from SD sectors 2-5 directly to memory
     remaining = 0

  5. Last partial sector check:
     remaining == 0, so skip

  6. Zero-fill BSS:
     bss_size = 2560 - 2048 = 512
     memset(0x52000000 + 2048, 0, 512)
     → Clears 512 bytes of uninitialized data

  7. Fence instruction cache:
     fence.i

  8. Return entry point: 0x52000000

main() receives entry = 0x52000000:
  handler = (void (*)())0x52000000
  handler()  → Jumps to print task code

Print task executes:
  - Uses bios_putstr() to output text
  - Eventually returns to main()

main() shows prompt again:
  "Select app> "
```

---

## Key Data Structures

### task_info_t Memory Layout

```
Offset  Size  Field          Description
------  ----  -------------  ----------------------------------
0       32    name[32]       NULL-terminated string
32      4     offset         Byte offset in image (uint32_t)
36      4     filesz         File size in bytes (uint32_t)
40      4     memsz          Memory size in bytes (uint32_t)
44      4     (padding)      Alignment padding
48      8     entry          Entry point address (uint64_t)
------
56 bytes total
```

**Static assertion ensures layout consistency** (`task.h:34`):
```c
_Static_assert(sizeof(task_info_t) == 56, "task_info_t layout mismatch");
```

### Boot Sector Layout

```
Offset  Size  Content
------  ----  ----------------------------------
0       ~400  Boot code
...
496     4     appinfo_offset (byte offset to task metadata)
500     4     appinfo_size (bytes)
504     4     (unused)
508     2     os_size (kernel sectors)
510     2     task_num (number of tasks)
512     2     0xAA55 (boot signature, actually at 510-511 in image)
------
512 bytes total
```

### Image File Layout (Example)

```
Byte Offset  Content                Size
-----------  -------------------    --------
0            Bootblock              512 bytes (padded)
512          Kernel                 8192 bytes (e.g.)
8704         Task "print"           2048 bytes
10752        Task "hello"           1536 bytes
12288        Task "test"            3072 bytes
15360        task_info_t array      168 bytes (3 tasks * 56)
15528        Padding                8 bytes (to 15536, next sector boundary)
-----------
15536 bytes total (31 sectors)
```

---

## Developer Reference

### Building with Shared Headers

**Makefile change** at `Makefile:162`:
```makefile
$(ELF_CREATEIMAGE): $(SRC_CREATEIMAGE)
    $(HOST_CC) $(SRC_CREATEIMAGE) -DBUILD_ON_HOST -Iinclude -o $@ -ggdb -Wall
```

**Why `-DBUILD_ON_HOST`?**
- Allows `task.h` to conditionally include `<stdint.h>` (host) vs `<type.h>` (kernel)
- Single source of truth for `task_info_t` structure
- Prevents layout mismatches between builder and kernel

### Debugging Tips

1. **Inspect image layout**:
   ```bash
   make image
   hexdump -C build/image | head -40  # View boot sector
   hexdump -C build/image | tail -40  # View metadata table
   ```

2. **Check boot sector metadata**:
   ```bash
   # Extract appinfo_offset (bytes 496-499, little-endian)
   hexdump -s 496 -n 4 -e '1/4 "%u\n"' build/image

   # Extract task_num (bytes 510-511)
   hexdump -s 510 -n 2 -e '1/2 "%u\n"' build/image
   ```

3. **Verify task_info_t array**:
   ```bash
   # If appinfo_offset = 15360, dump task metadata:
   hexdump -s 15360 -n 168 -C build/image
   ```

4. **GDB debugging**:
   ```bash
   make debug          # Terminal 1: Start QEMU with -s -S
   make gdb            # Terminal 2: Connect GDB

   (gdb) b load_task_img
   (gdb) c
   (gdb) p tasks[0]
   (gdb) p/x *info
   ```

### Common Issues

**Issue**: Task not found by name
- **Check**: `tasks[i].name` is NULL-terminated
- **Fix**: `strncpy` in `createimage.c:149` ensures name[31] = '\0'

**Issue**: BSS section not zeroed
- **Symptom**: Random values in global variables
- **Check**: `memsz > filesz` calculation in `createimage.c:153`
- **Fix**: Ensure `memset` in `loader.c:51` uses correct size

**Issue**: Instruction cache coherency
- **Symptom**: Executing stale code or data as instructions
- **Fix**: Always issue `fence.i` at `loader.c:55` after loading code

**Issue**: Sector misalignment
- **Symptom**: SD read errors or corrupted data
- **Check**: Bounce buffer usage in `loader.c:28`
- **Fix**: Never pass non-sector-aligned addresses to bios_sd_read

### Performance Characteristics

- **Image size reduction**: ~50% compared to fixed 15-sector padding per task
- **Metadata overhead**: 56 bytes per task + 16 bytes in boot sector
- **Load time**: Proportional to actual task size, not padded size
- **Memory usage**: Bounce buffer = 512 bytes (one sector)

### Future Extensions

1. **Task priorities**: Add priority field to task_info_t
2. **Version tracking**: Add version/hash for task integrity
3. **Compression**: Store compressed tasks, decompress on load
4. **Lazy loading**: Load only code sections initially, data on demand
5. **Task dependencies**: Add dependency graph for linked tasks

---

## Summary

Task 4 implements a production-quality bootable image format with:
- **Compact packing**: No wasted space between tasks
- **Flexible metadata**: Extensible task_info_t structure
- **Robust loading**: Handles arbitrary sector alignment
- **User-friendly**: Name-based task selection
- **Maintainable**: Shared headers prevent layout mismatches

The implementation demonstrates key OS concepts:
- **Two-stage boot**: Bootloader → Kernel → User tasks
- **Metadata management**: Indirection tables for dynamic content
- **Memory safety**: Bounce buffers, bounds checking, BSS zeroing
- **Cache coherency**: Instruction fences after code loading
- **Cross-compilation**: Host tools vs target runtime
