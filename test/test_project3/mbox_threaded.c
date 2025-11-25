#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mailbox.h>

#define THREAD_CHUNK 16
#define MBOX_A "thread-mbox-1"
#define MBOX_B "thread-mbox-2"

#ifndef S_CORE
typedef struct mailbox_channel
{
    int is_a;
    int recv_box;
    int send_box;
    int chunk;
    volatile int has_payload;
    volatile uint64_t transfers;
    char payload[MAX_MBOX_LENGTH];
} mailbox_channel_t;

static void fill_mailbox(int handle)
{
    char payload[MAX_MBOX_LENGTH];
    memset(payload, 0x33, sizeof(payload));
    int remaining = MAX_MBOX_LENGTH;
    while (remaining > 0) {
        int chunk = remaining > THREAD_CHUNK ? THREAD_CHUNK : remaining;
        sys_mbox_send(handle, payload, chunk);
        remaining -= chunk;
    }
}

static void mailbox_recv_thread(void *arg)
{
    mailbox_channel_t *ctx = (mailbox_channel_t *)arg;
    char buf[MAX_MBOX_LENGTH];

    int round = 0;
    while (1) {
        if (round == 1000) {
            break;
        }

        sys_mbox_recv(ctx->recv_box, buf, ctx->chunk);
        while (ctx->has_payload) {
            sys_yield();
        }
        memcpy((uint8_t *)ctx->payload, (const uint8_t *)buf, ctx->chunk);
        ctx->has_payload = 1;

        sys_move_cursor(0, ctx->is_a ? 3 : 6);
        printf("    [Thread %d] sent %d bytes to mbox %s (round = %d)\n",
                sys_getpid(), ctx->chunk, ctx->is_a ? MBOX_B : MBOX_A, round);

        round++;
    }

    sys_thread_exit();
}

static void mailbox_send_thread(void *arg)
{
    mailbox_channel_t *ctx = (mailbox_channel_t *)arg;

    int round = 0;
    while (1) {
        if (round == 1000) {
            break;
        }

        while (!ctx->has_payload) {
            sys_yield();
        }
        sys_mbox_send(ctx->send_box, ctx->payload, ctx->chunk);
        ctx->has_payload = 0;
        ctx->transfers++;

        sys_move_cursor(0, ctx->is_a ? 2 : 5);
        printf("    [Thread %d] sent %d bytes to mbox %s (round = %d)\n",
                sys_getpid(), ctx->chunk, ctx->is_a ? MBOX_A : MBOX_B, round);

        round++;
    }

    sys_thread_exit();
}

static void run_threaded_worker(const char *role,
                                const char *mbox1,
                                const char *mbox2)
{
    const int is_a = (role[0] == 'A');
    mailbox_channel_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.is_a = is_a;
    ctx.recv_box = sys_mbox_open((char *)(is_a ? mbox2 : mbox1));
    ctx.send_box = sys_mbox_open((char *)(is_a ? mbox1 : mbox2));
    ctx.chunk = THREAD_CHUNK;
    ctx.has_payload = 0;
    ctx.transfers = 0;

    // Create threads
    pid_t recv_tid = sys_thread_create(mailbox_recv_thread, &ctx);
    pid_t send_tid = sys_thread_create(mailbox_send_thread, &ctx);

    sys_move_cursor(0, is_a ? 1 : 4);
    printf("[PS %s] created two threads: recv tid=%d send tid=%d\n", role, recv_tid, send_tid);

    // Join threads
    sys_thread_join(recv_tid);
    sys_thread_join(send_tid);

    sys_mbox_close(ctx.recv_box);
    sys_mbox_close(ctx.send_box);

    sys_exit();
}
#endif

int main(int argc, char *argv[])
{
#ifndef S_CORE
    if (argc == 4 && strcmp(argv[1], "workerA") == 0) {
        run_threaded_worker("A", argv[2], argv[3]);
        return 0;
    }

    if (argc == 4 && strcmp(argv[1], "workerB") == 0) {
        run_threaded_worker("B", argv[2], argv[3]);
        return 0;
    }

    int h1 = sys_mbox_open(MBOX_A);
    int h2 = sys_mbox_open(MBOX_B);

    sys_move_cursor(0, 0);
    printf("Filling mboxs to full ... \n");

    fill_mailbox(h1);
    fill_mailbox(h2);

    char *argv_a[] = {"mbox_threaded", "workerA", MBOX_A, MBOX_B};
    char *argv_b[] = {"mbox_threaded", "workerB", MBOX_A, MBOX_B};

    pid_t pid_a = sys_exec("mbox_threaded", 4, argv_a);
    pid_t pid_b = sys_exec("mbox_threaded", 4, argv_b);

    sys_move_cursor(0, 0);
    printf("Initialized two processes.\n");

    sys_waitpid(pid_a);
    sys_waitpid(pid_b);

    sys_mbox_close(h1);
    sys_mbox_close(h2);
#endif

    return 0;
}
