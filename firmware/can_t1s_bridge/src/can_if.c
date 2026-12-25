#include <errno.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>

#include "bridge.h"

LOG_MODULE_REGISTER(can_if, LOG_LEVEL_WRN);

static uint32_t cur_bitrate = DT_PROP_OR(DT_NODELABEL(can1), bitrate, 500000);
static bool cur_loopback;
static bool started;
static bool started2;

const struct device *can_dev(void)
{
	return DEVICE_DT_GET(DT_NODELABEL(can1));
}

const struct device *can2_dev(void)
{
	return DEVICE_DT_GET(DT_NODELABEL(can2));
}

bool can_if_started(void)
{
	return started;
}

bool can2_started(void)
{
	return started2;
}

uint32_t can_if_bitrate(void)
{
	return cur_bitrate;
}

bool can_if_loopback(void)
{
	return cur_loopback;
}

static int start_one(const struct device *dev, bool *is_started)
{
	int ret;

	if (!device_is_ready(dev)) {
		return -ENODEV;
	}
	if (*is_started) {
		return 0;
	}
	ret = can_start(dev);
	if (ret == 0) {
		*is_started = true;
	}
	return ret;
}

static int stop_one(const struct device *dev, bool *is_started)
{
	int ret;

	if (!*is_started) {
		return 0;
	}
	ret = can_stop(dev);
	if (ret == 0) {
		*is_started = false;
	}
	return ret;
}

static void warn_can2(const char *what, int ret)
{
	if (ret) {
		LOG_WRN("CAN2 %s failed: %d (test node only)", what, ret);
	}
}

int can_if_start(void)
{
	warn_can2("start", start_one(can2_dev(), &started2));
	return start_one(can_dev(), &started);
}

int can_if_stop(void)
{
	warn_can2("stop", stop_one(can2_dev(), &started2));
	return stop_one(can_dev(), &started);
}

/* Bitrate and mode can only change while the controllers are stopped. */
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
		warn_can2("bitrate", can_set_bitrate(can2_dev(), bitrate));
	}
	if (was_started) {
		int r2 = can_if_start();

		ret = ret ? ret : r2;
	}
	return ret;
}

int can_if_set_loopback(bool loopback)
{
	can_mode_t mode = loopback ? CAN_MODE_LOOPBACK : CAN_MODE_NORMAL;
	bool was_started = started;
	int ret;

	if (!device_is_ready(can_dev())) {
		return -ENODEV;
	}
	ret = can_if_stop();
	if (ret) {
		return ret;
	}
	ret = can_set_mode(can_dev(), mode);
	if (ret == 0) {
		cur_loopback = loopback;
		warn_can2("mode", can_set_mode(can2_dev(), mode));
	}
	if (was_started) {
		int r2 = can_if_start();

		ret = ret ? ret : r2;
	}
	return ret;
}
