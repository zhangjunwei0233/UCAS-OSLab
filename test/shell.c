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
        printf("> root@UCAS_OS: ");
        while((ch = sys_getchar())) {
            if (len == INPUT_BUFFER_LEN) {
                printf("\nError: exceeded max input len!\n");
                break;
            }

            if (ch == -1) {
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
                }
                sys_reflush();
                continue;
            }

            buffer[len++] = ch;
            printf("%c", buffer[len-1]);
            sys_reflush();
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
                int valid = 1;
                for (size_t i = 0; argv[1][i] != '\0'; ++i) {
                    if (!isdigit((unsigned char)argv[1][i])) {
                        valid = 0;
                        break;
                    }
                }
                if (!valid) {
                    printf("kill: invalid pid %s\n", argv[1]);
                } else {
                    pid_t pid = (pid_t)atoi(argv[1]);
                    if (pid <= 0) {
                        printf("kill: pid must be positive\n");
                    } else if (sys_kill(pid) < 0) {
                        printf("kill: no such process %d\n", pid);
                    }
                }
            }
        } else {
            printf("unknown command: %s\n", argv[0]);
        }
        sys_reflush();

        /************************************************************/
        /* Do not touch this comment. Reserved for future projects. */
        /************************************************************/    
    }

    return 0;
}
