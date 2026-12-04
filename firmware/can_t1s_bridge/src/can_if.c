#include <errno.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/can.h>

#include "bridge.h"

static uint32_t cur_bitrate = DT_PROP_OR(DT_NODELABEL(can1), bitrate, 500000);
static bool cur_loopback;
static bool started;

const struct device *can_dev(void)
{
	return DEVICE_DT_GET(DT_NODELABEL(can1));
}

bool can_if_started(void)
{
	return started;
}

uint32_t can_if_bitrate(void)
{
	return cur_bitrate;
}

bool can_if_loopback(void)
{
	return cur_loopback;
}

int can_if_start(void)
{
	int ret;

	if (!device_is_ready(can_dev())) {
		return -ENODEV;
	}
	if (started) {
		return 0;
	}
	ret = can_start(can_dev());
	if (ret == 0) {
		started = true;
	}
	return ret;
}

int can_if_stop(void)
{
	int ret;

	if (!started) {
		return 0;
	}
	ret = can_stop(can_dev());
	if (ret == 0) {
		started = false;
	}
	return ret;
}

/* Bitrate and mode can only change while the controller is stopped. */
int can_if_set_bitrate(uint32_t bitrate)
{
	bool was_started = started;
	int ret;

	if (!device_is_ready(can_dev())) {
		return -ENODEV;
	}
	ret = can_if_stop();
	if (ret) {
		return ret;
	}
	ret = can_set_bitrate(can_dev(), bitrate);
	if (ret == 0) {
		cur_bitrate = bitrate;
	}
	if (was_started) {
		int r2 = can_if_start();

		ret = ret ? ret : r2;
	}
	return ret;
}

int can_if_set_loopback(bool loopback)
{
	bool was_started = started;
	int ret;

	if (!device_is_ready(can_dev())) {
		return -ENODEV;
	}
	ret = can_if_stop();
	if (ret) {
		return ret;
	}
	ret = can_set_mode(can_dev(), loopback ? CAN_MODE_LOOPBACK : CAN_MODE_NORMAL);
	if (ret == 0) {
		cur_loopback = loopback;
	}
	if (was_started) {
		int r2 = can_if_start();

		ret = ret ? ret : r2;
	}
	return ret;
}
