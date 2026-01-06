#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char buff[64];

int main(void)
{
    int fd = sys_open("1.txt", O_RDWR);
    if (fd < 0) {
        printf("rwfile: open failed\n");
        return -1;
    }

    // write 'hello world!' * 10
    for (int i = 0; i < 10; i++)
    {
        if (sys_write(fd, "hello world!\n", 13) != 13) {
            printf("rwfile: write failed\n");
            sys_close(fd);
            return -1;
        }
    }

    sys_close(fd);
    fd = sys_open("1.txt", O_RDONLY);
    if (fd < 0) {
        printf("rwfile: reopen failed\n");
        return -1;
    }

    // read
    for (int i = 0; i < 10; i++)
    {
        int ret = sys_read(fd, buff, 13);
        if (ret <= 0) {
            printf("rwfile: read failed\n");
            sys_close(fd);
            return -1;
        }
        for (int j = 0; j < ret; j++)
        {
            printf("%c", buff[j]);
        }
    }

    sys_close(fd);

    return 0;
}
