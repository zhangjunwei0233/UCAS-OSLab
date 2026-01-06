#include <asm/unistd.h>
#include <os/init.h>
#include <os/kernel.h>
#include <os/lock.h>
#include <os/mm.h>
#include <os/net.h>
#include <os/pipe.h>
#include <os/sched.h>
#include <os/time.h>
#include <screen.h>
#include <sys/syscall.h>
#include <os/fs.h>

void init_syscall_table(void)
{
    syscall[SYSCALL_EXEC]         = (long (*)())do_exec;
    syscall[SYSCALL_EXIT]         = (long (*)())do_exit;
    syscall[SYSCALL_SLEEP]        = (long (*)())do_sleep;
    syscall[SYSCALL_KILL]         = (long (*)())do_kill;
    syscall[SYSCALL_WAITPID]      = (long (*)())do_waitpid;
    syscall[SYSCALL_PS]           = (long (*)())do_process_show;
    syscall[SYSCALL_GETPID]       = (long (*)())do_getpid;
    syscall[SYSCALL_SET_AFFINITY] = (long (*)())do_set_affinity;
    syscall[SYSCALL_GET_AFFINITY] = (long (*)())do_get_affinity;
    syscall[SYSCALL_YIELD]        = (long (*)())do_scheduler;
    syscall[SYSCALL_WRITE]        = (long (*)())screen_write_user;
    syscall[SYSCALL_READCH]       = (long (*)())bios_getchar;
    syscall[SYSCALL_CURSOR]       = (long (*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH]      = (long (*)())screen_reflush;
    syscall[SYSCALL_CLEAR]        = (long (*)())screen_clear;
    syscall[SYSCALL_GET_TIMEBASE] = (long (*)())get_time_base;
    syscall[SYSCALL_GET_TICK]     = (long (*)())get_ticks;
    syscall[SYSCALL_LOCK_INIT]    = (long (*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ]     = (long (*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE] = (long (*)())do_mutex_lock_release;
    syscall[SYSCALL_BARR_INIT]    = (long (*)())do_barrier_init;
    syscall[SYSCALL_BARR_WAIT]    = (long (*)())do_barrier_wait;
    syscall[SYSCALL_BARR_DESTROY] = (long (*)())do_barrier_destroy;
    syscall[SYSCALL_COND_INIT]    = (long (*)())do_condition_init;
    syscall[SYSCALL_COND_WAIT]    = (long (*)())do_condition_wait;
    syscall[SYSCALL_COND_SIGNAL]  = (long (*)())do_condition_signal;
    syscall[SYSCALL_COND_BROADCAST] = (long (*)())do_condition_broadcast;
    syscall[SYSCALL_COND_DESTROY] = (long (*)())do_condition_destroy;
    syscall[SYSCALL_SEMA_INIT]    = (long (*)())do_semaphore_init;
    syscall[SYSCALL_SEMA_UP]      = (long (*)())do_semaphore_up;
    syscall[SYSCALL_SEMA_DOWN]    = (long (*)())do_semaphore_down;
    syscall[SYSCALL_SEMA_DESTROY] = (long (*)())do_semaphore_destroy;
    syscall[SYSCALL_MBOX_OPEN]    = (long (*)())do_mbox_open;
    syscall[SYSCALL_MBOX_CLOSE]   = (long (*)())do_mbox_close;
    syscall[SYSCALL_MBOX_SEND]    = (long (*)())do_mbox_send;
    syscall[SYSCALL_MBOX_RECV]    = (long (*)())do_mbox_recv;
    syscall[SYSCALL_FREE_MEM]     = (long (*)())sys_print_memory_usage;
    syscall[SYSCALL_PIPE_OPEN]    = (long (*)())do_pipe_open;
    syscall[SYSCALL_PIPE_GIVE]    = (long (*)())do_pipe_give_pages;
    syscall[SYSCALL_PIPE_TAKE]    = (long (*)())do_pipe_take_pages;
    syscall[SYSCALL_NET_SEND]     = (long (*)())do_net_send;
    syscall[SYSCALL_NET_RECV]     = (long (*)())do_net_recv;
    syscall[SYSCALL_FS_MKFS]      = (long (*)())do_mkfs;
    syscall[SYSCALL_FS_STATFS]    = (long (*)())do_statfs;
    syscall[SYSCALL_FS_CD]        = (long (*)())do_cd;
    syscall[SYSCALL_FS_MKDIR]     = (long (*)())do_mkdir;
    syscall[SYSCALL_FS_RMDIR]     = (long (*)())do_rmdir;
    syscall[SYSCALL_FS_LS]        = (long (*)())do_ls;
    syscall[SYSCALL_FS_OPEN]      = (long (*)())do_open;
    syscall[SYSCALL_FS_READ]      = (long (*)())do_read;
    syscall[SYSCALL_FS_WRITE]     = (long (*)())do_write;
    syscall[SYSCALL_FS_CLOSE]     = (long (*)())do_close;
    syscall[SYSCALL_FS_LN]        = (long (*)())do_ln;
    syscall[SYSCALL_FS_RM]        = (long (*)())do_rm;
    syscall[SYSCALL_FS_LSEEK]     = (long (*)())do_lseek;
}
