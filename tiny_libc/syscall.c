#include <assert.h>
#include <stddef.h>
#include <syscall.h>
#include <stdint.h>
#include <kernel.h>
#include <unistd.h>

static const long IGNORE = 0L;

static long invoke_syscall(long sysno, long arg0, long arg1, long arg2,
                           long arg3, long arg4)
{
    /* TODO: [p2-task3] implement invoke_syscall via inline assembly */
    long ret;
    asm volatile(
        "mv a7, %[num]\n"
        "mv a0, %[in0]\n"
        "mv a1, %[in1]\n"
        "mv a2, %[in2]\n"
        "mv a3, %[in3]\n"
        "mv a4, %[in4]\n"
        "ecall\n"
        "mv %[out], a0\n"
        : [out]"=r"(ret)
        : [num]"r"(sysno),
          [in0]"r"(arg0),
          [in1]"r"(arg1),
          [in2]"r"(arg2),
          [in3]"r"(arg3),
          [in4]"r"(arg4)
        : "a0", "a1", "a2", "a3", "a4", "a7", "memory");

    return ret;
}

void sys_yield(void)
{
    invoke_syscall(SYSCALL_YIELD, IGNORE, IGNORE, IGNORE, IGNORE, IGNORE);
}

void sys_move_cursor(int x, int y)
{
    invoke_syscall(SYSCALL_CURSOR, x, y, IGNORE, IGNORE, IGNORE);
}

void sys_screen_write(char *buff)
{
    invoke_syscall(SYSCALL_WRITE, (long)buff, IGNORE, IGNORE, IGNORE, IGNORE);
}

void sys_reflush(void)
{
    invoke_syscall(SYSCALL_REFLUSH, IGNORE, IGNORE, IGNORE, IGNORE, IGNORE);
}

int sys_mutex_init(int key)
{
    return invoke_syscall(SYSCALL_LOCK_INIT, key, IGNORE, IGNORE, IGNORE, IGNORE);
}

void sys_mutex_acquire(int mutex_idx)
{
    invoke_syscall(SYSCALL_LOCK_ACQ, mutex_idx, IGNORE, IGNORE, IGNORE, IGNORE);
}

void sys_mutex_release(int mutex_idx)
{
    invoke_syscall(SYSCALL_LOCK_RELEASE, mutex_idx, IGNORE, IGNORE, IGNORE, IGNORE);
}

void sys_set_sche_workload(int load)
{
    (void)load;
}

long sys_get_timebase(void)
{
    return invoke_syscall(SYSCALL_GET_TIMEBASE, IGNORE, IGNORE, IGNORE,
                          IGNORE, IGNORE);
}

long sys_get_tick(void)
{
    return invoke_syscall(SYSCALL_GET_TICK, IGNORE, IGNORE, IGNORE,
                          IGNORE, IGNORE);
}

void sys_sleep(uint32_t time)
{
    invoke_syscall(SYSCALL_SLEEP, time, IGNORE, IGNORE, IGNORE, IGNORE);
}

/************************************************************/
#ifdef S_CORE
pid_t  sys_exec(int id, int argc, uint64_t arg0, uint64_t arg1, uint64_t arg2)
{
    return invoke_syscall(SYSCALL_EXEC, id, argc, arg0, arg1, arg2);
}    
#else
pid_t  sys_exec(char *name, int argc, char **argv)
{
    return invoke_syscall(SYSCALL_EXEC, (long)name, argc, (long)argv,
                          IGNORE, IGNORE);
}
#endif

void sys_exit(void)
{
    invoke_syscall(SYSCALL_EXIT, IGNORE, IGNORE, IGNORE, IGNORE, IGNORE);
}

int  sys_kill(pid_t pid)
{
    return invoke_syscall(SYSCALL_KILL, pid, IGNORE, IGNORE, IGNORE, IGNORE);
}

int  sys_waitpid(pid_t pid)
{
    return invoke_syscall(SYSCALL_WAITPID, pid, IGNORE, IGNORE, IGNORE, IGNORE);
}


void sys_ps(void)
{
    invoke_syscall(SYSCALL_PS, IGNORE, IGNORE, IGNORE, IGNORE, IGNORE);
}

pid_t sys_getpid()
{
    return invoke_syscall(SYSCALL_GETPID, IGNORE, IGNORE, IGNORE, IGNORE,
                          IGNORE);
}

int sys_setaffinity(pid_t pid, uint64_t mask)
{
    return invoke_syscall(SYSCALL_SET_AFFINITY, pid, (long)mask,
                          IGNORE, IGNORE, IGNORE);
}

long sys_getaffinity(pid_t pid)
{
    return invoke_syscall(SYSCALL_GET_AFFINITY, pid, IGNORE,
                          IGNORE, IGNORE, IGNORE);
}

pid_t sys_thread_create(void (*start_routine)(void *), void *arg)
{
    assert(0);
    return 0;
}

int sys_thread_join(pid_t tid)
{
    assert(0);
    return 0;
}

void sys_thread_exit(void)
{
    assert(0);
}

void sys_clear(void)
{
    invoke_syscall(SYSCALL_CLEAR, IGNORE, IGNORE, IGNORE, IGNORE, IGNORE);
}

int  sys_getchar(void)
{
    /* TODO: [p3-task1] call invoke_syscall to implement sys_getchar */
    return invoke_syscall(SYSCALL_READCH, IGNORE, IGNORE, IGNORE, IGNORE, IGNORE);
}

int  sys_barrier_init(int key, int goal)
{
    return invoke_syscall(SYSCALL_BARR_INIT, key, goal,
                          IGNORE, IGNORE, IGNORE);
}

void sys_barrier_wait(int bar_idx)
{
    invoke_syscall(SYSCALL_BARR_WAIT, bar_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

void sys_barrier_destroy(int bar_idx)
{
    invoke_syscall(SYSCALL_BARR_DESTROY, bar_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

int sys_condition_init(int key)
{
    return invoke_syscall(SYSCALL_COND_INIT, key, IGNORE,
                          IGNORE, IGNORE, IGNORE);
}

void sys_condition_wait(int cond_idx, int mutex_idx)
{
    invoke_syscall(SYSCALL_COND_WAIT, cond_idx, mutex_idx,
                   IGNORE, IGNORE, IGNORE);
}

void sys_condition_signal(int cond_idx)
{
    invoke_syscall(SYSCALL_COND_SIGNAL, cond_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

void sys_condition_broadcast(int cond_idx)
{
    invoke_syscall(SYSCALL_COND_BROADCAST, cond_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

void sys_condition_destroy(int cond_idx)
{
    invoke_syscall(SYSCALL_COND_DESTROY, cond_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

int sys_semaphore_init(int key, int init)
{
    return invoke_syscall(SYSCALL_SEMA_INIT, key, init,
                          IGNORE, IGNORE, IGNORE);
}

void sys_semaphore_up(int sema_idx)
{
    invoke_syscall(SYSCALL_SEMA_UP, sema_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

void sys_semaphore_down(int sema_idx)
{
    invoke_syscall(SYSCALL_SEMA_DOWN, sema_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

void sys_semaphore_destroy(int sema_idx)
{
    invoke_syscall(SYSCALL_SEMA_DESTROY, sema_idx, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

int sys_mbox_open(char * name)
{
    if (name == NULL) {
        return -1;
    }
    return invoke_syscall(SYSCALL_MBOX_OPEN, (long)name, IGNORE,
                          IGNORE, IGNORE, IGNORE);
}

void sys_mbox_close(int mbox_id)
{
    invoke_syscall(SYSCALL_MBOX_CLOSE, mbox_id, IGNORE,
                   IGNORE, IGNORE, IGNORE);
}

int sys_mbox_send(int mbox_idx, void *msg, int msg_length)
{
    return invoke_syscall(SYSCALL_MBOX_SEND, mbox_idx,
                          (long)msg, msg_length, IGNORE, IGNORE);
}

int sys_mbox_recv(int mbox_idx, void *msg, int msg_length)
{
    return invoke_syscall(SYSCALL_MBOX_RECV, mbox_idx,
                          (long)msg, msg_length, IGNORE, IGNORE);
}

int sys_free_mem(int human)
{
    return invoke_syscall(SYSCALL_FREE_MEM, human, IGNORE, IGNORE, IGNORE, IGNORE);
}

int sys_pipe_open(const char *name)
{
    if (name == NULL) {
        return -1;
    }
    return invoke_syscall(SYSCALL_PIPE_OPEN, (long)name, IGNORE,
                          IGNORE, IGNORE, IGNORE);
}

long sys_pipe_give_pages(int pipe_idx, void *src, size_t length)
{
    return invoke_syscall(SYSCALL_PIPE_GIVE, pipe_idx, (long)src,
                          (long)length, IGNORE, IGNORE);
}

long sys_pipe_take_pages(int pipe_idx, void *dst, size_t length)
{
    return invoke_syscall(SYSCALL_PIPE_TAKE, pipe_idx, (long)dst,
                          (long)length, IGNORE, IGNORE);
}

int sys_net_send(void *txpacket, int length)
{
    return invoke_syscall(SYSCALL_NET_SEND, (long)txpacket, length,
                          IGNORE, IGNORE, IGNORE);
}

int sys_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens)
{
    return invoke_syscall(SYSCALL_NET_RECV, (long)rxbuffer, pkt_num,
                          (long)pkt_lens, IGNORE, IGNORE);
}

int sys_mkfs(void)
{
    return invoke_syscall(SYSCALL_FS_MKFS, IGNORE, IGNORE, IGNORE, IGNORE,
                          IGNORE);
}

int sys_statfs(void)
{
    return invoke_syscall(SYSCALL_FS_STATFS, IGNORE, IGNORE, IGNORE, IGNORE,
                          IGNORE);
}

int sys_cd(char *path)
{
    return invoke_syscall(SYSCALL_FS_CD, (long)path, IGNORE, IGNORE, IGNORE,
                          IGNORE);
}

int sys_mkdir(char *path)
{
    return invoke_syscall(SYSCALL_FS_MKDIR, (long)path, IGNORE, IGNORE,
                          IGNORE, IGNORE);
}

int sys_rmdir(char *path)
{
    return invoke_syscall(SYSCALL_FS_RMDIR, (long)path, IGNORE, IGNORE,
                          IGNORE, IGNORE);
}

int sys_ls(char *path, int option)
{
    return invoke_syscall(SYSCALL_FS_LS, (long)path, option, IGNORE, IGNORE,
                          IGNORE);
}

int sys_open(char *path, int mode)
{
    return invoke_syscall(SYSCALL_FS_OPEN, (long)path, mode, IGNORE, IGNORE,
                          IGNORE);
}

int sys_read(int fd, char *buff, int length)
{
    return invoke_syscall(SYSCALL_FS_READ, fd, (long)buff, length, IGNORE,
                          IGNORE);
}

int sys_write(int fd, char *buff, int length)
{
    return invoke_syscall(SYSCALL_FS_WRITE, fd, (long)buff, length, IGNORE,
                          IGNORE);
}

int sys_close(int fd)
{
    return invoke_syscall(SYSCALL_FS_CLOSE, fd, IGNORE, IGNORE, IGNORE,
                          IGNORE);
}

int sys_ln(char *src_path, char *dst_path)
{
    return invoke_syscall(SYSCALL_FS_LN, (long)src_path, (long)dst_path,
                          IGNORE, IGNORE, IGNORE);
}

int sys_rm(char *path)
{
    return invoke_syscall(SYSCALL_FS_RM, (long)path, IGNORE, IGNORE, IGNORE,
                          IGNORE);
}

int sys_lseek(int fd, int offset, int whence)
{
    return invoke_syscall(SYSCALL_FS_LSEEK, fd, offset, whence, IGNORE,
                          IGNORE);
}
/************************************************************/
