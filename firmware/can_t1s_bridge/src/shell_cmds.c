/*
 * Terminal configuration. Commands (over the ST-LINK VCP, USART3 @115200):
 *
 *   plca show | set <node-id> <node-count> | enable | disable
 *   can  show | bitrate <bps> | mode normal|loopback | start | stop
 *   eth  mac <aa:bb:cc:dd:ee:ff> | show
 *
 * Use `cfg save` (cfg_store.c) to keep these across resets.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/shell/shell.h>

#include "bridge.h"

/* ---------------- plca ---------------- */

static int cmd_plca_show(const struct shell *sh, size_t argc, char **argv)
{
	struct phy_plca_cfg cfg;
	bool beacon = false;
	int ret = plca_get(&cfg);

	if (ret) {
		shell_error(sh, "plca_get failed: %d", ret);
		return ret;
	}
	shell_print(sh, "enable=%d node_id=%u node_count=%u burst_count=%u "
			"burst_timer=0x%02x to_timer=0x%02x",
		    cfg.enable, cfg.node_id, cfg.node_count, cfg.burst_count,
		    cfg.burst_timer, cfg.to_timer);
	if (plca_status(&beacon) == 0) {
		shell_print(sh, "beacon_detected=%d%s", beacon,
			    (cfg.enable && !beacon && cfg.node_id != 0) ?
				    "  (no coordinator seen: is a node-id 0 on the bus?)" : "");
	}
	return 0;
}

static int cmd_plca_set(const struct shell *sh, size_t argc, char **argv)
{
	int id = atoi(argv[1]);
	int count = atoi(argv[2]);
	int ret;

	if (id < 0 || id > 254 || count < 1 || count > 255) {
		shell_error(sh, "node-id 0..254, node-count 1..255");
		return -EINVAL;
	}
	ret = plca_set(-1, id, count);
	if (ret) {
		shell_error(sh, "plca_set failed: %d (node-id must be < node-count)", ret);
	}
	return ret;
}

static int cmd_plca_enable(const struct shell *sh, size_t argc, char **argv)
{
	return plca_set(1, -1, -1);
}

static int cmd_plca_disable(const struct shell *sh, size_t argc, char **argv)
{
	return plca_set(0, -1, -1);
}

SHELL_STATIC_SUBCMD_SET_CREATE(plca_cmds,
	SHELL_CMD(show, NULL, "Show PLCA config and beacon status", cmd_plca_show),
	SHELL_CMD_ARG(set, NULL, "set <node-id> <node-count> (node 0 = coordinator)",
		      cmd_plca_set, 3, 0),
	SHELL_CMD(enable, NULL, "Enable PLCA", cmd_plca_enable),
	SHELL_CMD(disable, NULL, "Disable PLCA (CSMA/CD fallback)", cmd_plca_disable),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(plca, &plca_cmds, "10BASE-T1S PLCA configuration", NULL);

/* ---------------- can ---------------- */

static int cmd_can_show(const struct shell *sh, size_t argc, char **argv)
{
	shell_print(sh, "bitrate=%u mode=%s can1=%s can2=%s", can_if_bitrate(),
		    can_if_loopback() ? "loopback" : "normal",
		    can_if_started() ? "started" : "stopped",
		    can2_started() ? "started" : "stopped");
	return 0;
}

static int cmd_can_bitrate(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t br = strtoul(argv[1], NULL, 0);
	int ret;

	if (br < 10000 || br > 1000000) {
		shell_error(sh, "classic CAN (bxCAN): 10000..1000000 bit/s");
		return -EINVAL;
	}
	ret = can_if_set_bitrate(br);
	if (ret) {
		shell_error(sh, "can_set_bitrate failed: %d", ret);
	}
	return ret;
}

static int cmd_can_mode(const struct shell *sh, size_t argc, char **argv)
{
	if (strcmp(argv[1], "normal") == 0) {
		return can_if_set_loopback(false);
	}
	if (strcmp(argv[1], "loopback") == 0) {
		return can_if_set_loopback(true);
	}
	shell_error(sh, "mode must be normal|loopback");
	return -EINVAL;
}

static int cmd_can_start(const struct shell *sh, size_t argc, char **argv)
{
	return can_if_start();
}

static int cmd_can_stop(const struct shell *sh, size_t argc, char **argv)
{
	return can_if_stop();
}

SHELL_STATIC_SUBCMD_SET_CREATE(can_cmds,
	SHELL_CMD(show, NULL, "Show CAN config", cmd_can_show),
	SHELL_CMD_ARG(bitrate, NULL, "bitrate <bps>", cmd_can_bitrate, 2, 0),
	SHELL_CMD_ARG(mode, NULL, "mode normal|loopback", cmd_can_mode, 2, 0),
	SHELL_CMD(start, NULL, "Start CAN1 and CAN2", cmd_can_start),
	SHELL_CMD(stop, NULL, "Stop CAN1 and CAN2", cmd_can_stop),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(can, &can_cmds, "CAN (bxCAN) configuration", NULL);

/* ---------------- eth ---------------- */

static int cmd_eth_show(const struct shell *sh, size_t argc, char **argv)
{
	struct net_if *iface = bridge_iface();
	struct net_linkaddr *la;

	if (!iface) {
		shell_error(sh, "no interface");
		return -ENODEV;
	}
	la = net_if_get_link_addr(iface);
	shell_print(sh, "up=%d carrier=%d mac=%02x:%02x:%02x:%02x:%02x:%02x",
		    net_if_is_up(iface), net_if_is_carrier_ok(iface),
		    la->addr[0], la->addr[1], la->addr[2], la->addr[3], la->addr[4],
		    la->addr[5]);
	return 0;
}

static int cmd_eth_mac(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t mac[6];
	int ret;

	/* Accept aa:bb:cc:dd:ee:ff */
	if (net_bytes_from_str(mac, sizeof(mac), argv[1]) < 0) {
		shell_error(sh, "bad MAC, use aa:bb:cc:dd:ee:ff");
		return -EINVAL;
	}
	if (mac[0] & 0x01) {
		shell_error(sh, "multicast MAC not allowed");
		return -EINVAL;
	}
	ret = bridge_set_mac(mac);
	if (ret) {
		shell_error(sh, "set MAC failed: %d", ret);
	}
	return ret;
}

SHELL_STATIC_SUBCMD_SET_CREATE(eth_cmds,
	SHELL_CMD(show, NULL, "Show interface state and MAC", cmd_eth_show),
	SHELL_CMD_ARG(mac, NULL, "mac <aa:bb:cc:dd:ee:ff>", cmd_eth_mac, 2, 0),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(eth, &eth_cmds, "Ethernet configuration", NULL);
