/*
 * CAN over AVTP tunnel, one direction per board:
 *
 *   bridge start tx <dst-mac>   CAN1 -> AVTP -> Ethernet
 *   bridge start rx [check]     Ethernet -> AVTP -> CAN1
 *   bridge gen [count]          numbered test frames (tx board)
 *   bridge stop
 *   bridge stats                per-step counters, to see where a frame was lost
 *
 * Test frames enter through CAN2, wired to the same bus as CAN1. On the rx board
 * CAN2 receives what CAN1 sends, as the target device would. In CAN loopback mode
 * there is no bus, so CAN1 sends the test frames to itself and CAN2 is unused.
 *
 * One direction per board also means a frame can never be echoed back, even
 * with CAN in loopback mode.
 *
 * T1S does not retransmit. Loss is found with the AVTP sequence number (8 bits)
 * and, with `check`, a 32-bit counter in the CAN payload written by `bridge gen`.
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
#include <zephyr/sys/byteorder.h>

#include "avtp_can.h"
#include "bench_cfg.h"
#include "bridge.h"
#include "seq_track.h"

#define ETH_HDR_LEN 14
#define ETH_FRAME_LEN_MIN 60
#define CAN_QUEUE_LEN 64
#define CAN_SEND_TIMEOUT K_MSEC(100)
#define PAYLOAD_XOR 0xA5A5A5A5U /* second payload word = counter ^ this */

BUILD_ASSERT(ETH_HDR_LEN + AVTP_CAN_PDU_MAX <= ETH_FRAME_LEN_MIN);

enum tunnel_mode {
	TUNNEL_OFF,
	TUNNEL_TX,
	TUNNEL_RX,
};

static atomic_t mode = ATOMIC_INIT(TUNNEL_OFF);
static bool check_payload;
static uint8_t dst_mac[6];
static int tx_sock = -1;
static uint8_t tx_seq;

/* tx board */
static atomic_t gen_ok, gen_err, can_rx, queue_full, avtp_tx, avtp_tx_err;
/* rx board */
static atomic_t avtp_rx, avtp_bad, can_tx, can_tx_err, can2_rx;
static struct seq_track avtp_track;

/* Checks frames from `bridge gen`, once after AVTP and once on CAN2. */
struct payload_check {
	struct seq_track track;
	atomic_t data_err;
};
static struct payload_check avtp_check, can2_check;

static atomic_t gen_running;
static uint32_t gen_count;

K_MSGQ_DEFINE(can_queue, sizeof(struct can_frame), CAN_QUEUE_LEN, 4);
K_SEM_DEFINE(gen_sem, 0, 1);

/* ---------------- CAN -> AVTP ---------------- */

/* Runs in the CAN interrupt. */
void tunnel_on_can_rx(const struct can_frame *frame)
{
	if (atomic_get(&mode) != TUNNEL_TX) {
		return;
	}
	atomic_inc(&can_rx);
	if (k_msgq_put(&can_queue, frame, K_NO_WAIT)) {
		atomic_inc(&queue_full);
	}
}

static int send_frame(const struct can_frame *frame)
{
	struct net_if *iface = bridge_iface();
	struct net_sockaddr_ll addr = {0};
	uint8_t buf[ETH_FRAME_LEN_MIN] = {0};
	const uint8_t *src = net_if_get_link_addr(iface)->addr;
	int len;

	memcpy(&buf[0], dst_mac, 6);
	memcpy(&buf[6], src, 6);
	sys_put_be16(AVTP_ETHERTYPE, &buf[12]);

	/* Stream ID: our MAC followed by a 16-bit stream number, always 0. */
	len = avtp_can_pack(&buf[ETH_HDR_LEN], sizeof(buf) - ETH_HDR_LEN, frame,
			    sys_get_be48(src) << 16, tx_seq);
	if (len < 0) {
		return len;
	}
	addr.sll_family = NET_AF_PACKET;
	addr.sll_ifindex = net_if_get_by_iface(iface);
	if (zsock_sendto(tx_sock, buf, sizeof(buf), 0, (struct net_sockaddr *)&addr,
			 sizeof(addr)) < 0) {
		return -errno;
	}
	/* Only count frames handed over, so a gap means loss after this point. */
	tx_seq++;
	return 0;
}

static void tx_thread(void *a, void *b, void *c)
{
	struct can_frame frame;

	while (true) {
		/* k_msgq_purge() wakes this thread with an error and no frame. */
		if (k_msgq_get(&can_queue, &frame, K_FOREVER) == 0 &&
		    atomic_get(&mode) == TUNNEL_TX) {
			atomic_inc(send_frame(&frame) ? &avtp_tx_err : &avtp_tx);
		}
	}
}

/* ---------------- AVTP -> CAN ---------------- */

static void can_tx_cb(const struct device *dev, int error, void *user_data)
{
	atomic_inc(error ? &can_tx_err : &can_tx);
}

static void check_frame(struct payload_check *c, const struct can_frame *frame)
{
	uint32_t counter = sys_get_be32(&frame->data[0]);

	if (frame->dlc != 8 || sys_get_be32(&frame->data[4]) != (counter ^ PAYLOAD_XOR)) {
		atomic_inc(&c->data_err);
		return;
	}
	seq_track_update(&c->track, counter, UINT32_MAX);
}

/* Runs in the CAN interrupt. */
void tunnel_on_can2_rx(const struct can_frame *frame)
{
	/* In loopback mode CAN2 is not connected to CAN1. */
	if (atomic_get(&mode) != TUNNEL_RX || can_if_loopback()) {
		return;
	}
	atomic_inc(&can2_rx);
	if (check_payload) {
		check_frame(&can2_check, frame);
	}
}

/* Runs in the Ethernet receive thread. */
void tunnel_on_eth_rx(const uint8_t *buf, size_t len)
{
	struct can_frame frame;
	uint64_t stream_id;
	uint32_t seq;

	if (atomic_get(&mode) != TUNNEL_RX || len < ETH_HDR_LEN ||
	    sys_get_be16(&buf[12]) != AVTP_ETHERTYPE) {
		return;
	}
	if (avtp_can_unpack(&buf[ETH_HDR_LEN], len - ETH_HDR_LEN, &frame, &stream_id, &seq)) {
		atomic_inc(&avtp_bad);
		return;
	}
	atomic_inc(&avtp_rx);
	seq_track_update(&avtp_track, seq, UINT8_MAX);
	if (check_payload) {
		check_frame(&avtp_check, &frame);
	}
	if (can_send(can_dev(), &frame, CAN_SEND_TIMEOUT, can_tx_cb, NULL)) {
		atomic_inc(&can_tx_err);
	}
}

/* ---------------- test frame generator ---------------- */

static void gen_tx_cb(const struct device *dev, int error, void *user_data)
{
	atomic_inc(error ? &gen_err : &gen_ok);
}

static void gen_thread(void *a, void *b, void *c)
{
	while (true) {
		k_sem_take(&gen_sem, K_FOREVER);

		const struct bench_cfg *cfg = bench_cfg_get();
		const struct device *dev = can_if_loopback() ? can_dev() : can2_dev();
		struct can_frame frame = {
			.id = cfg->can_id,
			.flags = cfg->ext_id ? CAN_FRAME_IDE : 0,
			.dlc = 8,
		};

		for (uint32_t i = 0; (gen_count == 0 || i < gen_count) &&
				     atomic_get(&mode) == TUNNEL_TX; i++) {
			sys_put_be32(i, &frame.data[0]);
			sys_put_be32(i ^ PAYLOAD_XOR, &frame.data[4]);
			if (can_send(dev, &frame, CAN_SEND_TIMEOUT, gen_tx_cb, NULL)) {
				atomic_inc(&gen_err);
			}
			k_usleep(cfg->period_us);
		}
		atomic_clear(&gen_running);
	}
}

/* ---------------- setup and shell ---------------- */

/* Above the shell; the generator is below the data path. */
K_THREAD_STACK_DEFINE(tunnel_tx_stack, 2048);
K_THREAD_STACK_DEFINE(tunnel_gen_stack, 1024);
static struct k_thread tx_data, gen_data;

int tunnel_init(void)
{
	if (!bridge_iface()) {
		return -ENODEV;
	}
	/* Protocol 0 = send-only; receiving uses the socket in test_cmds.c. */
	tx_sock = zsock_socket(NET_AF_PACKET, NET_SOCK_RAW, 0);
	if (tx_sock < 0) {
		return -errno;
	}
	k_thread_create(&tx_data, tunnel_tx_stack, K_THREAD_STACK_SIZEOF(tunnel_tx_stack), tx_thread, NULL,
			NULL, NULL, K_PRIO_PREEMPT(6), 0, K_NO_WAIT);
	k_thread_name_set(&tx_data, "tunnel_tx");
	k_thread_create(&gen_data, tunnel_gen_stack, K_THREAD_STACK_SIZEOF(tunnel_gen_stack), gen_thread, NULL,
			NULL, NULL, K_PRIO_PREEMPT(8), 0, K_NO_WAIT);
	k_thread_name_set(&gen_data, "tunnel_gen");
	return 0;
}

static void stop_and_clear(void)
{
	atomic_t *const counters[] = {&gen_ok,  &gen_err,  &can_rx, &queue_full, &avtp_tx,
				      &avtp_tx_err, &avtp_rx, &avtp_bad, &can_tx, &can_tx_err,
				      &can2_rx};

	atomic_set(&mode, TUNNEL_OFF);
	while (atomic_get(&gen_running)) {
		k_msleep(1);
	}
	k_msleep(10); /* let frames already in the data path finish */
	k_msgq_purge(&can_queue);

	ARRAY_FOR_EACH(counters, i) {
		atomic_clear(counters[i]);
	}
	tx_seq = 0;
	avtp_track = (struct seq_track){0};
	/* The generator starts at 0, so a lost first frame is noticed too. */
	avtp_check = (struct payload_check){.track.synced = true};
	can2_check = (struct payload_check){.track.synced = true};
}

static int cmd_start_tx(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t mac[6];

	if (tx_sock < 0) {
		shell_error(sh, "no Ethernet interface");
		return -ENODEV;
	}
	if (net_bytes_from_str(mac, sizeof(mac), argv[1]) < 0) {
		shell_error(sh, "bad MAC, use aa:bb:cc:dd:ee:ff");
		return -EINVAL;
	}
	if (memcmp(mac, net_if_get_link_addr(bridge_iface())->addr, 6) == 0) {
		shell_error(sh, "that is this board's own MAC");
		return -EINVAL;
	}
	stop_and_clear();
	memcpy(dst_mac, mac, 6);
	atomic_set(&mode, TUNNEL_TX);
	return 0;
}

static int cmd_start_rx(const struct shell *sh, size_t argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "check") != 0) {
		shell_error(sh, "usage: bridge start rx [check]");
		return -EINVAL;
	}
	stop_and_clear();
	check_payload = argc > 1;
	atomic_set(&mode, TUNNEL_RX);
	return 0;
}

/* Keeps the counters, so they can still be read. */
static int cmd_stop(const struct shell *sh, size_t argc, char **argv)
{
	atomic_set(&mode, TUNNEL_OFF);
	return 0;
}

static int cmd_gen(const struct shell *sh, size_t argc, char **argv)
{
	const struct bench_cfg *cfg = bench_cfg_get();
	uint32_t count = cfg->count;

	if (argc > 1) {
		char *end;

		count = strtoul(argv[1], &end, 0);
		if (*end != '\0' || end == argv[1]) {
			shell_error(sh, "count must be a number, 0 = until `bridge stop`");
			return -EINVAL;
		}
	}
	if (atomic_get(&mode) != TUNNEL_TX) {
		shell_error(sh, "run `bridge start tx <dst-mac>` first");
		return -EINVAL;
	}
	if (!can_if_started() || (!can_if_loopback() && !can2_started())) {
		shell_error(sh, "CAN is stopped, see `can show`");
		return -EINVAL;
	}
	if (cfg->size != 8) {
		shell_error(sh, "needs `bench size 8` (counter + check word)");
		return -EINVAL;
	}
	/* The payload counter starts at 0, so each run needs fresh counters. */
	if (atomic_get(&gen_ok) || atomic_get(&gen_err) || !atomic_cas(&gen_running, 0, 1)) {
		shell_error(sh, "already used: run `bridge start` again, rx board first");
		return -EBUSY;
	}
	gen_count = count;
	k_sem_give(&gen_sem);
	shell_print(sh, "sending %u frames from %s, one per %u us; see `bridge stats`", count,
		    can_if_loopback() ? "CAN1 (loopback)" : "CAN2", cfg->period_us);
	return 0;
}

static int cmd_stats(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const names[] = {"off", "tx", "rx"};

	shell_print(sh, "mode=%s generator=%s", names[atomic_get(&mode)],
		    atomic_get(&gen_running) ? "running" : "idle");
	shell_print(sh, "tx: generated=%ld gen_err=%ld", atomic_get(&gen_ok),
		    atomic_get(&gen_err));
	shell_print(sh, "tx: can_received=%ld queue_full=%ld can_overrun=%u",
		    atomic_get(&can_rx), atomic_get(&queue_full),
		    can_stats_get_rx_overruns(can_dev()));
	shell_print(sh, "tx: avtp_sent=%ld avtp_err=%ld", atomic_get(&avtp_tx),
		    atomic_get(&avtp_tx_err));
	shell_print(sh, "rx: avtp_received=%ld bad=%ld seq_lost=%u seq_order=%u",
		    atomic_get(&avtp_rx), atomic_get(&avtp_bad), avtp_track.lost,
		    avtp_track.order);
	shell_print(sh, "rx: can_sent=%ld can_err=%ld", atomic_get(&can_tx),
		    atomic_get(&can_tx_err));
	if (check_payload) {
		shell_print(sh, "rx: payload_lost=%u payload_order=%u data_err=%ld",
			    avtp_check.track.lost, avtp_check.track.order,
			    atomic_get(&avtp_check.data_err));
	}
	if (can_if_loopback()) {
		return 0;
	}
	shell_print(sh, "rx: can2_received=%ld can2_overrun=%u", atomic_get(&can2_rx),
		    can_stats_get_rx_overruns(can2_dev()));
	if (check_payload) {
		shell_print(sh, "rx: can2_lost=%u can2_order=%u can2_data_err=%ld",
			    can2_check.track.lost, can2_check.track.order,
			    atomic_get(&can2_check.data_err));
	}
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(bridge_start_cmds,
	SHELL_CMD_ARG(tx, NULL, "tx <dst-mac>: CAN to Ethernet", cmd_start_tx, 2, 0),
	SHELL_CMD_ARG(rx, NULL, "rx [check]: Ethernet to CAN; check = verify `bridge gen` data",
		      cmd_start_rx, 1, 1),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(bridge_cmds,
	SHELL_CMD(start, &bridge_start_cmds, "Zero counters and start", NULL),
	SHELL_CMD(stop, NULL, "Stop, keep counters", cmd_stop),
	SHELL_CMD_ARG(gen, NULL, "gen [count]: send numbered test frames", cmd_gen, 1, 1),
	SHELL_CMD(stats, NULL, "Show counters for each step", cmd_stats),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(bridge, &bridge_cmds, "CAN over AVTP tunnel", NULL);
