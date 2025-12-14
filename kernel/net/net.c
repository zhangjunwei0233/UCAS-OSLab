#include "os/assert_utils.h"
#include <e1000.h>
#include <type.h>
#include <os/debug_log.h>
#include <os/net.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <os/uaccess.h>

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);

static void net_block_current(list_head *queue)
{
    do_block(&current_running->list, queue);
    do_scheduler();
}

static void net_unblock_queue(list_head *queue)
{
    while (!list_empty(queue)) {
        list_node_t *node = queue->next;
        do_unblock(node);
    }
}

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
                net_block_current(&send_block_queue);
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

    KERNEL_ASSERT_MSG(rxbuffer != NULL, "do_net_recv: rxbuffer is NULL.");
    KERNEL_ASSERT_MSG(pkt_lens != NULL, "do_net_recv: pkt_lens is NULL.");

    uint8_t *user_buf = (uint8_t *)rxbuffer;
    char staging[RX_PKT_SIZE];

    size_t user_offset = 0;
    int received = 0;

    // Try to receive pkt_num of packages
    while (received < pkt_num) {
        int len = e1000_poll(staging);
        if (len == 0) {
            net_block_current(&recv_block_queue);
            continue;
        }

        // Copy frame to user space
        if (copy_to_user(user_buf + user_offset, staging, len) != 0) {
            DEBUG_LOG("net", "do_net_recv: copy_to_user failed idx=%d len=%d",
                      received, len);
            return -1;
        }

        // Copy length to user space
        if (copy_to_user((uint8_t *)pkt_lens + received * sizeof(int),
                         &len, sizeof(int)) != 0) {
            DEBUG_LOG("net", "do_net_recv: copy_to_user lens failed idx=%d",
                      received);
            return -1;
        }

        user_offset += len;
        ++received;
    }

    return (int)user_offset;  // Bytes it has received
}

void net_handle_irq(void)
{
    // [p5-task4] Handle interrupts from network device
    uint32_t causes = e1000_read_reg(e1000, E1000_ICR);
    if (causes == 0) {
        return;
    }

    if (causes & E1000_ICR_TXQE) {
        net_unblock_queue(&send_block_queue);
    }
    if (causes & E1000_ICR_RXDMT0) {
        net_unblock_queue(&recv_block_queue);
    }

    uint32_t unexpected = causes & ~(E1000_ICR_TXQE | E1000_ICR_RXDMT0 | E1000_ICR_RXT0);
    if (unexpected != 0) {
        DEBUG_LOG("net", "net_handle_irq: unexpected ICR=0x%x", unexpected);
        KERNEL_ASSERT(0);
    }
}
