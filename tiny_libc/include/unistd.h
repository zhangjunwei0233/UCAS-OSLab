#ifndef __UNISTD_H__
#define __UNISTD_H__

#include <stdint.h>
typedef int32_t pid_t;
typedef pid_t pthread_t;
typedef uint64_t size_t;

void sys_sleep(uint32_t time);
void sys_yield(void);
void sys_screen_write(char *buff);
void sys_move_cursor(int x, int y);
void sys_reflush(void);
void sys_clear(void);
long sys_get_timebase(void);
long sys_get_tick(void);
int sys_mutex_init(int key);
void sys_mutex_acquire(int mutex_idx);
void sys_mutex_release(int mutex_idx);
void sys_set_sche_workload(int load);

/************************************************************/
/* TODO: [P3 task1] ps, getchar */
void sys_ps(void);
int  sys_getchar(void);

/* TODO: [P3 task1] exec, exit, kill waitpid */
// S-core
// pid_t  sys_exec(int id, int argc, uint64_t arg0, uint64_t arg1, uint64_t arg2);
// A/C-core
pid_t  sys_exec(char *name, int argc, char **argv);

void sys_exit(void);
int  sys_kill(pid_t pid);
int  sys_waitpid(pid_t pid);
pid_t sys_getpid();
int sys_setaffinity(pid_t pid, uint64_t mask);
long sys_getaffinity(pid_t pid);
pid_t sys_thread_create(void (*start_routine)(void *), void *arg);
int sys_thread_join(pid_t tid);
void sys_thread_exit(void);


/* TODO: [P3 task2] barrier */ 
int  sys_barrier_init(int key, int goal);
void sys_barrier_wait(int bar_idx);
void sys_barrier_destroy(int bar_idx);

/* TODO: [P3 task2] condition */ 
int sys_condition_init(int key);
void sys_condition_wait(int cond_idx, int mutex_idx);
void sys_condition_signal(int cond_idx);
void sys_condition_broadcast(int cond_idx);
void sys_condition_destroy(int cond_idx);

/* TODO: [P3 task2] semaphore */ 
int sys_semaphore_init(int key, int init);
void sys_semaphore_up(int sema_idx);
void sys_semaphore_down(int sema_idx);
void sys_semaphore_destroy(int sema_idx);

/* TODO: [P3 task2] mailbox */ 
int sys_mbox_open(char * name);
void sys_mbox_close(int mbox_id);
int sys_mbox_send(int mbox_idx, void *msg, int msg_length);
int sys_mbox_recv(int mbox_idx, void *msg, int msg_length);

/* TODO: [P4 task4] free memory*/
int sys_free_mem(int human);
/* TODO: [P4 task5] pipe*/
int sys_pipe_open(const char *name);
long sys_pipe_give_pages(int pipe_idx, void *src, size_t length);
long sys_pipe_take_pages(int pipe_idx, void *dst, size_t length);

/* TODO: [P5-task5] net send and recv */
int sys_net_send(void *txpacket, int length);
int sys_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens);

/* file system operations */
#define LS_OPT_LONG 0x1
int sys_mkfs(void);
int sys_statfs(void);
int sys_cd(char *path);
int sys_mkdir(char *path);
int sys_rmdir(char *path);
int sys_ls(char *path, int option);
int sys_open(char *path, int mode);
int sys_read(int fd, char *buff, int length);
int sys_write(int fd, char *buff, int length);
int sys_close(int fd);
int sys_ln(char *src_path, char *dst_path);
int sys_rm(char *path);
int sys_lseek(int fd, int offset, int whence);
/************************************************************/

#endif
