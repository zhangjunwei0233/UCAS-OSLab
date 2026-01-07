#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TEST_FILE       "bigfile.txt"
#define TEST_BLOCK_SIZE 16
#define TARGET_SIZE     (128 * 1024 * 1024)
#define LAST_OFFSET     (TARGET_SIZE - TEST_BLOCK_SIZE)

static void fill_pattern(char *buf, char ch)
{
    for (int i = 0; i < TEST_BLOCK_SIZE; ++i) {
        buf[i] = ch;
    }
}

static int verify_pattern(const char *buf, char ch)
{
    for (int i = 0; i < TEST_BLOCK_SIZE; ++i) {
        if (buf[i] != ch) {
            printf("[bigfile] expect %02x got %02x at %d\n",
                   (unsigned char)ch, (unsigned char)buf[i], i);
            return -1;
        }
    }
    return 0;
}

static int verify_zero(const char *buf)
{
    for (int i = 0; i < TEST_BLOCK_SIZE; ++i) {
        if (buf[i] != 0) {
            printf("[bigfile] hole not zeroed at %d: %02x\n", i,
                   (unsigned char)buf[i]);
            return -1;
        }
    }
    return 0;
}

int main(void)
{
    static char first[TEST_BLOCK_SIZE];
    static char last[TEST_BLOCK_SIZE];
    static char buf[TEST_BLOCK_SIZE];

    fill_pattern(first, 'A');
    fill_pattern(last, 'Z');

    int fd = sys_open(TEST_FILE, O_RDWR);
    if (fd < 0) {
        printf("[bigfile] failed to open %s\n", TEST_FILE);
        return -1;
    }

    if (sys_write(fd, first, TEST_BLOCK_SIZE) != TEST_BLOCK_SIZE) {
        printf("[bigfile] write head failed\n");
        return -1;
    }
    if (sys_lseek(fd, LAST_OFFSET, SEEK_SET) < 0) {
        printf("[bigfile] seek tail failed\n");
        return -1;
    }
    if (sys_write(fd, last, TEST_BLOCK_SIZE) != TEST_BLOCK_SIZE) {
        printf("[bigfile] write tail failed\n");
        return -1;
    }
    sys_close(fd);

    fd = sys_open(TEST_FILE, O_RDONLY);
    if (fd < 0) {
        printf("[bigfile] reopen failed\n");
        return -1;
    }

    if (sys_read(fd, buf, TEST_BLOCK_SIZE) != TEST_BLOCK_SIZE) {
        printf("[bigfile] read head failed\n");
        return -1;
    }
    if (verify_pattern(buf, 'A') != 0) {
        return -1;
    }

    if (sys_lseek(fd, LAST_OFFSET, SEEK_SET) < 0) {
        printf("[bigfile] seek tail (verify) failed\n");
        return -1;
    }
    if (sys_read(fd, buf, TEST_BLOCK_SIZE) != TEST_BLOCK_SIZE) {
        printf("[bigfile] read tail failed\n");
        return -1;
    }
    if (verify_pattern(buf, 'Z') != 0) {
        return -1;
    }

    if (sys_lseek(fd, TEST_BLOCK_SIZE, SEEK_SET) < 0) {
        printf("[bigfile] seek hole failed\n");
        return -1;
    }
    if (sys_read(fd, buf, TEST_BLOCK_SIZE) != TEST_BLOCK_SIZE) {
        printf("[bigfile] read hole failed\n");
        return -1;
    }
    if (verify_zero(buf) != 0) {
        return -1;
    }

    sys_close(fd);
    printf("[bigfile] sparse 128MB file test passed\n");
    return 0;
}
