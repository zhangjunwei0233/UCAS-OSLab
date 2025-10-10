#include <common.h>
#include <asm.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/batch.h>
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

static uint32_t batch_file_sector = 0;
static uint32_t batch_file_sector_cnt = 0;
static uint8_t batch_raw_buf[SECTOR_SIZE * BATCH_FILE_SECTOR_COUNT];
static int batch_last_value = 0;
static int batch_last_valid = 0;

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
    jmptab[SD_WRITE]        = (long (*)())sd_write;
}

static void print_available_tasks()
{
    for (int i = 0; i < task_num; ++i) {
        bios_putstr("  - ");
        bios_putstr(tasks[i].name);
        bios_putstr("\n\r");
    }
}

static int find_task_index(const char *name)
{
    for (int i = 0; i < task_num; ++i) {
        if (strcmp(tasks[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static void print_uint(unsigned int value)
{
    char numbuf[12];
    int idx = 0;

    if (value == 0) {
        bios_putchar('0');
        return;
    }

    while (value > 0 && idx < (int)sizeof(numbuf)) {
        numbuf[idx++] = (char)('0' + (value % 10));
        value /= 10;
    }

    while (idx > 0) {
        bios_putchar(numbuf[--idx]);
    }
}

static void print_int(int value)
{
    if (value < 0) {
        bios_putchar('-');
        print_uint((unsigned int)(-value));
    } else {
        print_uint((unsigned int)value);
    }
}

static int read_batch_file(batch_file_t *out)
{
    if (batch_file_sector_cnt == 0 || batch_file_sector_cnt > BATCH_FILE_SECTOR_COUNT) {
        bios_putstr("[batch] Error: batch storage unavailable.\n\r");
        return -2;
    }

    memset((void *)batch_raw_buf, 0, sizeof(batch_raw_buf));
    memset(out, 0, sizeof(batch_file_t));

    if (bios_sd_read((unsigned)(uintptr_t)batch_raw_buf, batch_file_sector_cnt,
                     batch_file_sector) != 0) {
        bios_putstr("[batch] Error: failed to read batch file.\n\r");
        return -2;
    }

    memcpy((uint8_t *)out, batch_raw_buf, sizeof(batch_file_t));
    if (out->app_count > BATCH_FILE_MAX_APPS) {
        bios_putstr("[batch] Error: batch file is corrupted.\n\r");
        memset(out, 0, sizeof(batch_file_t));
        return -2;
    }
    if (out->last_valid > 1) {
        out->last_valid = 0;
    }
    return 0;
}

static int write_batch_file(const batch_file_t *file)
{
    if (batch_file_sector_cnt == 0 || batch_file_sector_cnt > BATCH_FILE_SECTOR_COUNT) {
        bios_putstr("[batch] Error: batch storage unavailable.\n\r");
        return -2;
    }

    memset((void *)batch_raw_buf, 0, sizeof(batch_raw_buf));
    memcpy(batch_raw_buf, (const uint8_t *)file, sizeof(batch_file_t));

    if (bios_sd_write((unsigned)(uintptr_t)batch_raw_buf, batch_file_sector_cnt,
                      batch_file_sector) != 0) {
        bios_putstr("[batch] Error: failed to write batch file.\n\r");
        return -2;
    }
    return 0;
}

static void reset_batch_pipe(void)
{
    volatile int *pipe = (volatile int *)BATCH_PIPE_PHYS_ADDR;
    for (int i = 0; i < (BATCH_PIPE_CAPACITY / (int)sizeof(int)); ++i) {
        pipe[i] = 0;
    }
    batch_last_value = 0;
    batch_last_valid = 0;
}

static void batch_set_pipe_value(int value)
{
    volatile int *pipe = (volatile int *)BATCH_PIPE_PHYS_ADDR;
    pipe[0] = value;
    for (int i = 1; i < (BATCH_PIPE_CAPACITY / (int)sizeof(int)); ++i) {
        pipe[i] = 0;
    }
}

// Command system
#define CMD_NAME_LEN    16
#define CMD_MAX_NUM     16

typedef int (*cmd_handler_t)(const char *args);

typedef struct {
    char name[CMD_NAME_LEN];
    const char *help_info;
    cmd_handler_t handler;
} cmd_info_t;

// Forward declarations
static int cmd_help_handler(const char *args);
static int cmd_lsapp_handler(const char *args);
static int cmd_batchread_handler(const char *args);
static int cmd_batchwrite_handler(const char *args);
static int cmd_batchrun_handler(const char *args);

// Command table
static cmd_info_t cmds[] = {
    {"help",       "Show this help message",        cmd_help_handler},
    {"lsapp",      "List available apps",           cmd_lsapp_handler},
    {"batchread",  "Show current batch sequence",   cmd_batchread_handler},
    {"batchwrite", "Set batch sequence (4 apps)",   cmd_batchwrite_handler},
    {"batchrun",   "Execute batch sequence",        cmd_batchrun_handler}
};
static const int cmd_num = sizeof(cmds) / sizeof(cmds[0]);

// Command handlers
static int cmd_lsapp_handler(const char *args)
{
    (void)args;
    print_available_tasks();
    return 0;
}

static int cmd_help_handler(const char *args)
{
    (void)args;
    bios_putstr("Available commands:\n\r");
    for (int i = 0; i < cmd_num; i++) {
        bios_putstr("  ");
        bios_putstr(cmds[i].name);
        bios_putstr(" - ");
        bios_putstr(cmds[i].help_info);
        bios_putstr("\n\r");
    }
    return 0;
}

static int cmd_batchread_handler(const char *args)
{
    (void)args;
    batch_file_t file;

    if (read_batch_file(&file) != 0) {
        return -2;
    }

    if (file.app_count == 0) {
        bios_putstr("[batch] No batch sequence stored.\n\r");
        return 0;
    }

    bios_putstr("[batch] Stored sequence (");
    print_uint(file.app_count);
    bios_putstr(" apps):\n\r");
    for (int i = 0; i < file.app_count; ++i) {
        bios_putstr("  ");
        print_uint(i + 1);
        bios_putstr(". ");
        bios_putstr(file.app_names[i]);
        bios_putstr("\n\r");
    }
    if (file.last_valid) {
        bios_putstr("[batch] Last result: ");
        print_int(file.last_result);
        bios_putstr("\n\r");
    }
    return 0;
}

static int cmd_batchwrite_handler(const char *args)
{
    batch_file_t file;
    memset(&file, 0, sizeof(batch_file_t));

    if (args == NULL || *args == '\0') {
        bios_putstr("[batch] Usage: batchwrite <app1> <app2> <app3> <app4>\n\r");
        return -2;
    }

    const char *cursor = args;
    while (cursor != NULL && *cursor != '\0') {
        while (*cursor == ' ') {
            ++cursor;
        }
        if (*cursor == '\0') {
            break;
        }

        if (file.app_count >= BATCH_FILE_MAX_APPS) {
            bios_putstr("[batch] Error: too many apps specified.\n\r");
            return -2;
        }

        char name[TASK_NAME_LEN];
        int consumed = 0;
        int written = 0;
        while (cursor[consumed] != '\0' && cursor[consumed] != ' ') {
            if (written < TASK_NAME_LEN - 1) {
                name[written++] = cursor[consumed];
            }
            consumed++;
        }
        name[written] = '\0';

        if (consumed == 0) {
            break;
        }

        if (written != consumed) {
            bios_putstr("[batch] Error: app name too long.\n\r");
            return -2;
        }

        if (find_task_index(name) < 0) {
            bios_putstr("[batch] Error: unknown app ");
            bios_putstr(name);
            bios_putstr(".\n\r");
            return -2;
        }

        strncpy(file.app_names[file.app_count], name, TASK_NAME_LEN - 1);
        file.app_names[file.app_count][TASK_NAME_LEN - 1] = '\0';
        file.app_count++;

        cursor += consumed;
        while (*cursor == ' ') {
            ++cursor;
        }
    }

    if (file.app_count != 4) {
        bios_putstr("[batch] Error: batch requires exactly 4 apps.\n\r");
        return -2;
    }

    file.last_valid = 0;
    file.last_result = 0;

    if (write_batch_file(&file) == 0) {
        bios_putstr("[batch] Sequence saved.\n\r");
        return 0;
    }

    return -2;
}

static int cmd_batchrun_handler(const char *args)
{
    (void)args;
    batch_file_t file;

    if (read_batch_file(&file) != 0) {
        return -2;
    }

    if (file.app_count != 4) {
        bios_putstr("[batch] Error: batch sequence incomplete.\n\r");
        return -2;
    }

    for (int i = 0; i < file.app_count; ++i) {
        if (find_task_index(file.app_names[i]) < 0) {
            bios_putstr("[batch] Error: app not available: ");
            bios_putstr(file.app_names[i]);
            bios_putstr(".\n\r");
            return -2;
        }
    }

    bios_putstr("[batch] Starting batch run.\n\r");
    reset_batch_pipe();
    for (int i = 0; i < file.app_count; ++i) {
        if (batch_last_valid) {
            batch_set_pipe_value(batch_last_value);
        } else {
            batch_set_pipe_value(0);
        }
        bios_putstr("[batch] Launching ");
        bios_putstr(file.app_names[i]);
        bios_putstr("...\n\r");
        uint64_t entry = load_task_img(file.app_names[i]);
        if (entry == 0) {
            bios_putstr("[batch] Error: failed to load app.\n\r");
            return -2;
        }
        int (*handler)() = (int (*)())entry;
        int result = handler();
        batch_last_value = result;
        batch_last_valid = 1;
        batch_set_pipe_value(result);
        bios_putstr("[batch] Stage result: ");
        print_int(result);
        bios_putstr("\n\r");
    }
    bios_putstr("[batch] Completed batch run.\n\r");
    if (batch_last_valid) {
        bios_putstr("[batch] Final result: ");
        print_int(batch_last_value);
        bios_putstr("\n\r");
    }

    file.last_result = batch_last_value;
    file.last_valid = (uint8_t)batch_last_valid;
    if (write_batch_file(&file) != 0) {
        return -2;
    }
    return 0;
}

// Execute a command by name
static int exec_cmd(const char *line)
{
    if (line == NULL) {
        return -1;
    }

    while (*line == ' ') {
        ++line;
    }

    if (*line == '\0') {
        return -1;
    }

    char name[CMD_NAME_LEN];
    int name_len = 0;
    const char *cursor = line;
    while (*cursor != '\0' && *cursor != ' ') {
        if (name_len < CMD_NAME_LEN - 1) {
            name[name_len++] = *cursor;
        }
        cursor++;
    }
    name[name_len] = '\0';

    if ((cursor - line) != name_len) {
        return -1;
    }

    while (*cursor == ' ') {
        cursor++;
    }
    const char *args = (*cursor != '\0') ? cursor : NULL;

    int idx = -1;
    for (int i = 0; i < cmd_num; i++) {
        if (strcmp(cmds[i].name, name) == 0) {
            idx = i;
            break;
        }
    }

    if (idx < 0) {
        return -1;  // Command not found
    }

    cmds[idx].handler(args);
    return 0;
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

    for (int i = 0; i < task_num; ++i) {
        tasks[i].name[TASK_NAME_LEN - 1] = '\0';
    }
    bios_putstr("Available apps:\n\r");
    print_available_tasks();

    uint32_t batch_offset =
        *(uint32_t *)BOOT_INFO_ADDR(BOOT_INFO_BATCH_OFFSET_OFFSET);
    uint32_t batch_size =
        *(uint32_t *)BOOT_INFO_ADDR(BOOT_INFO_BATCH_SIZE_OFFSET);
    if (batch_size > 0) {
        batch_file_sector = batch_offset / SECTOR_SIZE;
        batch_file_sector_cnt = NBYTES2SEC(batch_size);
        if (batch_file_sector_cnt == 0) {
            batch_file_sector_cnt = 1;
        }
        if (batch_file_sector_cnt > BATCH_FILE_SECTOR_COUNT) {
            batch_file_sector_cnt = BATCH_FILE_SECTOR_COUNT;
        }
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
        bios_putstr("$ ");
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

        // Try to interpret as a command
        int cmd_result = exec_cmd(input_buf);
        if (cmd_result != -1) {
            // Handled as command
            continue;
        }

        // Try to interpret as an app
        uint64_t entry = load_task_img(input_buf);
        if (entry == 0) {
            bios_putstr("Unknown command or app.\n\rType `help` to list available commands.\n\r");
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
