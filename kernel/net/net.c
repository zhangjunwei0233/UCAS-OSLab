#include "os/assert_utils.h"
#include <e1000.h>
#include <type.h>
#include <os/debug_log.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <os/uaccess.h>

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);

int do_net_send(void *txpacket, int length)
{
    // [p5-task1] Transmit one network packet via e1000 device
    KERNEL_ASSERT_MSG(txpacket != NULL && length > 0, "do_net_send: sending NULL packet.");

    const uint8_t *user_ptr = (const uint8_t *)txpacket;
    int remaining = length;
    size_t offset = 0;

    char staging[TX_PKT_SIZE];
    while (remaining > 0) {
        int chunk = remaining > TX_PKT_SIZE ? TX_PKT_SIZE : remaining;
        // Copy packet chunk from user space
        if (copy_from_user(staging, user_ptr + offset, chunk) != 0) {
            DEBUG_LOG("net", "do_net_send: copy_from_user failed offset=%lu chunk=%d",
                      (unsigned long)offset, chunk);
            return -1;
        }

        int sent = 0;
        while (sent == 0) {
            sent = e1000_transmit(staging, chunk);
            if (sent == 0) { // Descriptor queue full
                // [p5-task3] Call do_block when e1000 transmit queue is full
                // [p5-task4] Enable TXQE interrupt if transmit queue is full
                do_scheduler();
            }
        }

        remaining -= chunk;
        offset += chunk;
    }

    return length;
}

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens)
{
    // [p5-task2] Receive one network packet via e1000 device
    // [p5-task3] Call do_block when there is no packet on the way

    return 0;  // Bytes it has received
}

void net_handle_irq(void)
{
    // [p5-task4] Handle interrupts from network device
}
