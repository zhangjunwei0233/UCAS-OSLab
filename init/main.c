#include <common.h>
#include <asm.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/loader.h>
#include <type.h>

#define VERSION_BUF 50
#define INPUT_BUF_LEN 64

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

// Task info array
task_info_t tasks[TASK_MAXNUM];
short task_num = 0;

static int bss_check(void)
{
    for (int i = 0; i < VERSION_BUF; ++i)
    {
        if (buf[i] != 0)
        {
            return 0;
        }
    }
    return 1;
}

static void init_jmptab(void)
{
    volatile long (*(*jmptab))() = (volatile long (*(*))())KERNEL_JMPTAB_BASE;

    jmptab[CONSOLE_PUTSTR]  = (long (*)())port_write;
    jmptab[CONSOLE_PUTCHAR] = (long (*)())port_write_ch;
    jmptab[CONSOLE_GETCHAR] = (long (*)())port_read_ch;
    jmptab[SD_READ]         = (long (*)())sd_read;
}

static void init_task_info(void)
{
    uint32_t appinfo_size =
        *(uint32_t *)BOOT_INFO_ADDR(BOOT_INFO_APPINFO_SIZE_OFFSET);
    uint32_t appinfo_offset =
        *(uint32_t *)BOOT_INFO_ADDR(BOOT_INFO_APPINFO_OFFSET_OFFSET);
    task_num = *(short *)BOOT_INFO_ADDR(BOOT_INFO_TASKNUM_OFFSET);

    memset(tasks, 0, sizeof(tasks));

    if (task_num <= 0) {
        return;
    }

    if (task_num > TASK_MAXNUM) {
        task_num = TASK_MAXNUM;
    }

    if (appinfo_size > sizeof(task_info_t) * TASK_MAXNUM) {
        appinfo_size = sizeof(task_info_t) * TASK_MAXNUM;
    }

    uint32_t sector = appinfo_offset / SECTOR_SIZE;
    uint32_t sector_offset = appinfo_offset % SECTOR_SIZE;
    uint32_t bytes_to_read = sector_offset + appinfo_size;
    uint32_t sector_cnt = NBYTES2SEC(bytes_to_read);

    if (sector_cnt == 0) {
        task_num = 0;
        return;
    }

    static uint8_t raw_info_buf[SECTOR_SIZE * 8];

    bios_sd_read((unsigned)(uintptr_t)raw_info_buf, sector_cnt, sector);
    memcpy((uint8_t *)tasks, raw_info_buf + sector_offset, appinfo_size);

    bios_putstr("Available apps:\n\r");
    for (int i = 0; i < task_num; ++i) {
        tasks[i].name[TASK_NAME_LEN - 1] = '\0';
        bios_putstr("  - ");
        bios_putstr(tasks[i].name);
        bios_putstr("\n\r");
    }
}

/************************************************************/
/* Do not touch this comment. Reserved for future projects. */
/************************************************************/

int main(void)
{
    // Check whether .bss section is set to zero
    int check = bss_check();

    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info();

    // Output 'Hello OS!', bss check result and OS version
    char output_str[] = "bss check: _ version: _\n\r";
    char output_val[2] = {0};
    int i, output_val_pos = 0;

    output_val[0] = check ? 't' : 'f';
    output_val[1] = version + '0';
    for (i = 0; i < sizeof(output_str); ++i)
    {
        buf[i] = output_str[i];
        if (buf[i] == '_')
        {
            buf[i] = output_val[output_val_pos++];
        }
    }

    bios_putstr("Hello OS!\n\r");
    bios_putstr(buf);

    char input_buf[INPUT_BUF_LEN];

    while (1) {
        bios_putstr("Select app> ");
        int len = 0;
        while (1) {
            int ch = bios_getchar();
            if (ch == -1) {
                continue;
            }
            if (ch == '\r' || ch == '\n') {
                bios_putstr("\n\r");
                break;
            }
            if ((ch == '\b' || ch == 127)) {
                if (len > 0) {
                    len--;
                    bios_putstr("\b \b");
                }
                continue;
            }
            if (len < INPUT_BUF_LEN - 1) {
                input_buf[len++] = (char)ch;
                bios_putchar(ch);
            }
        }
        input_buf[len] = '\0';

        if (len == 0) {
            continue;
        }

        uint64_t entry = load_task_img(input_buf);
        if (entry == 0) {
            bios_putstr("Unknown app. Available:\n\r");
            for (int i = 0; i < task_num; ++i) {
                bios_putstr("  - ");
                bios_putstr(tasks[i].name);
                bios_putstr("\n\r");
            }
            continue;
        }

        void (*handler)() = (void (*)())entry;
        handler();
    }

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        asm volatile("wfi");
    }

    return 0;
}
