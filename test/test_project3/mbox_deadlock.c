#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mailbox.h>

#define DEADLOCK_CHUNK 16
#define MBOX_A "deadlock-mbox-1"
#define MBOX_B "deadlock-mbox-2"

#ifndef S_CORE
static void fill_mailbox(int handle)
{
    char payload[MAX_MBOX_LENGTH];
    memset(payload, 0x5A, sizeof(payload));
    int remaining = MAX_MBOX_LENGTH;
    while (remaining > 0) {
        int chunk = remaining > DEADLOCK_CHUNK ? DEADLOCK_CHUNK : remaining;
        sys_mbox_send(handle, payload, chunk);
        remaining -= chunk;
    }
}

static void run_worker(const char *role, const char *handle1_str, const char *handle2_str)
{
    const int is_a = (role[0] == 'A');
    const int handle1 = atoi(handle1_str);
    const int handle2 = atoi(handle2_str);
    const int recv_box = is_a ? handle2 : handle1;
    const int send_box = is_a ? handle1 : handle2;

    char recv_buf[DEADLOCK_CHUNK];
    char send_buf[MAX_MBOX_LENGTH];
    memset(send_buf, 0xA5, sizeof(send_buf));

    while (1) {
        sys_move_cursor(0, !is_a + 1);
        printf("[PS %s] waiting to receive from %s           \n",
                role, is_a ? MBOX_B : MBOX_A);
        sys_mbox_recv(recv_box, recv_buf, DEADLOCK_CHUNK);

        sys_move_cursor(0, !is_a + 1);
        printf("[PS %s] trying to send %d bytes to %s        \n",
               role, MAX_MBOX_LENGTH, is_a ? MBOX_A : MBOX_B);
        sys_mbox_send(send_box, send_buf, MAX_MBOX_LENGTH);
    }
}
#endif

int main(int argc, char *argv[])
{
#ifndef S_CORE
    if (argc == 4 && strcmp(argv[1], "workerA") == 0) {
        run_worker("A", argv[2], argv[3]);
        return 0;
    }

    if (argc == 4 && strcmp(argv[1], "workerB") == 0) {
        run_worker("B", argv[2], argv[3]);
        return 0;
    }

    int h1 = sys_mbox_open(MBOX_A);
    int h2 = sys_mbox_open(MBOX_B);
    char handles[2][10] = {0};
    itoa(h1, handles[0], 10, 10);
    itoa(h2, handles[1], 10, 10);

    sys_move_cursor(0, 0);
    printf("Filling mboxs to full ... \n");
    fill_mailbox(h1);
    fill_mailbox(h2);

    char *argv_a[] = {"mbox_deadlock", "workerA", handles[0], handles[1]};
    char *argv_b[] = {"mbox_deadlock", "workerB", handles[0], handles[1]};

    pid_t pid_a = sys_exec("mbox_deadlock", 4, argv_a);
    pid_t pid_b = sys_exec("mbox_deadlock", 4, argv_b);

    sys_move_cursor(0, 0);
    printf("Initialized two processes.\n");

    for (int i = 10; i > 0; i--) {
        sys_move_cursor(0, 0);
        printf("Deadlocked, exiting in %d seconds.\n", i);
        sys_sleep(1);
    }

    sys_kill(pid_a);
    sys_kill(pid_b);

    sys_mbox_close(h1);
    sys_mbox_close(h2);

    sys_exit();
#endif

    return 0;
}
