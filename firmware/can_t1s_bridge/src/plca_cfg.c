#include <errno.h>
#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/net/phy.h>

#include "bridge.h"

#define T1S_PHY_NODE DT_NODELABEL(t1s_phy)

const struct device *plca_dev(void)
{
	return DEVICE_DT_GET(T1S_PHY_NODE);
}

int plca_get(struct phy_plca_cfg *cfg)
{
	const struct device *phy = plca_dev();

	if (!device_is_ready(phy)) {
		return -ENODEV;
	}
	memset(cfg, 0, sizeof(*cfg));
	return phy_get_plca_cfg(phy, cfg);
}

int plca_set(int enable, int node_id, int node_count)
{
	struct phy_plca_cfg cfg;
	int ret = plca_get(&cfg);

	if (ret) {
		return ret;
	}
	if (enable >= 0) {
		cfg.enable = !!enable;
	}
	if (node_id >= 0) {
		cfg.node_id = node_id;
	}
	if (node_count >= 0) {
		cfg.node_count = node_count;
	}
	/* PLCA rule: the coordinator (node 0) must know the node count. */
	if (cfg.node_id >= cfg.node_count && cfg.node_count != 0) {
		return -EINVAL;
	}
	return phy_set_plca_cfg(plca_dev(), &cfg);
}

int plca_status(bool *beacon_detected)
{
	return phy_get_plca_sts(plca_dev(), beacon_detected);
}
