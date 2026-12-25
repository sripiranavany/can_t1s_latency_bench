/*
 * Data-path checks for CAN and Ethernet (not a measurement tool).
 *
 *   test can send [count]              send on CAN1 (ID/size from `bench`)
 *   test can2 send [count]             the same on CAN2, the test node
 *   test eth send <dst-mac> [count]    send EtherType 0x88b5 frames
 *   test avtp                          CAN <-> AVTP conversion self-test
 *   test stats                         TX/RX counters
 *   test clear                         zero the counters
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#include <zephyr/shell/shell.h>

#include "avtp_can.h"
#include "bench_cfg.h"
#include "bridge.h"

#define TEST_ETHERTYPE 0x88b5 /* IEEE local experimental */
#define ETH_FRAME_LEN_MIN 60
#define MAX_COUNT 10000

static atomic_t can_tx_ok, can_tx_err, can_rx, can2_tx_ok, can2_tx_err, can2_rx;
static atomic_t eth_tx_ok, eth_tx_err, eth_rx;
/*
 * Separate RX and TX sockets: a blocking recv() on a packet socket holds the
 * socket's lock until a frame arrives, so sending on the same socket would
 * block the shell. Protocol 0 makes the TX socket send-only (it receives nothing).
 */
static int eth_sock = -1;
static int eth_tx_sock = -1;

static void can_rx_cb(const struct device *dev, struct can_frame *frame, void *user_data)
{
	atomic_inc(&can_rx);
	/* bxCAN calls one callback per frame, so the tunnel cannot add its own filter. */
	tunnel_on_can_rx(frame);
}

static void can2_rx_cb(const struct device *dev, struct can_frame *frame, void *user_data)
{
	atomic_inc(&can2_rx);
	tunnel_on_can2_rx(frame);
}

static void can2_tx_cb(const struct device *dev, int error, void *user_data)
{
	atomic_inc(error ? &can2_tx_err : &can2_tx_ok);
}

static void can_tx_cb(const struct device *dev, int error, void *user_data)
{
	atomic_inc(error ? &can_tx_err : &can_tx_ok);
}

static void eth_rx_thread(void *a, void *b, void *c)
{
	static uint8_t buf[NET_ETH_MAX_FRAME_SIZE];

	while (true) {
		int n = zsock_recv(eth_sock, buf, sizeof(buf), 0);

		if (n < 0) {
			k_msleep(100);
			continue;
		}
		if (n >= 14 && ((buf[12] << 8) | buf[13]) == TEST_ETHERTYPE) {
			atomic_inc(&eth_rx);
		}
		tunnel_on_eth_rx(buf, n);
	}
}

K_THREAD_STACK_DEFINE(eth_rx_stack, 2048);
static struct k_thread eth_rx_data;

int test_init(void)
{
	/* Match-all filters: one for 11-bit IDs, one for 29-bit IDs. */
	const struct can_filter std = {.id = 0, .mask = 0, .flags = 0};
	const struct can_filter ext = {.id = 0, .mask = 0, .flags = CAN_FILTER_IDE};
	struct net_sockaddr_ll addr = {0};
	struct net_if *iface = bridge_iface();

	if (can_add_rx_filter(can_dev(), can_rx_cb, NULL, &std) < 0 ||
	    can_add_rx_filter(can_dev(), can_rx_cb, NULL, &ext) < 0 ||
	    can_add_rx_filter(can2_dev(), can2_rx_cb, NULL, &std) < 0 ||
	    can_add_rx_filter(can2_dev(), can2_rx_cb, NULL, &ext) < 0) {
		return -EIO;
	}
	if (!iface) {
		return -ENODEV;
	}
	eth_sock = zsock_socket(NET_AF_PACKET, NET_SOCK_RAW, net_htons(ETH_P_ALL));
	if (eth_sock < 0) {
		return -errno;
	}
	addr.sll_family = NET_AF_PACKET;
	addr.sll_ifindex = net_if_get_by_iface(iface);
	if (zsock_bind(eth_sock, (struct net_sockaddr *)&addr, sizeof(addr)) < 0) {
		return -errno;
	}
	eth_tx_sock = zsock_socket(NET_AF_PACKET, NET_SOCK_RAW, 0);
	if (eth_tx_sock < 0) {
		return -errno;
	}
	k_thread_create(&eth_rx_data, eth_rx_stack, K_THREAD_STACK_SIZEOF(eth_rx_stack),
			eth_rx_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(7), 0, K_NO_WAIT);
	return 0;
}

static int parse_count(const struct shell *sh, const char *s, uint32_t *count)
{
	*count = strtoul(s, NULL, 0);
	if (*count < 1 || *count > MAX_COUNT) {
		shell_error(sh, "count must be 1..%d", MAX_COUNT);
		return -EINVAL;
	}
	return 0;
}

static int can_send_frames(const struct shell *sh, size_t argc, char **argv,
			   const struct device *dev, can_tx_callback_t cb)
{
	const struct bench_cfg *b = bench_cfg_get();
	struct can_frame frame = {0};
	uint32_t count = 1;
	uint32_t queued = 0;
	int ret = 0;

	if (argc > 1 && parse_count(sh, argv[1], &count)) {
		return -EINVAL;
	}
	frame.id = b->can_id;
	frame.flags = b->ext_id ? CAN_FRAME_IDE : 0;
	frame.dlc = b->size;

	for (uint32_t i = 0; i < count; i++) {
		memset(frame.data, (uint8_t)i, b->size);
		ret = can_send(dev, &frame, K_MSEC(100), cb, NULL);
		if (ret) {
			break;
		}
		queued++;
		k_msleep(1);
	}
	if (ret) {
		shell_error(sh, "can_send failed: %d (no other node to ACK, or CAN stopped?)",
			    ret);
	}
	shell_print(sh, "queued %u/%u frames; see `test stats`", queued, count);
	return ret;
}

static int cmd_can_send(const struct shell *sh, size_t argc, char **argv)
{
	return can_send_frames(sh, argc, argv, can_dev(), can_tx_cb);
}

static int cmd_can2_send(const struct shell *sh, size_t argc, char **argv)
{
	return can_send_frames(sh, argc, argv, can2_dev(), can2_tx_cb);
}

static int cmd_eth_send(const struct shell *sh, size_t argc, char **argv)
{
	struct net_if *iface = bridge_iface();
	struct net_sockaddr_ll addr = {0};
	uint8_t frame[ETH_FRAME_LEN_MIN] = {0};
	uint32_t count = 1;

	if (!iface || eth_tx_sock < 0) {
		shell_error(sh, "Ethernet test socket not available");
		return -ENODEV;
	}
	if (net_bytes_from_str(frame, 6, argv[1]) < 0) {
		shell_error(sh, "bad MAC, use aa:bb:cc:dd:ee:ff");
		return -EINVAL;
	}
	if (argc > 2 && parse_count(sh, argv[2], &count)) {
		return -EINVAL;
	}
	memcpy(&frame[6], net_if_get_link_addr(iface)->addr, 6);
	frame[12] = TEST_ETHERTYPE >> 8;
	frame[13] = TEST_ETHERTYPE & 0xff;

	addr.sll_family = NET_AF_PACKET;
	addr.sll_ifindex = net_if_get_by_iface(iface);

	for (uint32_t i = 0; i < count; i++) {
		sys_put_be32(i, &frame[14]);
		if (zsock_sendto(eth_tx_sock, frame, sizeof(frame), 0,
				 (struct net_sockaddr *)&addr, sizeof(addr)) < 0) {
			atomic_inc(&eth_tx_err);
		} else {
			atomic_inc(&eth_tx_ok);
		}
		k_msleep(1);
	}
	shell_print(sh, "done; see `test stats`");
	return 0;
}

static int cmd_avtp(const struct shell *sh, size_t argc, char **argv)
{
	int line = avtp_can_selftest();

	if (line) {
		shell_error(sh, "FAIL at avtp_can_selftest.c:%d", line);
		return -EIO;
	}
	shell_print(sh, "PASS");
	return 0;
}

static int cmd_stats(const struct shell *sh, size_t argc, char **argv)
{
	shell_print(sh, "can: tx_ok=%ld tx_err=%ld rx=%ld", atomic_get(&can_tx_ok),
		    atomic_get(&can_tx_err), atomic_get(&can_rx));
	shell_print(sh, "can2: tx_ok=%ld tx_err=%ld rx=%ld", atomic_get(&can2_tx_ok),
		    atomic_get(&can2_tx_err), atomic_get(&can2_rx));
	shell_print(sh, "eth: tx_ok=%ld tx_err=%ld rx=%ld", atomic_get(&eth_tx_ok),
		    atomic_get(&eth_tx_err), atomic_get(&eth_rx));
	return 0;
}

static int cmd_clear(const struct shell *sh, size_t argc, char **argv)
{
	atomic_clear(&can_tx_ok);
	atomic_clear(&can_tx_err);
	atomic_clear(&can_rx);
	atomic_clear(&can2_tx_ok);
	atomic_clear(&can2_tx_err);
	atomic_clear(&can2_rx);
	atomic_clear(&eth_tx_ok);
	atomic_clear(&eth_tx_err);
	atomic_clear(&eth_rx);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(test_can_cmds,
	SHELL_CMD_ARG(send, NULL, "send [count]", cmd_can_send, 1, 1),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(test_can2_cmds,
	SHELL_CMD_ARG(send, NULL, "send [count]", cmd_can2_send, 1, 1),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(test_eth_cmds,
	SHELL_CMD_ARG(send, NULL, "send <dst-mac> [count]", cmd_eth_send, 2, 1),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(test_cmds,
	SHELL_CMD(can, &test_can_cmds, "CAN1 test frames", NULL),
	SHELL_CMD(can2, &test_can2_cmds, "CAN2 (test node) test frames", NULL),
	SHELL_CMD(eth, &test_eth_cmds, "Ethernet test frames", NULL),
	SHELL_CMD(avtp, NULL, "CAN <-> AVTP conversion self-test", cmd_avtp),
	SHELL_CMD(stats, NULL, "Show counters", cmd_stats),
	SHELL_CMD(clear, NULL, "Zero counters", cmd_clear),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(test, &test_cmds, "CAN / Ethernet data-path tests", NULL);
