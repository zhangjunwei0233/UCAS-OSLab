#ifndef __INCLUDE_OS_FS_H__
#define __INCLUDE_OS_FS_H__

#include <type.h>
#include <os/task.h>

/* filesystem layout (relative to disk image) */
#define FS_START_SECTOR        0x00100000lu  /* 1,048,576 sectors offset */
#define FS_TOTAL_SECTORS       0x00100000lu  /* 1,048,576 sectors => 512 MiB */
#define FS_BLOCK_SIZE          4096
#define FS_SECTORS_PER_BLOCK   (FS_BLOCK_SIZE / SECTOR_SIZE)

#define FS_SUPERBLOCK_SECTORS  1
#define FS_INODE_MAP_SECTORS   1
#define FS_SECTOR_MAP_SECTORS  256
#define FS_INODE_TABLE_SECTORS 512
#define FS_SUPERBLOCK_OFFSET   0
#define FS_INODE_MAP_OFFSET    (FS_SUPERBLOCK_OFFSET + FS_SUPERBLOCK_SECTORS)
#define FS_SECTOR_MAP_OFFSET   (FS_INODE_MAP_OFFSET + FS_INODE_MAP_SECTORS)
#define FS_INODE_TABLE_OFFSET  (FS_SECTOR_MAP_OFFSET + FS_SECTOR_MAP_SECTORS)
#define FS_DATA_BLOCK_OFFSET   (FS_INODE_TABLE_OFFSET + FS_INODE_TABLE_SECTORS)
#define FS_DATA_BLOCK_SECTORS  (FS_TOTAL_SECTORS - FS_DATA_BLOCK_OFFSET)

#define FS_MAX_INODES          ((FS_INODE_TABLE_SECTORS * SECTOR_SIZE) / 64)
#define FS_MAX_DENTRIES_PER_BLOCK (FS_BLOCK_SIZE / 32)
#define FS_NUM_DIRECT          7
#define FS_PTRS_PER_BLOCK      (FS_BLOCK_SIZE / sizeof(uint32_t))
#define FS_SINGLE_INDIRECT_CAP FS_PTRS_PER_BLOCK
#define FS_DOUBLE_INDIRECT_CAP (FS_PTRS_PER_BLOCK * FS_PTRS_PER_BLOCK)
#define FS_MAX_FILE_BLOCKS     (FS_NUM_DIRECT + FS_SINGLE_INDIRECT_CAP + \
                                FS_DOUBLE_INDIRECT_CAP)
#define FS_MAX_NAME_LEN        24
#define FS_ROOT_INO            0

#define FS_INVALID_BLOCK       0xffffffffu

/* macros of file system */
#define SUPERBLOCK_MAGIC 0xDF4C4459
#define NUM_FDESCS 16

typedef enum {
    FS_TYPE_NONE = 0,
    FS_TYPE_FILE = 1,
    FS_TYPE_DIR  = 2,
} fs_ftype_t;

/* data structures of file system */
typedef struct superblock {
    // Decide wether the disk already holds the fs
    uint32_t magic;

    // Total size
    uint32_t start_sector;
    uint32_t total_sectors;

    // Sizes of each struct
    uint32_t block_size;
    uint32_t inode_entry_size;
    uint32_t dentry_size;

    // offset and size of each section
    uint32_t inode_map_offset;
    uint32_t inode_map_sectors;

    uint32_t sector_map_offset;
    uint32_t sector_map_sectors;

    uint32_t inode_table_offset;
    uint32_t inode_table_sectors;

    uint32_t data_block_offset;
    uint32_t data_block_sectors;

    // Capacities
    uint32_t max_inodes;
    uint32_t max_blocks;

    uint8_t  reserved[512 - 16 * sizeof(uint32_t)];
} superblock_t;

typedef struct dentry {
    uint32_t ino;  // ino of the entry file
    uint16_t type;  // Cached file type. Quick check for ls/cd cmd

    uint16_t name_len;
    char name[FS_MAX_NAME_LEN];
} dentry_t;

typedef struct inode { 
    uint32_t ino;  // Unique identifier of a file
    uint32_t type;  // NONE / DIR / FILE
    uint32_t size;  // logical size in bytes (for ls -l or read/write syscalls)
    uint32_t nlink;  // hard-link count for dir link cound and deletion

    uint32_t block_cnt;  // number of datablocks used
    uint32_t direct[FS_NUM_DIRECT];
    uint32_t indirect;
    uint32_t double_indirect;

    uint32_t ctime;
    uint32_t mtime;
} inode_t;

typedef struct fdesc {
    int used;
    int flags;  // Open mode (read-only, write-only, read/write)
    uint32_t ino;  // inode number
    uint32_t offset;  // record cursor in file
} fdesc_t;

/* modes of do_open */
#define O_RDONLY 1  /* read only open */
#define O_WRONLY 2  /* write only open */
#define O_RDWR   3  /* read/write open */

/* whence of do_lseek */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* fs function declarations */
extern int do_mkfs(void);
extern int do_statfs(void);
extern int do_cd(char *path);
extern int do_mkdir(char *path);
extern int do_rmdir(char *path);

/* do_ls option flags */
#define LS_OPT_LONG 0x1  /* print inode/link/size metadata */

extern int do_ls(char *path, int option);
extern int do_open(char *path, int mode);
extern int do_read(int fd, char *buff, int length);
extern int do_write(int fd, char *buff, int length);
extern int do_close(int fd);
extern int do_ln(char *src_path, char *dst_path);
extern int do_rm(char *path);
extern int do_lseek(int fd, int offset, int whence);
extern void fs_init(void);

#endif
