# Project 6

## Task 1: Realization of a physical file system

### 1. File System Design

In my design, file system start at hard disk offset 0x00100000 (512MiB) and has a total of 0x00100000 sectors (512MiB).
The physical layout of my file system is as follows (defined in `include/os/fs.h`):

- sector            0: SuperBlock
- sector            1: Inode Map
- sector   2~257(256): Sector Map (Index a total of 1Mi sectors)
- sector 258~769(512): Inode Table (One sector contains 8 inodes, thus all 512*8 inodes match 1 Inode Map block)
- sector         770~: Data blocks

The data structure of file systems are defined as:

```C
typedef struct superblock {
    uint32_t magic;
    uint32_t start_sector;
    uint32_t total_sectors;
    uint32_t block_size;
    uint32_t inode_map_offset;
    uint32_t inode_map_sectors;
    uint32_t sector_map_offset;
    uint32_t sector_map_sectors;
    uint32_t inode_table_offset;
    uint32_t inode_table_sectors;
    uint32_t data_block_offset;
    uint32_t data_block_sectors;
    uint32_t inode_entry_size;
    uint32_t dentry_size;
    uint32_t max_inodes;
    uint32_t max_blocks;
    uint8_t  reserved[512 - 16 * sizeof(uint32_t)];
} superblock_t;
```

```C
typedef struct inode { // 64B
    uint32_t ino;
    uint32_t type;
    uint32_t size;
    uint32_t nlink;
    uint32_t block_cnt;
    uint32_t direct[FS_NUM_DIRECT];
    uint32_t indirect;
    uint32_t double_indirect;
    uint32_t ctime;
    uint32_t mtime;
} inode_t;
```

```C
typedef struct dentry {
    uint32_t ino;
    uint16_t type;
    uint16_t name_len;
    char name[FS_MAX_NAME_LEN];
} dentry_t;
```

### 2. File System Integration with current OS

#### Implement handlers inside `fs.c`

- `fs_init`: Try to load the FS to memory, if fails, calls `do_mkfs` to create one.
- `do_mkfs`: Make file system. Initialize fs metadata, create root dir and write fs to disk, then set the working dir of current process to root.
- `do_statfs`: Print file system sector usage info
- `do_cd`: Change working dir of current process. Supports both relative and abs path
- `do_mkdir`: Create a directory under current dir.
- `do_rmdir`: Remove a directory and release resources (Doesn't support recursive deletion).
- `do_ls`: List current dir (doesn't support -l option for now)

#### Initialization

During boot, the main core calls `fs_init()` to try to initialize a file systems. This function tries to load file system
metadata from superblock, and calls `do_mkfs()` on fail. Signal of whether a valid file system is in use is preserved inside
a static variable in `kernel/fs/fs.c`

#### Process management

A new `cwd_ino` field is added to PCB blocks (`include/os/sched.h`) to track the working dir of each process. Is is
initialized to `FS_ROOT_INO` on create and is inherited during exec.

## Task 2: File Operations

- Each PCB now embeds a `fdesc_t fds[NUM_FDESCS]` table. 

```C
typedef struct fdesc {
    int used;
    int flags;  // Open mode (read-only, write-only, read/write)
    uint32_t ino;  // inode number
    uint32_t offset;  // record cursor in file
} fdesc_t;
```
- Data blocks use a mix of seven direct pointers plus single- and double-indirect tables.
This gives every inode `FS_MAX_FILE_BLOCKS = 7 + 1024 + 1024^2` addressable blocks (over 4GiB).
New helpers `fs_inode_ensure_block`, `fs_inode_release_block`, `fs_file_read`, and `fs_file_write`
translate logical offsets, lazily allocate blocks, support holes, and copy buffers with
`copy_{from,to}_user`. Sparse areas never allocate storage and transparently read back as zeros.

- Large seeks are supported through the new `do_lseek`/`sys_lseek` pair. User programs can position
their descriptor offsets relative to `SEEK_SET`, `SEEK_CUR`, or `SEEK_END`, which allows the big-file
test to jump to the tail of a 128MB file without writing the whole middle portion.
Metadata/bitmaps are flushed right after writes so power loss does not corrupt the filesystem.

- `do_open` resolves the path relative to the caller’s `cwd_ino`.
    - Opening in a write-capable mode will create the file if it does not exist (and insert a dentry into the parent directory);
    - opening read-only requires the file to be present. Reads and writes advance the descriptor offset automatically.

- The user shell now exposes `touch` and `cat`.
    - `touch <file>` simply opens the file read/write and closes it to force creation. 
    - `cat <file>` streams the contents to stdout via repeated `sys_read` calls.

## Task 3: A-core additions - Big file support

- The filesystem can now handle large files (≥128MB) thanks to indirect addressing and sparse writes.
  Directories can grow past the earlier eight-direct-block ceiling because they reuse the same helper.
- Added `test/test_project6/bigfile.c`, which performs the following steps entirely via syscalls:
    1. Create a file, write a 16B block at the head, `lseek` to `128MB - 4KiB`, and write the tail block.
    2. Reopen the file, verify the head and tail patterns, and confirm that the blocks in the middle read
       back as zeros without ever being allocated.

## Task 3: A-core additions - Other requirements

- Added `rm` command support in shell. It resolves the file path to ensure input is a existing file.
  Then removes its dentry inside parent dir and decreases hard link count.
  If hard link count reaches zero, the file's inode and data blocks will get released.

- Added `ln src dst` command support in shell. It creates a hard link from src to dst by adding a dentry
  into dst's parent folder with dst's name and src's inode. Then increases the hard link count of this inode.
