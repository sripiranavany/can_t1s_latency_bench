/*
 * Persistent configuration (settings on NVS, in the storage_partition).
 *
 *   cfg save    store the current PLCA, MAC, CAN and bench settings
 *   cfg load    re-apply the stored settings
 *   cfg erase   delete them; devicetree defaults return after a reset
 *
 * Do not `cfg save` during a measurement run: writing flash disturbs timing.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/net/net_if.h>
#include <zephyr/settings/settings.h>
#include <zephyr/shell/shell.h>

#include "bench_cfg.h"
#include "bridge.h"

#define CFG_KEY     "tb/cfg"
#define CFG_VERSION 1

struct stored_cfg {
	uint32_t version;
	uint8_t plca_enable;
	uint8_t plca_node_id;
	uint8_t plca_node_count;
	uint8_t mac[6];
	uint32_t can_bitrate;
	uint8_t can_loopback;
	struct bench_cfg bench;
};

static int cfg_save(void)
{
	struct net_if *iface = bridge_iface();
	struct phy_plca_cfg plca;
	struct stored_cfg s;
	int ret;

	if (!iface) {
		return -ENODEV;
	}
	ret = plca_get(&plca);
	if (ret) {
		return ret;
	}
	memset(&s, 0, sizeof(s));
	s.version = CFG_VERSION;
	s.plca_enable = plca.enable;
	s.plca_node_id = plca.node_id;
	s.plca_node_count = plca.node_count;
	memcpy(s.mac, net_if_get_link_addr(iface)->addr, sizeof(s.mac));
	s.can_bitrate = can_if_bitrate();
	s.can_loopback = can_if_loopback();
	s.bench = *bench_cfg_get();

	return settings_save_one(CFG_KEY, &s, sizeof(s));
}

int cfg_store_apply(void)
{
	struct stored_cfg s;
	ssize_t len = settings_load_one(CFG_KEY, &s, sizeof(s));
	int ret;
	int first_err = 0;

	if (len != sizeof(s) || s.version != CFG_VERSION) {
		return -ENOENT;
	}

	/* Apply everything even if one item fails; report the first error. */
	ret = bridge_set_mac(s.mac);
	first_err = first_err ? first_err : ret;
	ret = plca_set(s.plca_enable, s.plca_node_id, s.plca_node_count);
	first_err = first_err ? first_err : ret;
	ret = can_if_set_bitrate(s.can_bitrate);
	first_err = first_err ? first_err : ret;
	ret = can_if_set_loopback(s.can_loopback);
	first_err = first_err ? first_err : ret;
	bench_cfg_set(&s.bench);

	return first_err;
}

int cfg_store_init(void)
{
	return settings_subsys_init();
}

static int cmd_save(const struct shell *sh, size_t argc, char **argv)
{
	int ret = cfg_save();

	if (ret) {
		shell_error(sh, "save failed: %d", ret);
	} else {
		shell_print(sh, "saved");
	}
	return ret;
}

static int cmd_load(const struct shell *sh, size_t argc, char **argv)
{
	int ret = cfg_store_apply();

	if (ret) {
		shell_error(sh, "load failed: %d%s", ret,
			    ret == -ENOENT ? " (nothing saved)" : "");
	} else {
		shell_print(sh, "loaded");
	}
	return ret;
}

static int cmd_erase(const struct shell *sh, size_t argc, char **argv)
{
	int ret = settings_delete(CFG_KEY);

	if (ret) {
		shell_error(sh, "erase failed: %d", ret);
	} else {
		shell_print(sh, "erased; reset the board to get the defaults");
	}
	return ret;
}

SHELL_STATIC_SUBCMD_SET_CREATE(cfg_cmds,
	SHELL_CMD(save, NULL, "Save current settings to flash", cmd_save),
	SHELL_CMD(load, NULL, "Apply saved settings", cmd_load),
	SHELL_CMD(erase, NULL, "Delete saved settings", cmd_erase),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(cfg, &cfg_cmds, "Persistent configuration", NULL);
