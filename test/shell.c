/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *            Copyright (C) 2018 Institute of Computing Technology, CAS
 *               Author : Han Shukai (email : hanshukai@ict.ac.cn)
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *                  The shell acts as a task running in user mode.
 *       The main function is to make system calls through the user's output.
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this
 * software and associated documentation files (the "Software"), to deal in the Software
 * without restriction, including without limitation the rights to use, copy, modify,
 * merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * */

#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>

#define SHELL_BEGIN 20

#define INPUT_BUFFER_LEN 50
#define HISTORY_DEPTH 16

static const char shell_prompt[] = "> root@UCAS_OS: ";

static char history[HISTORY_DEPTH][INPUT_BUFFER_LEN];
static int history_count;
static int history_head;

static void shell_print_prompt(void)
{
    printf("%s", shell_prompt);
    sys_reflush();
}

static int shell_read_char_blocking(void)
{
    int ch;
    while (1) {
        ch = sys_getchar();
        if (ch != -1) {
            return ch;
        }
        sys_yield();
    }
}

static void history_add(const char *cmd)
{
    if (cmd == NULL || cmd[0] == '\0') {
        return;
    }

    size_t cmd_len = strlen(cmd);
    size_t copy_len = cmd_len > INPUT_BUFFER_LEN - 1 ? INPUT_BUFFER_LEN - 1 : cmd_len;
    int index;

    if (history_count < HISTORY_DEPTH) {
        index = (history_head + history_count) % HISTORY_DEPTH;
        history_count++;
    } else {
        index = history_head;
        history_head = (history_head + 1) % HISTORY_DEPTH;
    }

    memcpy((uint8_t*)history[index], (uint8_t*)cmd, copy_len);
    history[index][copy_len] = '\0';
}

static const char *history_get(int index)
{
    if (index < 0 || index >= history_count) {
        return NULL;
    }

    int real_index = (history_head + index) % HISTORY_DEPTH;
    return history[real_index];
}

static void shell_render_line(const char *buffer, int buffer_len, int *display_len)
{
    printf("\r%s", shell_prompt);
    printf("%s", buffer);
    if (*display_len > buffer_len) {
        int diff = *display_len - buffer_len;
        for (int i = 0; i < diff; ++i) {
            printf(" ");
        }
        for (int i = 0; i < diff; ++i) {
            printf("\b");
        }
    }
    *display_len = buffer_len;
    sys_reflush();
}

static void shell_load_history_entry(char *buffer, int *len, int *display_len, int history_index)
{
    const char *entry = history_get(history_index);
    if (entry == NULL) {
        return;
    }

    size_t entry_len = strlen(entry);
    entry_len = entry_len > INPUT_BUFFER_LEN - 1 ? INPUT_BUFFER_LEN - 1 : entry_len;
    memcpy((uint8_t*)buffer, (uint8_t*)entry, entry_len);
    buffer[entry_len] = '\0';
    *len = (int)entry_len;
    shell_render_line(buffer, *len, display_len);
}

static int parse_pid_arg(const char *arg, pid_t *pid_out)
{
    if (arg == NULL || *arg == '\0') {
        return -1;
    }

    long value = 0;
    for (size_t i = 0; arg[i] != '\0'; ++i) {
        if (!isdigit((unsigned char)arg[i])) {
            return -1;
        }
        value = value * 10 + (arg[i] - '0');
    }

    if (value <= 0) {
        return -1;
    }

    *pid_out = (pid_t)value;
    return 0;
}

static int parse_hex_mask(const char *arg, uint64_t *mask_out)
{
    if (arg == NULL) {
        return -1;
    }

    const char *ptr = arg;
    if (ptr[0] == '0' && (ptr[1] == 'x' || ptr[1] == 'X')) {
        ptr += 2;
    }

    if (*ptr == '\0') {
        return -1;
    }

    uint64_t value = 0;
    while (*ptr != '\0') {
        char ch = *ptr++;
        int digit;
        if (ch >= '0' && ch <= '9') {
            digit = ch - '0';
        } else if (ch >= 'a' && ch <= 'f') {
            digit = ch - 'a' + 10;
        } else if (ch >= 'A' && ch <= 'F') {
            digit = ch - 'A' + 10;
        } else {
            return -1;
        }

        if (value > (UINT64_MAX >> 4)) {
            return -1;
        }
        value = (value << 4) | (uint64_t)digit;
    }

    if (value == 0) {
        return -1;
    }

    *mask_out = value;
    return 0;
}

int main(void)
{
    sys_move_cursor(0, SHELL_BEGIN);
    printf("------------------- COMMAND -------------------\n");

    while (1)
    {
        char buffer[INPUT_BUFFER_LEN];
        int len = 0;

        int ch;
        // [P3-task1]: call syscall to read UART port
        shell_print_prompt();
        int history_cursor = history_count;
        int display_len = 0;
        while (1) {
            ch = sys_getchar();
            if (ch == -1) {
                sys_yield();
                continue;
            }

            if (ch == '\x1b') {
                int next1 = shell_read_char_blocking();
                if (next1 == '[') {
                    int next2 = shell_read_char_blocking();
                    if (next2 == 'A') { // Up
                        if (history_cursor > 0) {
                            history_cursor--;
                            shell_load_history_entry(buffer, &len, &display_len,
                                                     history_cursor);
                        }
                    } else if (next2 == 'B') { // Down
                        if (history_cursor < history_count) {
                            history_cursor++;
                            if (history_cursor == history_count) {
                                len = 0;
                                buffer[0] = '\0';
                                shell_render_line(buffer, len, &display_len);
                            } else {
                                shell_load_history_entry(buffer, &len, &display_len,
                                                         history_cursor);
                            }
                        }
                    }
                }
                continue;
            }

            if (ch == '\n' || ch == '\r') { // Enter
                buffer[len++] = '\0';
                printf("\n");
                sys_reflush();
                break;
            }

            if (ch == 8 || ch == 127) {  // Backspace
                if (len > 0) {
                    len--;
                    printf("\b \b");
                    display_len = len;
                }
                sys_reflush();
                continue;
            }

            if (len >= INPUT_BUFFER_LEN - 1) {
                printf("\nError: exceeded max input len!\n");
                sys_reflush();
                len = 0;
                buffer[0] = '\0';
                break;
            }

            buffer[len++] = ch;
            printf("%c", buffer[len-1]);
            display_len = len;
            sys_reflush();
        }

        // Save command into history before parsing (unless empty)
        if (len > 0) {
            int command_len = len - 1;
            int has_visible = 0;
            for (int i = 0; i < command_len; ++i) {
                if (!isspace((unsigned char)buffer[i])) {
                    has_visible = 1;
                    break;
                }
            }
            if (has_visible) {
                history_add(buffer);
            }
        }

        // [P3-task1]: parse input
        int argc = 0;
        char *argv[INPUT_BUFFER_LEN + 1];
        int inside_arg = 0;
        for (int cur = 0; cur < len; cur++) {
            if (buffer[cur] == '\0')
                break;

            if (buffer[cur] == ' ') {
                buffer[cur] = '\0';
                inside_arg = 0;
            } else {  // Received a char
                if (!inside_arg) {
                    inside_arg = 1;
                    argv[argc++] = &buffer[cur];
                }
            }
        }

        if (argc == 0) {
            continue;
        }

        // [P3-task1] execute cmds
        if (strcmp(argv[0], "ps") == 0) {
            sys_ps();
        } else if (strcmp(argv[0], "clear") == 0) {
            sys_clear();
            sys_move_cursor(0, SHELL_BEGIN);
            printf("------------------- COMMAND -------------------\n");
        } else if (strcmp(argv[0], "free") == 0) {
            if (argc > 2) {
                printf("Usage: free [-h]\n");
            } else if (argc == 2) {
                if (strcmp(argv[1], "-h") != 0) {
                    printf("Usage: free [-h]\n");
                } else {
                    sys_free_mem(1);
                }
            } else {
                sys_free_mem(0);
            }
        } else if (strcmp(argv[0], "exec") == 0) {
            if (argc < 2) {
                printf("Usage: exec <program> [args...] [&]\n");
            } else {
                int background = 0;
                if (strcmp(argv[argc - 1], "&") == 0) {
                    background = 1;
                    argv[argc - 1] = NULL;
                    argc--;
                }

                if (argc < 2) {
                    printf("exec: missing program name\n");
                } else {
                    int child_argc = argc - 1;
                    if (child_argc > INPUT_BUFFER_LEN) {
                        printf("exec: too many arguments\n");
                    } else {
                        char *child_argv[INPUT_BUFFER_LEN];
                        for (int i = 0; i < child_argc; ++i) {
                            child_argv[i] = argv[i + 1];
                        }
                        pid_t pid = sys_exec(argv[1], child_argc, child_argv);
                        if (pid < 0) {
                            printf("exec: failed to run %s\n", argv[1]);
                        } else if (!background) {
                            sys_waitpid(pid);
                            printf("exec: execute %s successfully, pid = %d\n", child_argv[0], pid);
                        } else {
                            printf("exec: pid %d running in background\n", pid);
                        }
                    }
                }
            }
        } else if (strcmp(argv[0], "kill") == 0) {
            if (argc != 2) {
                printf("Usage: kill <pid>\n");
            } else {
                pid_t pid;
                if (parse_pid_arg(argv[1], &pid) != 0) {
                    printf("kill: invalid pid %s\n", argv[1]);
                } else {
                    if (sys_kill(pid) < 0) {
                        printf("kill: no such process %d\n", pid);
                    }
                }
            }
        } else if (strcmp(argv[0], "taskset") == 0) {
            if (argc < 3) {
                printf("Usage:\n");
                printf("  taskset <mask> <program> [args...] [&]\n");
                printf("  taskset -p <mask> <pid>\n");
            } else if (strcmp(argv[1], "-p") == 0) {
                if (argc != 4) {
                    printf("Usage: taskset -p mask <pid>\n");
                } else {
                    uint64_t mask;
                    pid_t target;
                    if (parse_hex_mask(argv[2], &mask) != 0) {
                        printf("taskset: invalid mask %s\n", argv[2]);
                    } else if (parse_pid_arg(argv[3], &target) != 0) {
                        printf("taskset: invalid pid %s\n", argv[3]);
                    } else if (sys_setaffinity(target, mask) < 0) {
                        printf("taskset: failed to set mask 0x%lx on pid %d\n",
                               (unsigned long)mask, target);
                    } else {
                        printf("taskset: pid %d mask set to 0x%lx\n",
                               target, (unsigned long)mask);
                    }
                }
            } else {
                uint64_t mask;
                if (parse_hex_mask(argv[1], &mask) != 0) {
                    printf("taskset: invalid mask %s\n", argv[1]);
                } else {
                    int background = 0;
                    if (strcmp(argv[argc - 1], "&") == 0) {
                        background = 1;
                        argv[argc - 1] = NULL;
                        argc--;
                    }
                    if (argc < 3) {
                        printf("taskset: missing program name\n");
                    } else {
                        int child_argc = argc - 2;
                        if (child_argc > INPUT_BUFFER_LEN) {
                            printf("taskset: too many arguments\n");
                        } else {
                            char *child_argv[INPUT_BUFFER_LEN];
                            for (int i = 0; i < child_argc; ++i) {
                                child_argv[i] = argv[i + 2];
                            }

                            pid_t pid = sys_exec(argv[2], child_argc, child_argv);
                            if (pid < 0) {
                                printf("taskset: failed to run %s\n", argv[2]);
                            } else if (sys_setaffinity(pid, mask) < 0) {
                                printf("taskset: failed to set mask 0x%lx on pid %d\n",
                                       (unsigned long)mask, pid);
                                sys_kill(pid);
                                if (!background) {
                                    sys_waitpid(pid);
                                }
                            } else if (!background) {
                                sys_waitpid(pid);
                                printf("taskset: %s pid %d mask 0x%lx\n",
                                       argv[2], pid, (unsigned long)mask);
                            } else {
                                printf("taskset: pid %d running in background with mask 0x%lx\n",
                                       pid, (unsigned long)mask);
                            }
                        }
                    }
                }
            }
        } else if (strcmp(argv[0], "mkfs") == 0) {
            if (sys_mkfs() < 0) {
                printf("mkfs: failed\n");
            }
        } else if (strcmp(argv[0], "statfs") == 0) {
            if (sys_statfs() < 0) {
                printf("statfs: failed\n");
            }
        } else if (strcmp(argv[0], "cd") == 0) {
            char *target = argc >= 2 ? argv[1] : NULL;
            if (sys_cd(target) < 0) {
                printf("cd: %s: failed\n", target == NULL ? "" : target);
            }
        } else if (strcmp(argv[0], "mkdir") == 0) {
            if (argc != 2) {
                printf("Usage: mkdir <dir>\n");
            } else if (sys_mkdir(argv[1]) < 0) {
                printf("mkdir: cannot create %s\n", argv[1]);
            }
        } else if (strcmp(argv[0], "rmdir") == 0) {
            if (argc != 2) {
                printf("Usage: rmdir <dir>\n");
            } else if (sys_rmdir(argv[1]) < 0) {
                printf("rmdir: failed to remove %s\n", argv[1]);
            }
        } else if (strcmp(argv[0], "ls") == 0) {
            int option = 0;
            char *target = NULL;
            if (argc >= 2 && strcmp(argv[1], "-l") == 0) {
                option = LS_OPT_LONG;
                if (argc >= 3) {
                    target = argv[2];
                }
            } else if (argc >= 2) {
                target = argv[1];
            }
            if (sys_ls(target, option) < 0) {
                printf("ls: failed\n");
            }
        } else if (strcmp(argv[0], "touch") == 0) {
            if (argc < 2) {
                printf("Usage: touch <file>...\n");
            } else {
                for (int i = 1; i < argc; ++i) {
                    // Try to open with WRITE permission
                    int fd = sys_open(argv[i], O_RDWR);
                    if (fd < 0) {
                        printf("touch: cannot create %s\n", argv[i]);
                        break;
                    }
                    // Close file
                    sys_close(fd);
                }
            }
        } else if (strcmp(argv[0], "ln") == 0) {
            if (argc != 3) {
                printf("Usage: ln <src> <dst>\n");
            } else if (sys_ln(argv[1], argv[2]) < 0) {
                printf("ln: failed to link %s -> %s\n", argv[1], argv[2]);
            }
        } else if (strcmp(argv[0], "rm") == 0) {
            if (argc < 2) {
                printf("Usage: rm <file>...\n");
            } else {
                for (int i = 1; i < argc; ++i) {
                    if (sys_rm(argv[i]) < 0) {
                        printf("rm: cannot remove %s\n", argv[i]);
                        break;
                    }
                }
            }
        } else if (strcmp(argv[0], "cat") == 0) {
            if (argc != 2) {
                printf("Usage: cat <file>\n");
            } else {
                // Open the file in RDONLY mode
                int fd = sys_open(argv[1], O_RDONLY);
                if (fd < 0) {
                    printf("cat: cannot open %s\n", argv[1]);
                } else {
                    const int max_lines = 10;
                    const size_t max_bytes = (size_t)max_lines * 128;
                    char cat_buf[64];
                    int printed_lines = 0;
                    size_t printed_bytes = 0;
                    int truncated = 0;
                    // Read lines to a buffer then print to console
                    while (!truncated) {
                        int ret = sys_read(fd, cat_buf, sizeof(cat_buf));
                        if (ret < 0) {
                            printf("cat: read error\n");
                            break;
                        }
                        if (ret == 0) {
                            break;
                        }
                        for (int i = 0; i < ret; ++i) {
                            char ch = cat_buf[i];
                            printf("%c", ch);
                            printed_bytes++;
                            if (ch == '\n') {
                                printed_lines++;
                            }
                            if (printed_lines >= max_lines || printed_bytes >= max_bytes) {
                                truncated = 1;
                                break;
                            }
                        }
                    }
                    if (truncated) {
                        printf("\n[cat] output truncated after %d lines\n", max_lines);
                    }
                    // Close file
                    sys_close(fd);
                }
            }
        } else {
            printf("unknown command: %s\n", argv[0]);
        }
        sys_reflush();
    }

    return 0;
}
