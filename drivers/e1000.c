#include "os/assert_utils.h"
#include <e1000.h>
#include <type.h>
#include <os/debug_log.h>
#include <os/string.h>
#include <os/time.h>
#include <pgtable.h>

// E1000 Registers Base Pointer
volatile uint8_t *e1000;  // use virtual memory address

// E1000 Tx & Rx Descriptors
static struct e1000_tx_desc tx_desc_array[TXDESCS] __attribute__((aligned(16)));
static struct e1000_rx_desc rx_desc_array[RXDESCS] __attribute__((aligned(16)));

// E1000 Tx & Rx packet buffer
static uint8_t tx_pkt_buffer[TXDESCS][TX_PKT_SIZE];
static uint8_t rx_pkt_buffer[RXDESCS][RX_PKT_SIZE];

// Fixed Ethernet MAC Address of E1000
static const uint8_t enetaddr[6] = {0x00, 0x0a, 0x35, 0x00, 0x1e, 0x53};

/**
 * e1000_reset - Reset Tx and Rx Units; mask and clear all interrupts.
 **/
static void e1000_reset(void)
{
	/* Turn off the ethernet interface */
    e1000_write_reg(e1000, E1000_RCTL, 0);
    e1000_write_reg(e1000, E1000_TCTL, 0);

	/* Clear the transmit ring */
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);

	/* Clear the receive ring */
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, 0);

	/**
     * Delay to allow any outstanding PCI transactions to complete before
	 * resetting the device
	 */
    latency(1);

	/* Clear interrupt mask to stop board from generating interrupts */
    e1000_write_reg(e1000, E1000_IMC, 0xffffffff);

    /* Clear any pending interrupt events. */
    while (0 != e1000_read_reg(e1000, E1000_ICR)) ;
}

/**
 * e1000_configure_tx - Configure 8254x Transmit Unit after Reset
 **/
static void e1000_configure_tx(void)
{
    // [p5-task1] Initialize tx descriptors
    memset(tx_desc_array, 0, sizeof(tx_desc_array));
    for (int i = 0; i < TXDESCS; ++i) {
        tx_desc_array[i].addr = kva2pa((uintptr_t)tx_pkt_buffer[i]);
        tx_desc_array[i].status = E1000_TXD_STAT_DD;
    }
    local_flush_dcache();
    wmb();

    // [p5-task1] Set up the Tx descriptor base address and length
    uintptr_t desc_pa = kva2pa((uintptr_t)tx_desc_array);
    e1000_write_reg(e1000, E1000_TDBAL, (uint32_t)(desc_pa & 0xffffffffu));
    e1000_write_reg(e1000, E1000_TDBAH, (uint32_t)(desc_pa >> 32));
    e1000_write_reg(e1000, E1000_TDLEN, sizeof(tx_desc_array));

    // [p5-task1] Set up the HW Tx Head and Tail descriptor pointers
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);

    // [p5-task1] Program the Transmit Control Register
    uint32_t tctl = E1000_TCTL_EN | E1000_TCTL_PSP;
    tctl |= (0x10 << 4);   // collision threshold
    tctl |= (0x40 << 12);  // collision distance
    e1000_write_reg(e1000, E1000_TCTL, tctl);

    uint32_t tipg = DEFAULT_82543_TIPG_IPGT_COPPER |
                    (DEFAULT_82543_TIPG_IPGR1 << E1000_TIPG_IPGR1_SHIFT) |
                    (DEFAULT_82543_TIPG_IPGR2 << E1000_TIPG_IPGR2_SHIFT);
    e1000_write_reg(e1000, E1000_TIPG, tipg);
}

/**
 * e1000_configure_rx - Configure 8254x Receive Unit after Reset
 **/
static void e1000_configure_rx(void)
{
    /* [p5-task2] Set e1000 MAC Address to RAR[0] */
    uint32_t rar_low = enetaddr[0] |
                       ((uint32_t)enetaddr[1] << 8) |
                       ((uint32_t)enetaddr[2] << 16) |
                       ((uint32_t)enetaddr[3] << 24);
    uint32_t rar_high = enetaddr[4] |
                        ((uint32_t)enetaddr[5] << 8);
    e1000_write_reg_array(e1000, E1000_RA, 0, rar_low);
    e1000_write_reg_array(e1000, E1000_RA, 1, rar_high | E1000_RAH_AV);

    /* [p5-task2] Initialize rx descriptors */
    memset(rx_desc_array, 0, sizeof(rx_desc_array));
    for (int i = 0; i < RXDESCS; ++i) {
        rx_desc_array[i].addr = kva2pa((uintptr_t)rx_pkt_buffer[i]);
    }
    local_flush_dcache();
    wmb();

    /* [p5-task2] Set up the Rx descriptor base address and length */
    uintptr_t desc_pa = kva2pa((uintptr_t)rx_desc_array);
    e1000_write_reg(e1000, E1000_RDBAL, (uint32_t)(desc_pa & 0xffffffffu));
    e1000_write_reg(e1000, E1000_RDBAH, (uint32_t)(desc_pa >> 32));
    e1000_write_reg(e1000, E1000_RDLEN, sizeof(rx_desc_array));

    /* [p5-task2] Set up the HW Rx Head and Tail descriptor pointers */
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, RXDESCS - 1);

    /* [p5-task2] Program the Receive Control Register */
    uint32_t rctl = E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SZ_2048;
    rctl &= ~E1000_RCTL_BSEX;
    e1000_write_reg(e1000, E1000_RCTL, rctl);

    /* [p5-task4] Enable RXDMT0 Interrupt */
}

static void e1000_enable_interrupts(void)
{
    /* [p5-task3] Enable TXQE and RXDMT0 interrupts */
    e1000_write_reg(e1000, E1000_IMC, 0xffffffff);
    e1000_write_reg(e1000, E1000_ICR, 0xffffffff);
    e1000_write_reg(e1000, E1000_IMS, E1000_IMS_TXQE | E1000_IMS_RXDMT0);
}

/**
 * e1000_init - Initialize e1000 device and descriptors
 **/
void e1000_init(void)
{
    /* Reset E1000 Tx & Rx Units; mask & clear all interrupts */
    e1000_reset();

    /* Configure E1000 Tx Unit */
    e1000_configure_tx();

    /* Configure E1000 Rx Unit */
    e1000_configure_rx();

    /* [p5-task3] Enable interrupt delivery */
    e1000_enable_interrupts();
}

/**
 * e1000_transmit - Transmit packet through e1000 net device
 * @param txpacket - The buffer address of packet to be transmitted
 * @param length - Length of this packet
 * @return - Number of bytes that are transmitted successfully
 **/
int e1000_transmit(void *txpacket, int length)
{
    KERNEL_ASSERT_MSG(txpacket != NULL && length > 0, "e1000_transmit: sending NULL packet.");

    // Clamp transmit length to one frame
    int tx_len = length;
    if (tx_len > TX_PKT_SIZE) {
        DEBUG_LOG("net", "e1000_transmit truncating packet len=%d", length);
        tx_len = TX_PKT_SIZE;
    }

    // Flush dcache before reading descriptor
    local_flush_dcache();

    uint32_t tail = e1000_read_reg(e1000, E1000_TDT);
    struct e1000_tx_desc *desc = &tx_desc_array[tail];

    // If queue full, return
    if ((desc->status & E1000_TXD_STAT_DD) == 0) {
        DEBUG_LOG("net", "e1000_transmit: ring full tail=%u", tail);
        return 0;
    }

    // Prepare Transmit buffer
    memcpy(tx_pkt_buffer[tail], txpacket, tx_len);
    local_flush_dcache();

    // Prepare descriptor
    desc->length = (uint16_t)tx_len;
    desc->cmd = E1000_TXD_CMD_RS | E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS;
    desc->status &= ~E1000_TXD_STAT_DD;
    desc->special = 0;
    wmb();

    // Update Tail Pointer
    e1000_write_reg(e1000, E1000_TDT, (tail + 1) % TXDESCS);

    return tx_len;
}

/**
 * e1000_poll - Receive packet through e1000 net device
 * @param rxbuffer - The address of buffer to store received packet
 * @return - Length of received packet
 **/
int e1000_poll(void *rxbuffer)
{
    KERNEL_ASSERT_MSG(rxbuffer != NULL, "e1000_poll: rxbuffer is NULL.");

    /* [p5-task2] Receive one packet and put it into rxbuffer */
    local_flush_dcache();

    uint32_t rx_consume_idx = (e1000_read_reg(e1000, E1000_RDT) + 1) % RXDESCS;
    struct e1000_rx_desc *desc = &rx_desc_array[rx_consume_idx];

    // Descriptor empty, just return
    if ((desc->status & E1000_RXD_STAT_DD) == 0) {
        return 0;
    }

    // Check status
    if (desc->errors != 0) {
        DEBUG_LOG("net", "e1000_poll: descriptor %u error=0x%x status=0x%x",
                  rx_consume_idx, desc->errors, desc->status);
    }

    int has_eop = (desc->status & E1000_RXD_STAT_EOP) != 0;
    if (!has_eop) {
        DEBUG_LOG("net", "e1000_poll: descriptor %u missing EOP status=0x%x",
                  rx_consume_idx, desc->status);
    }
    KERNEL_ASSERT_MSG(has_eop, "e1000_poll: multi-fragment packet");

    uint16_t length = desc->length;
    if (length > RX_PKT_SIZE) {
        DEBUG_LOG("net", "e1000_poll: invalid length=%u desc=%u",
                  length, rx_consume_idx);
    }
    KERNEL_ASSERT_MSG(length <= RX_PKT_SIZE, "e1000_poll: invalid length");

    // Copy msg to buffer
    if (desc->errors != 0) {
        length = 0;
    } else {
        memcpy(rxbuffer, rx_pkt_buffer[rx_consume_idx], length);
    }
    local_flush_dcache();

    // Reset status fields
    desc->status = 0;
    desc->errors = 0;
    desc->csum = 0;
    desc->special = 0;

    // Update RDT register
    wmb();
    e1000_write_reg(e1000, E1000_RDT, rx_consume_idx);

    return length;
}
