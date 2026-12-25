/*
 * CAN <-> 10BASE-T1S (PLCA) bridge for the latency/jitter test bed.
 *
 * Brings up the LAN865x interface and the CAN controller, exposes runtime
 * configuration through the shell (shell_cmds.c) and tunnels CAN over AVTP
 * ACF-CAN (tunnel.c). The bench instrumentation is added in a later phase.
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <errno.h>
#include <string.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/ethernet_mgmt.h>
#include <zephyr/net/net_if.h>

#include "bridge.h"

LOG_MODULE_REGISTER(bridge, LOG_LEVEL_INF);

struct net_if *bridge_iface(void)
{
	return net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET));
}

int bridge_set_mac(const uint8_t mac[6])
{
	struct net_if *iface = bridge_iface();
	struct ethernet_req_params params = {0};
	int ret, up_ret;

	if (!iface) {
		return -ENODEV;
	}
	memcpy(params.mac_address.addr, mac, 6);

	/* The MAC can only be changed while the interface is down. */
	ret = net_if_down(iface);
	if (ret && ret != -EALREADY) {
		return ret;
	}
	ret = net_mgmt(NET_REQUEST_ETHERNET_SET_MAC_ADDRESS, iface, &params, sizeof(params));
	up_ret = net_if_up(iface);

	return ret ? ret : up_ret;
}

int main(void)
{
	struct net_if *iface = bridge_iface();
	int ret;

	if (!iface) {
		LOG_ERR("no Ethernet interface (LAN865x not probed?)");
	} else {
		LOG_INF("iface %p up=%d", iface, net_if_is_up(iface));
	}

	ret = can_if_start();
	if (ret) {
		LOG_ERR("CAN start failed: %d", ret);
	} else {
		LOG_INF("CAN started at %u bit/s", can_if_bitrate());
	}

	ret = test_init();
	if (ret) {
		LOG_ERR("test path init failed: %d", ret);
	}

	ret = tunnel_init();
	if (ret) {
		LOG_ERR("tunnel init failed: %d", ret);
	}

	ret = cfg_store_init();
	if (ret) {
		LOG_ERR("settings init failed: %d", ret);
	} else {
		ret = cfg_store_apply();
		if (ret == -ENOENT) {
			LOG_INF("no saved config, using defaults");
		} else if (ret) {
			LOG_ERR("applying saved config failed: %d", ret);
		} else {
			LOG_INF("saved config applied");
		}
	}

	LOG_INF("ready: use `plca`, `can`, `eth`, `bench`, `test`, `bridge`, `cfg`");
	return 0;
}
