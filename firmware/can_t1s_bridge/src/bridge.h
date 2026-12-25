#ifndef BRIDGE_H
#define BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/phy.h>

/* ---- PLCA (plca_cfg.c) ---- */
const struct device *plca_dev(void);
int plca_get(struct phy_plca_cfg *cfg);
/* Read-modify-write: only the fields passed as >= 0 are changed. */
int plca_set(int enable, int node_id, int node_count);
int plca_status(bool *beacon_detected);

/*
 * ---- CAN (can_if.c) ----
 * CAN1 is the bridge. CAN2 is a test node that plays the outside CAN device.
 * Bitrate, mode, start and stop apply to both; the return values and
 * can_if_started() are about CAN1, so the bridge works without CAN2.
 */
const struct device *can_dev(void);
const struct device *can2_dev(void);
bool can2_started(void);
int can_if_set_bitrate(uint32_t bitrate);
int can_if_set_loopback(bool loopback);
int can_if_start(void);
int can_if_stop(void);
bool can_if_started(void);
uint32_t can_if_bitrate(void);
bool can_if_loopback(void);

/* ---- Network interface helpers (main.c) ---- */
struct net_if *bridge_iface(void);
/* Programs the LAN865x MAC filter and the stack's link address. */
int bridge_set_mac(const uint8_t mac[6]);

/* ---- Persistent configuration (cfg_store.c) ---- */
int cfg_store_init(void);
int cfg_store_apply(void);

/* ---- Data-path tests (test_cmds.c) ---- */
int test_init(void);

/* ---- CAN over AVTP tunnel (tunnel.c) ---- */
int tunnel_init(void);
/* Called for every received CAN frame (interrupt) and Ethernet frame (thread). */
void tunnel_on_can_rx(const struct can_frame *frame);
void tunnel_on_can2_rx(const struct can_frame *frame);
void tunnel_on_eth_rx(const uint8_t *buf, size_t len);

#endif /* BRIDGE_H */
