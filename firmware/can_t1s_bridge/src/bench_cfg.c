/*
 * Measurement configuration, set from the shell:
 *
 *   bench show
 *   bench role autonomous|measurement
 *   bench dir can2eth|eth2can|both
 *   bench count <n>          0 = until stopped
 *   bench period <us>        gap between generated frames
 *   bench size <0..8>        CAN payload bytes
 *   bench id <id> [ext]      CAN ID of generated frames
 *   bench warmup <n>         frames excluded from statistics
 *   bench output none|summary|csv|raw
 *   bench marker on|off      marker GPIOs for logic-analyzer timing
 *   bench reset              back to defaults
 *
 * This only holds and validates the settings; the generator and recorder that
 * consume them come with the AVTP forwarding phase. Output is produced after a
 * run, never during it, so printing does not disturb the timing.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/shell/shell.h>

#include "bench_cfg.h"

#define MIN_PERIOD_US 100U /* below this the T1S link / CAN bus cannot keep up anyway */

#define BENCH_DEFAULTS                                                                             \
	{                                                                                          \
		.role = BENCH_ROLE_AUTONOMOUS,                                                     \
		.dir = BENCH_DIR_BOTH,                                                             \
		.output = BENCH_OUT_SUMMARY,                                                       \
		.count = 1000,                                                                     \
		.period_us = 10000,                                                                \
		.size = 8,                                                                         \
		.can_id = 0x123,                                                                   \
		.ext_id = false,                                                                   \
		.marker = false,                                                                   \
		.warmup = 10,                                                                      \
	}

static const struct bench_cfg defaults = BENCH_DEFAULTS;
static struct bench_cfg cfg = BENCH_DEFAULTS;

const struct bench_cfg *bench_cfg_get(void)
{
	return &cfg;
}

void bench_cfg_set(const struct bench_cfg *new_cfg)
{
	cfg = *new_cfg;
}

static const char *const role_s[] = {"autonomous", "measurement"};
static const char *const dir_s[] = {"can2eth", "eth2can", "both"};
static const char *const out_s[] = {"none", "summary", "csv", "raw"};

static int parse_enum(const char *s, const char *const *names, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (strcmp(s, names[i]) == 0) {
			return (int)i;
		}
	}
	return -1;
}

static int cmd_show(const struct shell *sh, size_t argc, char **argv)
{
	shell_print(sh, "role=%s dir=%s output=%s", role_s[cfg.role], dir_s[cfg.dir],
		    out_s[cfg.output]);
	shell_print(sh, "count=%u%s period=%u us size=%u B id=0x%x (%s) warmup=%u marker=%s",
		    cfg.count, cfg.count ? "" : " (until stopped)", cfg.period_us, cfg.size,
		    cfg.can_id, cfg.ext_id ? "29-bit" : "11-bit", cfg.warmup,
		    cfg.marker ? "on" : "off");
	return 0;
}

static int cmd_role(const struct shell *sh, size_t argc, char **argv)
{
	int v = parse_enum(argv[1], role_s, ARRAY_SIZE(role_s));

	if (v < 0) {
		shell_error(sh, "role must be autonomous|measurement");
		return -EINVAL;
	}
	cfg.role = v;
	return 0;
}

static int cmd_dir(const struct shell *sh, size_t argc, char **argv)
{
	int v = parse_enum(argv[1], dir_s, ARRAY_SIZE(dir_s));

	if (v < 0) {
		shell_error(sh, "dir must be can2eth|eth2can|both");
		return -EINVAL;
	}
	cfg.dir = v;
	return 0;
}

static int cmd_output(const struct shell *sh, size_t argc, char **argv)
{
	int v = parse_enum(argv[1], out_s, ARRAY_SIZE(out_s));

	if (v < 0) {
		shell_error(sh, "output must be none|summary|csv|raw");
		return -EINVAL;
	}
	cfg.output = v;
	return 0;
}

static int cmd_count(const struct shell *sh, size_t argc, char **argv)
{
	cfg.count = strtoul(argv[1], NULL, 0);
	return 0;
}

static int cmd_period(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t us = strtoul(argv[1], NULL, 0);

	if (us < MIN_PERIOD_US) {
		shell_error(sh, "period must be >= %u us", MIN_PERIOD_US);
		return -EINVAL;
	}
	cfg.period_us = us;
	return 0;
}

static int cmd_size(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long n = strtoul(argv[1], NULL, 0);

	if (n > 8) {
		shell_error(sh, "classic CAN payload is 0..8 bytes");
		return -EINVAL;
	}
	cfg.size = n;
	return 0;
}

static int cmd_id(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t id = strtoul(argv[1], NULL, 0);
	bool ext = (argc > 2) && strcmp(argv[2], "ext") == 0;

	if (argc > 2 && !ext) {
		shell_error(sh, "second argument must be `ext` or omitted");
		return -EINVAL;
	}
	if (id > (ext ? 0x1FFFFFFFU : 0x7FFU)) {
		shell_error(sh, "id out of range for %s", ext ? "29-bit" : "11-bit");
		return -EINVAL;
	}
	cfg.can_id = id;
	cfg.ext_id = ext;
	return 0;
}

static int cmd_warmup(const struct shell *sh, size_t argc, char **argv)
{
	cfg.warmup = strtoul(argv[1], NULL, 0);
	return 0;
}

static int cmd_marker(const struct shell *sh, size_t argc, char **argv)
{
	if (strcmp(argv[1], "on") == 0) {
		cfg.marker = true;
	} else if (strcmp(argv[1], "off") == 0) {
		cfg.marker = false;
	} else {
		shell_error(sh, "marker must be on|off");
		return -EINVAL;
	}
	return 0;
}

static int cmd_reset(const struct shell *sh, size_t argc, char **argv)
{
	cfg = defaults;
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(bench_cmds,
	SHELL_CMD(show, NULL, "Show measurement config", cmd_show),
	SHELL_CMD_ARG(role, NULL, "role autonomous|measurement", cmd_role, 2, 0),
	SHELL_CMD_ARG(dir, NULL, "dir can2eth|eth2can|both", cmd_dir, 2, 0),
	SHELL_CMD_ARG(count, NULL, "count <n> (0 = until stopped)", cmd_count, 2, 0),
	SHELL_CMD_ARG(period, NULL, "period <us> between frames", cmd_period, 2, 0),
	SHELL_CMD_ARG(size, NULL, "size <0..8> CAN payload bytes", cmd_size, 2, 0),
	SHELL_CMD_ARG(id, NULL, "id <id> [ext]", cmd_id, 2, 1),
	SHELL_CMD_ARG(warmup, NULL, "warmup <n> frames excluded from stats", cmd_warmup, 2, 0),
	SHELL_CMD_ARG(output, NULL, "output none|summary|csv|raw", cmd_output, 2, 0),
	SHELL_CMD_ARG(marker, NULL, "marker on|off (logic-analyzer GPIOs)", cmd_marker, 2, 0),
	SHELL_CMD(reset, NULL, "Restore defaults", cmd_reset),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(bench, &bench_cmds, "Measurement configuration", NULL);
