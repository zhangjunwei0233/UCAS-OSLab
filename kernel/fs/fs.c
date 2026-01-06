#include <os/assert_utils.h>
#include <os/fs.h>
#include <os/kernel.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/time.h>
#include <os/uaccess.h>
#include <pgtable.h>
#include <printk.h>

#define FS_MAX_PATH_LEN 128
#define INODE_BITMAP_BITS (FS_INODE_MAP_SECTORS * SECTOR_SIZE * 8u)
#define SECTOR_BITMAP_BITS (FS_SECTOR_MAP_SECTORS * SECTOR_SIZE * 8u)
#define FS_MAX_BLOCKS (FS_DATA_BLOCK_SECTORS / FS_SECTORS_PER_BLOCK)

static superblock_t superblock;
static uint8_t inode_bitmap[FS_INODE_MAP_SECTORS * SECTOR_SIZE];
static uint8_t sector_bitmap[FS_SECTOR_MAP_SECTORS * SECTOR_SIZE];
static inode_t inode_table[FS_MAX_INODES];
static int fs_ready;

/**
 * fs_strrchr - Find the last occurrence of a character in a string.
 * @str: String to inspect.
 * @ch: Character to match.
 *
 * This helper mirrors strrchr so we do not depend on libc. It scans the
 * string once and remembers the last matching position.
 *
 * Return: Pointer to the last matching character, or NULL if not found.
 */
static char *fs_strrchr(char *str, char ch)
{
    char *last = NULL;
    while (*str != '\0') {
        if (*str == ch) {
            last = str;
        }
        ++str;
    }
    if (ch == '\0') {
        return str;
    }
    return last;
}

/**
 * fs_timestamp - Fetch a coarse timestamp for inode metadata.
 *
 * Uses the global tick counter to derive a 32-bit timestamp suitable
 * for ctime/mtime bookkeeping.
 *
 * Return: Lower 32 bits of the current tick count.
 */
static inline uint32_t fs_timestamp(void)
{
    return (uint32_t)(get_ticks() & 0xffffffffu);
}

/**
 * fs_abs_sector - Convert a filesystem-relative sector to an absolute LBA.
 * @rel_sector: Sector offset counted from the filesystem start.
 *
 * Return: Absolute sector number on the SD card.
 */
static inline uint32_t fs_abs_sector(uint32_t rel_sector)
{
    return (uint32_t)FS_START_SECTOR + rel_sector;
}

/**
 * fs_sd_io - Wrapper around BIOS SD I/O routines.
 * @write: Non-zero for write, zero for read.
 * @rel_sector: Filesystem-relative start sector.
 * @nsec: Number of sectors to transfer.
 * @buf: Kernel virtual buffer.
 *
 * The helper takes care of translating to a physical address and
 * absolute sector number before forwarding to bios_sd_{read,write}.
 *
 * Return: 0 on success or a BIOS error code on failure.
 */
static int fs_sd_io(int write, uint32_t rel_sector, uint32_t nsec, void *buf)
{
    KERNEL_ASSERT(nsec > 0);
    uintptr_t pa = kva2pa((uintptr_t)buf);
    uint32_t abs_sector = fs_abs_sector(rel_sector);
    if (write) {
        return bios_sd_write((unsigned)pa, nsec, abs_sector);
    }
    return bios_sd_read((unsigned)pa, nsec, abs_sector);
}

/**
 * fs_flush_super - Persist the superblock to disk.
 */
static void fs_flush_super(void)
{
    KERNEL_ASSERT(fs_sd_io(1, FS_SUPERBLOCK_OFFSET, FS_SUPERBLOCK_SECTORS,
                           &superblock) == 0);
}

/**
 * fs_flush_inode_bitmap - Persist inode allocation bitmap to disk.
 */
static void fs_flush_inode_bitmap(void)
{
    KERNEL_ASSERT(fs_sd_io(1, FS_INODE_MAP_OFFSET, FS_INODE_MAP_SECTORS,
                           inode_bitmap) == 0);
}

/**
 * fs_flush_sector_bitmap - Persist data block bitmap to disk.
 */
static void fs_flush_sector_bitmap(void)
{
    KERNEL_ASSERT(fs_sd_io(1, FS_SECTOR_MAP_OFFSET, FS_SECTOR_MAP_SECTORS,
                           sector_bitmap) == 0);
}

/**
 * fs_flush_inode_table - Persist the entire inode table to disk.
 */
static void fs_flush_inode_table(void)
{
    KERNEL_ASSERT(fs_sd_io(1, FS_INODE_TABLE_OFFSET, FS_INODE_TABLE_SECTORS,
                           inode_table) == 0);
}

/**
 * bitmap_mark - Set or clear a bit in a bitmap.
 * @bm: Bitmap pointer.
 * @idx: Bit index.
 * @used: Non-zero sets the bit, zero clears it.
 */
static inline void bitmap_mark(uint8_t *bm, uint32_t idx, int used)
{
    uint32_t byte = idx >> 3;
    uint32_t bit = idx & 7u;
    if (used) {
        bm[byte] |= (1u << bit);
    } else {
        bm[byte] &= ~(1u << bit);
    }
}

/**
 * bitmap_test - Test a bit in a bitmap.
 * @bm: Bitmap pointer.
 * @idx: Bit index.
 *
 * Return: 1 if bit set, 0 otherwise.
 */
static inline int bitmap_test(const uint8_t *bm, uint32_t idx)
{
    uint32_t byte = idx >> 3;
    uint32_t bit = idx & 7u;
    return (bm[byte] >> bit) & 1u;
}

/**
 * bitmap_count_bits - Count marked bits in a bitmap region.
 * @bm: Bitmap pointer.
 * @bits: Number of bits to consider.
 *
 * Return: Number of set bits in the first @bits positions.
 */
static uint32_t bitmap_count_bits(const uint8_t *bm, uint32_t bits)
{
    uint32_t bytes = (bits + 7u) / 8u;
    uint32_t used = 0;
    for (uint32_t i = 0; i < bytes; ++i) {
        uint8_t v = bm[i];
        while (v != 0) {
            v &= (uint8_t)(v - 1);
            ++used;
        }
    }
    return used;
}

/**
 * fs_inode_used - Check whether an inode slot is allocated.
 * @ino: Inode number to test.
 *
 * Return: 1 if allocated, 0 otherwise.
 */
static inline int fs_inode_used(uint32_t ino)
{
    if (ino >= FS_MAX_INODES) {
        return 0;
    }
    return bitmap_test(inode_bitmap, ino);
}

/**
 * fs_mark_sector_range - Mark a contiguous region in the sector bitmap.
 * @rel_sector: Starting sector relative to filesystem base.
 * @nsec: Number of sectors.
 * @used: Non-zero to allocate, zero to free.
 */
static void fs_mark_sector_range(uint32_t rel_sector, uint32_t nsec, int used)
{
    KERNEL_ASSERT(rel_sector + nsec <= FS_TOTAL_SECTORS);
    for (uint32_t i = 0; i < nsec; ++i) {
        bitmap_mark(sector_bitmap, rel_sector + i, used);
    }
}

/**
 * fs_alloc_inode - Reserve a free inode slot.
 *
 * Return: Newly allocated inode number, or -1 if exhausted.
 */
static int fs_alloc_inode(void)
{
    for (uint32_t i = 0; i < FS_MAX_INODES; ++i) {
        if (!bitmap_test(inode_bitmap, i)) {
            bitmap_mark(inode_bitmap, i, 1);
            memset(&inode_table[i], 0, sizeof(inode_t));
            inode_table[i].ino = i;
            return (int)i;
        }
    }
    return -1;
}

/**
 * fs_free_inode - Release an inode slot.
 * @ino: Inode number to free.
 */
static void fs_free_inode(uint32_t ino)
{
    if (ino >= FS_MAX_INODES) {
        return;
    }
    bitmap_mark(inode_bitmap, ino, 0);
    memset(&inode_table[ino], 0, sizeof(inode_t));
}

/**
 * fs_alloc_block - Reserve a data block.
 *
 * Return: Block index or -1 when no blocks remain.
 */
static int fs_alloc_block(void)
{
    for (uint32_t block = 0; block < FS_MAX_BLOCKS; ++block) {
        uint32_t rel_sector = FS_DATA_BLOCK_OFFSET + block * FS_SECTORS_PER_BLOCK;
        if (!bitmap_test(sector_bitmap, rel_sector)) {
            fs_mark_sector_range(rel_sector, FS_SECTORS_PER_BLOCK, 1);
            return (int)block;
        }
    }
    return -1;
}

/**
 * fs_free_block - Release a data block.
 * @block_no: Block index relative to data area.
 */
static void fs_free_block(uint32_t block_no)
{
    if (block_no >= FS_MAX_BLOCKS) {
        return;
    }
    uint32_t rel_sector = FS_DATA_BLOCK_OFFSET + block_no * FS_SECTORS_PER_BLOCK;
    fs_mark_sector_range(rel_sector, FS_SECTORS_PER_BLOCK, 0);
}

/**
 * fs_read_block - Read a filesystem block into memory.
 * @block_no: Data block index.
 * @buf: Destination buffer.
 *
 * Return: 0 on success, -1 on invalid block or BIOS error code.
 */
static int fs_read_block(uint32_t block_no, void *buf)
{
    if (block_no >= FS_MAX_BLOCKS) {
        return -1;
    }
    uint32_t rel_sector = FS_DATA_BLOCK_OFFSET + block_no * FS_SECTORS_PER_BLOCK;
    return fs_sd_io(0, rel_sector, FS_SECTORS_PER_BLOCK, buf);
}

/**
 * fs_write_block - Write a filesystem block from memory.
 * @block_no: Data block index.
 * @buf: Source buffer.
 *
 * Return: 0 on success, -1 on invalid block or BIOS error.
 */
static int fs_write_block(uint32_t block_no, void *buf)
{
    if (block_no >= FS_MAX_BLOCKS) {
        return -1;
    }
    uint32_t rel_sector = FS_DATA_BLOCK_OFFSET + block_no * FS_SECTORS_PER_BLOCK;
    return fs_sd_io(1, rel_sector, FS_SECTORS_PER_BLOCK, buf);
}

/**
 * fs_inode_get_block - Translate a block index within an inode.
 * @inode: Inode describing the file/directory.
 * @block_idx: Logical block index.
 * @block_no: Output physical block number.
 *
 * Return: 0 on success, -1 if the index is out of range.
 */
static int fs_inode_get_block(const inode_t *inode, uint32_t block_idx, uint32_t *block_no)
{
    if (inode == NULL || block_no == NULL) {
        return -1;
    }
    if (block_idx >= inode->block_cnt) {
        return -1;
    }
    if (block_idx >= FS_MAX_FILE_BLOCKS) {
        return -1;
    }
    *block_no = inode->direct[block_idx];
    return 0;
}

/**
 * fs_zero_block - Clear a filesystem block on disk.
 * @block_no: Data block index.
 *
 * Return: 0 on success, -1 when the block index is invalid or I/O fails.
 */
static int fs_zero_block(uint32_t block_no)
{
    uint8_t block[FS_BLOCK_SIZE];
    memset(block, 0, sizeof(block));
    return fs_write_block(block_no, block);
}

/**
 * fs_inode_ensure_block - Make sure a logical block exists for writes.
 * @inode: Target inode.
 * @block_idx: Logical block index to ensure.
 * @block_no: Output physical block number.
 * @allocated: Optional output flag when new blocks are allocated.
 *
 * The helper may expand @inode by allocating new direct blocks (zeroed on
 * disk) so that @block_idx becomes addressable.
 *
 * Return: 0 when the block is ready, -1 when the request cannot be honored.
 */
static int fs_inode_ensure_block(inode_t *inode, uint32_t block_idx,
                                 uint32_t *block_no, int *allocated)
{
    if (inode == NULL || block_no == NULL) {
        return -1;
    }
    if (block_idx >= FS_MAX_FILE_BLOCKS) {
        return -1;
    }
    int newly = 0;
    while (inode->block_cnt <= block_idx) {
        int new_block = fs_alloc_block();
        if (new_block < 0) {
            return -1;
        }
        inode->direct[inode->block_cnt++] = (uint32_t)new_block;
        if (fs_zero_block((uint32_t)new_block) != 0) {
            return -1;
        }
        newly = 1;
    }
    if (allocated != NULL && newly) {
        *allocated = 1;
    }
    *block_no = inode->direct[block_idx];
    return 0;
}

/**
 * fs_fd_alloc - Obtain a free descriptor slot for a PCB.
 * @task: Target process.
 * @fd_out: Returned descriptor index.
 *
 * Return: Pointer to descriptor on success, NULL on exhaustion.
 */
static fdesc_t *fs_fd_alloc(pcb_t *task, int *fd_out)
{
    if (task == NULL || fd_out == NULL) {
        return NULL;
    }
    for (int i = 0; i < NUM_FDESCS; ++i) {
        if (!task->fds[i].used) {
            task->fds[i].used = 1;
            task->fds[i].flags = 0;
            task->fds[i].ino = 0;
            task->fds[i].offset = 0;
            *fd_out = i;
            return &task->fds[i];
        }
    }
    return NULL;
}

/**
 * fs_fd_get - Locate a descriptor entry.
 * @task: Process that owns the descriptor.
 * @fd: Descriptor index.
 *
 * Return: Descriptor pointer or NULL on invalid input.
 */
static fdesc_t *fs_fd_get(pcb_t *task, int fd)
{
    if (task == NULL || fd < 0 || fd >= NUM_FDESCS) {
        return NULL;
    }
    if (!task->fds[fd].used) {
        return NULL;
    }
    return &task->fds[fd];
}

/**
 * fs_fd_release - Free a descriptor slot.
 * @task: Owning PCB.
 * @fd: Descriptor index.
 */
static void fs_fd_release(pcb_t *task, int fd)
{
    if (task == NULL || fd < 0 || fd >= NUM_FDESCS) {
        return;
    }
    memset(&task->fds[fd], 0, sizeof(fdesc_t));
}

/**
 * fs_file_read - Copy data from an inode into user memory.
 * @inode: File inode.
 * @offset: Starting offset inside the file.
 * @buff: User buffer.
 * @length: Requested bytes.
 *
 * Return: Bytes copied on success, -1 on fault or I/O failure.
 */
static int fs_file_read(inode_t *inode, uint32_t offset, char *buff,
                        uint32_t length)
{
    if (inode == NULL || buff == NULL) {
        return -1;
    }
    if (offset >= inode->size || length == 0) {
        return 0;
    }

    // Compute copy length
    uint32_t remaining = inode->size - offset;
    if (remaining > length) {
        remaining = length;
    }

    // Copy block from disk to user
    uint32_t copied = 0;
    uint8_t block[FS_BLOCK_SIZE];
    while (copied < remaining) {
        uint32_t abs_off = offset + copied;
        uint32_t block_idx = abs_off / FS_BLOCK_SIZE;
        uint32_t block_off = abs_off % FS_BLOCK_SIZE;
        uint32_t chunk = remaining - copied;
        if (chunk > FS_BLOCK_SIZE - block_off) {
            chunk = FS_BLOCK_SIZE - block_off;
        }
        uint32_t block_no;
        if (fs_inode_get_block(inode, block_idx, &block_no) != 0) {
            return -1;
        }
        if (fs_read_block(block_no, block) != 0) {
            return -1;
        }
        if (copy_to_user(buff + copied, block + block_off, chunk) != 0) {
            return -1;
        }
        copied += chunk;
    }
    return (int)copied;
}

/**
 * fs_file_write - Write user data into an inode.
 * @inode: File inode.
 * @offset: Starting offset in bytes.
 * @buff: User buffer.
 * @length: Requested byte count.
 * @new_blocks: Optional flag set when new blocks were allocated.
 *
 * Return: Bytes written on success, -1 on error (state rolled back).
 */
static int fs_file_write(inode_t *inode, uint32_t offset, const char *buff,
                         uint32_t length, int *new_blocks)
{
    if (inode == NULL || buff == NULL) {
        return -1;
    }
    if (length == 0) {
        if (new_blocks != NULL) {
            *new_blocks = 0;
        }
        return 0;
    }

    uint32_t orig_blocks = inode->block_cnt;
    uint32_t orig_size = inode->size;

    uint32_t written = 0;
    int allocated_blocks = 0;
    uint8_t block[FS_BLOCK_SIZE];
    while (written < length) {
        uint32_t abs_off = offset + written;
        uint32_t block_idx = abs_off / FS_BLOCK_SIZE;
        uint32_t block_off = abs_off % FS_BLOCK_SIZE;
        uint32_t chunk = length - written;
        if (chunk > FS_BLOCK_SIZE - block_off) {
            chunk = FS_BLOCK_SIZE - block_off;
        }
        uint32_t block_no;
        int allocated = 0;
        if (fs_inode_ensure_block(inode, block_idx, &block_no, &allocated) != 0) {
            goto fail;
        }
        if (allocated) {
            memset(block, 0, sizeof(block));
        } else if (fs_read_block(block_no, block) != 0) {
            goto fail;
        }
        if (copy_from_user(block + block_off, buff + written, chunk) != 0) {
            goto fail;
        }
        if (fs_write_block(block_no, block) != 0) {
            goto fail;
        }
        written += chunk;
        if (allocated) {
            allocated_blocks = 1;
        }
    }

    uint32_t new_end = offset + written;
    if (new_end > inode->size) {
        inode->size = new_end;
    }
    inode->mtime = fs_timestamp();

    if (new_blocks != NULL) {
        *new_blocks = allocated_blocks;
    }
    return (int)written;

fail:
    // Free the newly allocated blocks and return
    for (uint32_t i = orig_blocks; i < inode->block_cnt; ++i) {
        uint32_t blk = inode->direct[i];
        if (blk != 0) {
            fs_free_block(blk);
            inode->direct[i] = 0;
        }
    }
    inode->block_cnt = orig_blocks;
    inode->size = orig_size;
    if (new_blocks != NULL) {
        *new_blocks = 0;
    }
    return -1;
}

/**
 * fs_dir_lookup - Search a directory for a name.
 * @dir: Directory inode.
 * @name: Entry name to find.
 * @result: Optional dentry output.
 * @out_block_idx: Optional block index output.
 * @out_entry_idx: Optional entry slot output.
 *
 * Return: 0 if found or -1 otherwise.
 */
static int fs_dir_lookup(inode_t *dir, const char *name, dentry_t *result,
                         uint32_t *out_block_idx, uint32_t *out_entry_idx)
{
    if (dir == NULL || name == NULL) {
        return -1;
    }
    if (dir->type != FS_TYPE_DIR) {
        return -1;
    }
    uint8_t block[FS_BLOCK_SIZE];
    size_t name_len = strlen(name);
    for (uint32_t b = 0; b < dir->block_cnt; ++b) {
        uint32_t block_no;
        if (fs_inode_get_block(dir, b, &block_no) != 0) {
            return -1;
        }
        if (fs_read_block(block_no, block) != 0) {
            return -1;
        }
        dentry_t *entries = (dentry_t *)block;
        for (uint32_t e = 0; e < FS_MAX_DENTRIES_PER_BLOCK; ++e) {
            if (entries[e].type == FS_TYPE_NONE) {
                continue;
            }
            if (entries[e].name_len != name_len) {
                continue;
            }
            entries[e].name[FS_MAX_NAME_LEN - 1] = '\0';
            if (strncmp(entries[e].name, name, FS_MAX_NAME_LEN) == 0) {
                if (result != NULL) {
                    *result = entries[e];
                }
                if (out_block_idx != NULL) {
                    *out_block_idx = b;
                }
                if (out_entry_idx != NULL) {
                    *out_entry_idx = e;
                }
                return 0;
            }
        }
    }
    return -1;
}

/**
 * fs_set_dentry - Populate a directory entry structure.
 * @entry: Entry to fill.
 * @ino: Target inode number.
 * @name: Entry name.
 * @type: Entry type.
 */
static void fs_set_dentry(dentry_t *entry, uint32_t ino, const char *name,
                          fs_ftype_t type)
{
    entry->ino = ino;
    entry->type = type;
    entry->name_len = (uint16_t)strlen(name);
    memset(entry->name, 0, FS_MAX_NAME_LEN);
    strncpy(entry->name, name, FS_MAX_NAME_LEN - 1);
}

/**
 * fs_dir_add_entry - Append a new entry into a directory.
 * @dir: Directory inode.
 * @name: Entry name.
 * @ino: Target inode number.
 * @type: Entry type.
 *
 * Return: 0 on success or -1 on failure (no space, duplicate, etc.).
 */
static int fs_dir_add_entry(inode_t *dir, const char *name, uint32_t ino,
                            fs_ftype_t type)
{
    uint8_t block[FS_BLOCK_SIZE];
    size_t name_len = strlen(name);
    if (name_len == 0 || name_len >= FS_MAX_NAME_LEN) {
        return -1;
    }
    for (uint32_t b = 0; b <= dir->block_cnt; ++b) {
        if (b == dir->block_cnt) {
            if (dir->block_cnt >= FS_MAX_FILE_BLOCKS) {
                return -1;
            }
            int new_block = fs_alloc_block();
            if (new_block < 0) {
                return -1;
            }
            dir->direct[b] = (uint32_t)new_block;
            dir->block_cnt++;
            dir->size = dir->block_cnt * FS_BLOCK_SIZE;
            memset(block, 0, sizeof(block));
            if (fs_write_block((uint32_t)new_block, block) != 0) {
                return -1;
            }
        }
        uint32_t block_no = dir->direct[b];
        if (fs_read_block(block_no, block) != 0) {
            return -1;
        }
        dentry_t *entries = (dentry_t *)block;
        for (uint32_t e = 0; e < FS_MAX_DENTRIES_PER_BLOCK; ++e) {
            if (entries[e].type == FS_TYPE_NONE) {
                fs_set_dentry(&entries[e], ino, name, type);
                if (fs_write_block(block_no, block) != 0) {
                    return -1;
                }
                dir->mtime = fs_timestamp();
                return 0;
            }
        }
    }
    return -1;
}

/**
 * fs_dir_remove_entry - Clear a directory slot.
 * @dir: Directory inode.
 * @block_idx: Block that contains the entry.
 * @entry_idx: Entry index inside the block.
 *
 * Return: 0 on success, -1 on I/O error.
 */
static int fs_dir_remove_entry(inode_t *dir, uint32_t block_idx, uint32_t entry_idx)
{
    uint8_t block[FS_BLOCK_SIZE];
    uint32_t block_no;
    if (fs_inode_get_block(dir, block_idx, &block_no) != 0) {
        return -1;
    }
    if (fs_read_block(block_no, block) != 0) {
        return -1;
    }
    dentry_t *entries = (dentry_t *)block;
    memset(&entries[entry_idx], 0, sizeof(dentry_t));
    if (fs_write_block(block_no, block) != 0) {
        return -1;
    }
    dir->mtime = fs_timestamp();
    return 0;
}

/**
 * fs_dir_init_block - Initialize a fresh directory block.
 * @block_no: Data block number.
 * @self_ino: Inode number of the new directory.
 * @parent_ino: Inode number of the parent directory.
 *
 * Return: 0 on success, -1 on I/O error.
 */
static int fs_dir_init_block(uint32_t block_no, uint32_t self_ino, uint32_t parent_ino)
{
    uint8_t block[FS_BLOCK_SIZE];
    memset(block, 0, sizeof(block));
    dentry_t *entries = (dentry_t *)block;
    fs_set_dentry(&entries[0], self_ino, ".", FS_TYPE_DIR);
    fs_set_dentry(&entries[1], parent_ino, "..", FS_TYPE_DIR);
    return fs_write_block(block_no, block);
}

/**
 * fs_dir_is_empty - Check whether a directory only contains '.' and '..'.
 * @dir: Directory inode.
 *
 * Return: 1 if empty, 0 if other entries exist, -1 on error.
 */
static int fs_dir_is_empty(inode_t *dir)
{
    if (dir == NULL || dir->type != FS_TYPE_DIR) {
        return -1;
    }
    uint8_t block[FS_BLOCK_SIZE];
    for (uint32_t b = 0; b < dir->block_cnt; ++b) {
        uint32_t block_no;
        if (fs_inode_get_block(dir, b, &block_no) != 0) {
            return -1;
        }
        if (fs_read_block(block_no, block) != 0) {
            return -1;
        }
        dentry_t *entries = (dentry_t *)block;
        for (uint32_t e = 0; e < FS_MAX_DENTRIES_PER_BLOCK; ++e) {
            if (entries[e].type == FS_TYPE_NONE) {
                continue;
            }
            entries[e].name[FS_MAX_NAME_LEN - 1] = '\0';
            if (strcmp(entries[e].name, ".") == 0 || strcmp(entries[e].name, "..") == 0) {
                continue;
            }
            return 0;
        }
    }
    return 1;
}

/**
 * fs_load_metadata - Read superblock and bitmaps from disk.
 *
 * Return: 0 on success, -1 if the magic mismatches or I/O fails.
 */
static int fs_load_metadata(void)
{
    if (fs_sd_io(0, FS_SUPERBLOCK_OFFSET, FS_SUPERBLOCK_SECTORS,
                 &superblock) != 0) {
        return -1;
    }
    if (superblock.magic != SUPERBLOCK_MAGIC) {
        return -1;
    }
    KERNEL_ASSERT(superblock.max_inodes == FS_MAX_INODES);
    KERNEL_ASSERT(superblock.block_size == FS_BLOCK_SIZE);
    KERNEL_ASSERT(superblock.inode_entry_size == sizeof(inode_t));
    if (fs_sd_io(0, FS_INODE_MAP_OFFSET, FS_INODE_MAP_SECTORS,
                 inode_bitmap) != 0) {
        return -1;
    }
    if (fs_sd_io(0, FS_SECTOR_MAP_OFFSET, FS_SECTOR_MAP_SECTORS,
                 sector_bitmap) != 0) {
        return -1;
    }
    if (fs_sd_io(0, FS_INODE_TABLE_OFFSET, FS_INODE_TABLE_SECTORS,
                 inode_table) != 0) {
        return -1;
    }
    return 0;
}

/**
 * fs_setup_superblock - Populate the in-memory superblock with constants.
 */
static void fs_setup_superblock(void)
{
    memset(&superblock, 0, sizeof(superblock));
    superblock.magic = SUPERBLOCK_MAGIC;
    superblock.start_sector = FS_START_SECTOR;
    superblock.total_sectors = FS_TOTAL_SECTORS;
    superblock.block_size = FS_BLOCK_SIZE;
    superblock.inode_map_offset = FS_INODE_MAP_OFFSET;
    superblock.inode_map_sectors = FS_INODE_MAP_SECTORS;
    superblock.sector_map_offset = FS_SECTOR_MAP_OFFSET;
    superblock.sector_map_sectors = FS_SECTOR_MAP_SECTORS;
    superblock.inode_table_offset = FS_INODE_TABLE_OFFSET;
    superblock.inode_table_sectors = FS_INODE_TABLE_SECTORS;
    superblock.data_block_offset = FS_DATA_BLOCK_OFFSET;
    superblock.data_block_sectors = FS_DATA_BLOCK_SECTORS;
    superblock.inode_entry_size = sizeof(inode_t);
    superblock.dentry_size = sizeof(dentry_t);
    superblock.max_inodes = FS_MAX_INODES;
    superblock.max_blocks = FS_MAX_BLOCKS;
}

/**
 * fs_mark_metadata_sectors - Reserve the metadata region inside the sector map.
 */
static void fs_mark_metadata_sectors(void)
{
    uint32_t meta_sectors = FS_DATA_BLOCK_OFFSET;
    fs_mark_sector_range(0, meta_sectors, 1);
}

void fs_init(void)
{
    fs_ready = 0;
    if (fs_load_metadata() != 0) {  // Try to load fs to memory
        printk("[FS] No valid filesystem, running mkfs...\n");
        do_mkfs();
        return;
    }
    fs_ready = 1;
}

/**
 * fs_copy_path - Copy a user path into kernel space.
 * @user_path: User pointer (can be NULL).
 * @kpath: Destination buffer.
 * @buflen: Destination buffer length.
 *
 * Return: 0 on success, -1 on copy fault.
 */
static int fs_copy_path(char *user_path, char *kpath, size_t buflen)
{
    if (user_path == NULL) {
        kpath[0] = '\0';
        return 0;
    }
    if (copy_user_string(user_path, kpath, buflen) != 0) {
        return -1;
    }
    return 0;
}

/**
 * fs_lookup_path - Resolve a path relative to a starting directory.
 * @start_ino: Starting inode number.
 * @path: Path string (absolute or relative).
 * @out: Resulting inode pointer.
 *
 * Return: 0 when the inode is found, -1 otherwise.
 */
static int fs_lookup_path(uint32_t start_ino, const char *path, inode_t **out)
{
    if (!fs_ready) {
        return -1;
    }
    if (path == NULL) {
        if (!fs_inode_used(start_ino)) {
            return -1;
        }
        *out = &inode_table[start_ino];
        return 0;
    }
    uint32_t current = start_ino;
    const char *p = path;
    if (*p == '/') {
        current = FS_ROOT_INO;
        while (*p == '/') {
            ++p;
        }
        if (*p == '\0') {
            *out = &inode_table[FS_ROOT_INO];
            return 0;
        }
    }
    char component[FS_MAX_NAME_LEN];
    while (*p != '\0') {
        while (*p == '/') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        size_t len = 0;
        while (p[len] != '\0' && p[len] != '/') {
            if (len >= FS_MAX_NAME_LEN - 1) {
                return -1;
            }
            component[len] = p[len];
            ++len;
        }
        component[len] = '\0';
        p += len;
        if (strcmp(component, ".") == 0) {
            continue;
        }
        if (strcmp(component, "..") == 0) {
            inode_t *dir = &inode_table[current];
            if (dir->type != FS_TYPE_DIR) {
                return -1;
            }
            dentry_t parent;
            if (fs_dir_lookup(dir, "..", &parent, NULL, NULL) != 0) {
                return -1;
            }
            current = parent.ino;
            continue;
        }
        inode_t *dir = &inode_table[current];
        if (dir->type != FS_TYPE_DIR) {
            return -1;
        }
        dentry_t target;
        if (fs_dir_lookup(dir, component, &target, NULL, NULL) != 0) {
            return -1;
        }
        current = target.ino;
    }
    if (!fs_inode_used(current)) {
        return -1;
    }
    *out = &inode_table[current];
    return 0;
}

/**
 * fs_resolve_parent - Split a path into parent directory and leaf.
 * @path: Path buffer (modified in place).
 * @parent_out: Output parent inode pointer.
 * @leaf_name: Output name buffer.
 * @start_ino: Starting inode for relative paths.
 *
 * Return: 0 on success or -1 on invalid path.
 */
static int fs_resolve_parent(char *path, inode_t **parent_out,
                             char *leaf_name, uint32_t start_ino)
{
    if (path == NULL || leaf_name == NULL || parent_out == NULL) {
        return -1;
    }
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') {
        path[--len] = '\0';
    }
    if (len == 0) {
        return -1;
    }
    int absolute = (path[0] == '/');
    uint32_t base = absolute ? FS_ROOT_INO : start_ino;
    char *last_slash = fs_strrchr(path, '/');
    if (last_slash == NULL) {
        if (strlen(path) == 0 || strlen(path) >= FS_MAX_NAME_LEN) {
            return -1;
        }
        strcpy(leaf_name, path);
        return fs_lookup_path(base, "", parent_out);
    }
    char *leaf = last_slash + 1;
    if (leaf[0] == '\0' || strlen(leaf) >= FS_MAX_NAME_LEN) {
        return -1;
    }
    if (strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0) {
        return -1;
    }
    strcpy(leaf_name, leaf);
    if (last_slash == path && path[0] == '/') {
        *last_slash = '\0';
        return fs_lookup_path(FS_ROOT_INO, "", parent_out);
    }
    *last_slash = '\0';
    return fs_lookup_path(base, path, parent_out);
}

int do_mkfs(void)
{
    printk("[FS] Start initialize filesystem!\n");
    fs_setup_superblock();
    memset(inode_bitmap, 0, sizeof(inode_bitmap));
    memset(sector_bitmap, 0, sizeof(sector_bitmap));
    memset(inode_table, 0, sizeof(inode_table));
    fs_mark_metadata_sectors();  // Mark meta data sectors in use

    // Make root dir
    // Allocate and setup inode for root dir
    int root_ino = fs_alloc_inode();
    KERNEL_ASSERT(root_ino == FS_ROOT_INO);
    inode_t *root = &inode_table[root_ino];
    root->type = FS_TYPE_DIR;
    root->size = FS_BLOCK_SIZE;
    root->nlink = 2;
    root->block_cnt = 1;
    root->ctime = root->mtime = fs_timestamp();
    // Allocate and setup data block for root dir
    int root_block = fs_alloc_block();
    KERNEL_ASSERT(root_block == 0);
    root->direct[0] = (uint32_t)root_block;
    KERNEL_ASSERT(fs_dir_init_block(root->direct[0], root->ino, root->ino) == 0);

    // Write file system back to disk
    fs_flush_super();
    fs_flush_inode_bitmap();
    fs_flush_sector_bitmap();
    fs_flush_inode_table();

    printk("[FS] Setting superblock...\n");
    printk("  magic: 0x%08x\n", superblock.magic);
    printk("  num sector: %u, start sector: %u\n",
           superblock.total_sectors, superblock.start_sector);
    printk("  inode map offset: %u (%u sectors)\n", superblock.inode_map_offset,
           superblock.inode_map_sectors);
    printk("  sector map offset: %u (%u sectors)\n", superblock.sector_map_offset,
           superblock.sector_map_sectors);
    printk("  inode offset: %u (%u sectors)\n", superblock.inode_table_offset,
           superblock.inode_table_sectors);
    printk("  data offset: %u (%u sectors)\n", superblock.data_block_offset,
           superblock.data_block_sectors);
    printk("  inode entry size: %uB, dir entry size: %uB\n",
           superblock.inode_entry_size, superblock.dentry_size);
    printk("[FS] Initialize filesystem finished!\n");

    fs_ready = 1;
    // Set up working dir for current running process
    if (current_running != NULL) {
        current_running->cwd_ino = FS_ROOT_INO;
    }
    return 0;
}

int do_statfs(void)
{
    if (!fs_ready) {
        printk("[FS] filesystem not ready\n");
        return -1;
    }
    uint32_t used_inodes = bitmap_count_bits(inode_bitmap, INODE_BITMAP_BITS);
    uint32_t used_sectors = bitmap_count_bits(sector_bitmap, SECTOR_BITMAP_BITS);
    printk("magic: 0x%08x\n", superblock.magic);
    printk("used sector: %u/%u, start sector: %u (0x%lx)\n",
           used_sectors, superblock.total_sectors, superblock.start_sector,
           (unsigned long)superblock.start_sector * SECTOR_SIZE);
    printk("inode map offset: %u, occupied sector: %u, used: %u/%u\n",
           superblock.inode_map_offset, superblock.inode_map_sectors,
           used_inodes, superblock.max_inodes);
    printk("sector map offset: %u, occupied sector: %u\n",
           superblock.sector_map_offset, superblock.sector_map_sectors);
    printk("inode offset: %u, occupied sector: %u\n",
           superblock.inode_table_offset, superblock.inode_table_sectors);
    printk("data offset: %u, occupied sector: %u\n",
           superblock.data_block_offset, superblock.data_block_sectors);
    printk("inode entry size: %uB, dir entry size: %uB\n",
           superblock.inode_entry_size, superblock.dentry_size);
    return 0;
}

int do_cd(char *path)
{
    char kpath[FS_MAX_PATH_LEN];
    if (fs_copy_path(path, kpath, sizeof(kpath)) != 0) {
        return -1;
    }
    inode_t *target;
    uint32_t start = current_running ? current_running->cwd_ino : FS_ROOT_INO;
    const char *query = (kpath[0] == '\0') ? "/" : kpath;
    if (fs_lookup_path(start, query, &target) != 0) { // query must exist
        return -1;
    }
    if (target->type != FS_TYPE_DIR) {  // query must be dir
        return -1;
    }
    if (current_running != NULL) {
        current_running->cwd_ino = target->ino;
    }
    return 0;
}

int do_mkdir(char *path)
{
    char kpath[FS_MAX_PATH_LEN];
    if (fs_copy_path(path, kpath, sizeof(kpath)) != 0 || kpath[0] == '\0') {
        return -1;
    }

    // Resolve input into parent dir and leaf
    inode_t *parent;
    char leaf[FS_MAX_NAME_LEN];
    uint32_t start = current_running ? current_running->cwd_ino : FS_ROOT_INO;

    // If Parent doesn't exist/is not dir, fail
    if (fs_resolve_parent(kpath, &parent, leaf, start) != 0) {
        return -1;
    }
    if (parent->type != FS_TYPE_DIR) {
        return -1;
    }

    // If dir already exits, don't create agin
    dentry_t existing;
    if (fs_dir_lookup(parent, leaf, &existing, NULL, NULL) == 0) {
        return -1;
    }

    // Allocate inode and data block for new dir
    int new_ino = fs_alloc_inode();
    if (new_ino < 0) {
        return -1;
    }
    int data_block = fs_alloc_block();
    if (data_block < 0) {
        fs_free_inode((uint32_t)new_ino);
        return -1;
    }

    // Initialize inode and data block
    inode_t *node = &inode_table[new_ino];
    node->type = FS_TYPE_DIR;
    node->size = FS_BLOCK_SIZE;
    node->nlink = 2;
    node->block_cnt = 1;
    node->direct[0] = (uint32_t)data_block;
    node->ctime = node->mtime = fs_timestamp();
    if (fs_dir_init_block(node->direct[0], node->ino, parent->ino) != 0) {
        fs_free_block((uint32_t)data_block);
        fs_free_inode((uint32_t)new_ino);
        return -1;
    }
    if (fs_dir_add_entry(parent, leaf, node->ino, FS_TYPE_DIR) != 0) {
        fs_free_block((uint32_t)data_block);
        fs_free_inode((uint32_t)new_ino);
        return -1;
    }
    parent->nlink++;
    parent->mtime = fs_timestamp();
    fs_flush_inode_bitmap();
    fs_flush_sector_bitmap();
    fs_flush_inode_table();
    return 0;
}

int do_rmdir(char *path)
{
    char kpath[FS_MAX_PATH_LEN];
    if (fs_copy_path(path, kpath, sizeof(kpath)) != 0 || kpath[0] == '\0') {
        return -1;
    }

    // Try to resolve input into parent and leaf
    inode_t *parent;
    char leaf[FS_MAX_NAME_LEN];
    uint32_t start = current_running ? current_running->cwd_ino : FS_ROOT_INO;

    // If parent does't exist/is not dir, fail
    if (fs_resolve_parent(kpath, &parent, leaf, start) != 0) {
        return -1;
    }
    if (parent->type != FS_TYPE_DIR) {
        return -1;
    }

    // If leaf doesn't exist/is not dir/is root dir, fail
    dentry_t entry;
    uint32_t block_idx, entry_idx;
    if (fs_dir_lookup(parent, leaf, &entry, &block_idx, &entry_idx) != 0) {
        return -1;
    }
    if (entry.type != FS_TYPE_DIR || entry.ino == FS_ROOT_INO) {
        return -1;
    }
    inode_t *node = &inode_table[entry.ino];
    int empty = fs_dir_is_empty(node);
    if (empty != 1) {
        return -1;
    }

    // Try to remove this entry from parent dir and free resources
    if (fs_dir_remove_entry(parent, block_idx, entry_idx) != 0) {
        return -1;
    }
    parent->nlink--;
    parent->mtime = fs_timestamp();
    for (uint32_t i = 0; i < node->block_cnt; ++i) {
        fs_free_block(node->direct[i]);
    }
    fs_free_inode(node->ino);
    fs_flush_inode_bitmap();
    fs_flush_sector_bitmap();
    fs_flush_inode_table();
    return 0;
}

int do_ls(char *path, int option)
{
    (void)option;
    char kpath[FS_MAX_PATH_LEN];
    if (path != NULL) {
        if (fs_copy_path(path, kpath, sizeof(kpath)) != 0) {
            return -1;
        }
    } else {
        kpath[0] = '\0';
    }
    uint32_t start = current_running ? current_running->cwd_ino : FS_ROOT_INO;
    const char *query = (path == NULL || kpath[0] == '\0') ? "" : kpath;
    inode_t *target;
    if (fs_lookup_path(start, query, &target) != 0) {
        return -1;
    }

    // Need spectial treatment query is empty or a file
    if (target->type != FS_TYPE_DIR) {
        printk("%s\n", query[0] == '\0' ? "." : query);
        return 0;
    }

    // Traverse the dir's dentries
    uint8_t block[FS_BLOCK_SIZE];
    for (uint32_t b = 0; b < target->block_cnt; ++b) {
        uint32_t block_no;
        if (fs_inode_get_block(target, b, &block_no) != 0) {
            return -1;
        }
        if (fs_read_block(block_no, block) != 0) {
            return -1;
        }
        dentry_t *entries = (dentry_t *)block;
        for (uint32_t e = 0; e < FS_MAX_DENTRIES_PER_BLOCK; ++e) {
            if (entries[e].type == FS_TYPE_NONE) {
                continue;
            }
            entries[e].name[FS_MAX_NAME_LEN - 1] = '\0';
            printk("%s  ", entries[e].name);
        }
    }
    printk("\n");
    return 0;
}

int do_open(char *path, int mode)
{
    if (!fs_ready || current_running == NULL) {
        return -1;
    }
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR) {
        return -1;
    }

    char kpath[FS_MAX_PATH_LEN];
    if (fs_copy_path(path, kpath, sizeof(kpath)) != 0 || kpath[0] == '\0') {
        return -1;
    }

    // Allocate a free fd
    int fd_idx;
    fdesc_t *desc = fs_fd_alloc(current_running, &fd_idx);
    if (desc == NULL) {
        return -1;
    }

    // Try to resolve file path
    uint32_t start = current_running->cwd_ino;
    inode_t *target;
    if (fs_lookup_path(start, kpath, &target) != 0) {  // Target doesn't exist
        // If in RDONLY mode, unable to create
        if (mode == O_RDONLY) {
            fs_fd_release(current_running, fd_idx);
            return -1;
        }

        // Else Try to create one
        char work[FS_MAX_PATH_LEN];
        strcpy(work, kpath);
        inode_t *parent;
        char leaf[FS_MAX_NAME_LEN];
        if (fs_resolve_parent(work, &parent, leaf, start) != 0) {
            fs_fd_release(current_running, fd_idx);
            return -1;
        }
        dentry_t existing;
        if (fs_dir_lookup(parent, leaf, &existing, NULL, NULL) == 0) {
            fs_fd_release(current_running, fd_idx);
            return -1;
        }
        int new_ino = fs_alloc_inode();
        if (new_ino < 0) {
            fs_fd_release(current_running, fd_idx);
            return -1;
        }
        inode_t *node = &inode_table[new_ino];
        node->type = FS_TYPE_FILE;
        node->size = 0;
        node->nlink = 1;
        node->block_cnt = 0;
        node->ctime = node->mtime = fs_timestamp();
        memset(node->direct, 0, sizeof(node->direct));
        node->indirect = 0;
        if (fs_dir_add_entry(parent, leaf, node->ino, FS_TYPE_FILE) != 0) {
            fs_free_inode(node->ino);
            fs_fd_release(current_running, fd_idx);
            return -1;
        }
        parent->mtime = fs_timestamp();
        target = node;

        fs_flush_inode_bitmap();
        fs_flush_sector_bitmap();
        fs_flush_inode_table();
    } else if (target->type != FS_TYPE_FILE) {  // Target is not a file
        fs_fd_release(current_running, fd_idx);
        return -1;
    }

    // Write to fd
    desc->flags = mode;
    desc->ino = target->ino;
    desc->offset = 0;
    return fd_idx;
}

int do_read(int fd, char *buff, int length)
{
    if (!fs_ready || current_running == NULL || buff == NULL || length < 0) {
        return -1;
    }
    if (length == 0) {
        return 0;
    }

    // Locate the fd
    fdesc_t *desc = fs_fd_get(current_running, fd);
    if (desc == NULL) {
        return -1;
    }

    // Check for read permission
    if (desc->flags != O_RDONLY && desc->flags != O_RDWR) {
        return -1;
    }

    // Ensure inode is valid
    if (!fs_inode_used(desc->ino)) {
        return -1;
    }

    // Read file to buffer
    inode_t *inode = &inode_table[desc->ino];
    int ret = fs_file_read(inode, desc->offset, buff, (uint32_t)length);
    if (ret < 0) {
        return -1;
    }

    // Record offset to fd
    desc->offset += (uint32_t)ret;
    return ret;
}

int do_write(int fd, char *buff, int length)
{
    if (!fs_ready || current_running == NULL || buff == NULL || length < 0) {
        return -1;
    }
    if (length == 0) {
        return 0;
    }

    // Locate the fd
    fdesc_t *desc = fs_fd_get(current_running, fd);
    if (desc == NULL) {
        return -1;
    }

    // Check for write permission
    if (desc->flags == O_RDONLY) {
        return -1;
    }

    // Unsure inode is valid
    if (!fs_inode_used(desc->ino)) {
        return -1;
    }

    // Write to file
    inode_t *inode = &inode_table[desc->ino];
    int new_blocks = 0;
    int ret = fs_file_write(inode, desc->offset, buff, (uint32_t)length, &new_blocks);
    if (ret < 0) {
        return -1;
    }

    // Record offset to fd
    desc->offset += (uint32_t)ret;

    // Flush changes to disk
    fs_flush_inode_table();
    if (new_blocks) {
        fs_flush_sector_bitmap();
    }
    return ret;
}

int do_close(int fd)
{
    if (!fs_ready || current_running == NULL) {
        return -1;
    }
    fdesc_t *desc = fs_fd_get(current_running, fd);
    if (desc == NULL) {
        return -1;
    }

    // Release the fd
    fs_fd_release(current_running, fd);
    return 0;
}

int do_ln(char *src_path, char *dst_path)
{
    (void)src_path;
    (void)dst_path;
    return -1;
}

int do_rm(char *path)
{
    (void)path;
    return -1;
}

int do_lseek(int fd, int offset, int whence)
{
    (void)fd;
    (void)offset;
    (void)whence;
    return -1;
}
