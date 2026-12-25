cmake_minimum_required(VERSION 3.20.0)

# boards/nucleo_f439zi.overlay (Arduino wiring + CAN1) is applied automatically.
# Open1722 wrapper; its source is expected in deps/open1722 (see README.md).
list(APPEND ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/../../modules/open1722)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(can_t1s_bridge)

target_sources(app PRIVATE
	src/main.c
	src/plca_cfg.c
	src/can_if.c
	src/shell_cmds.c
	src/bench_cfg.c
	src/cfg_store.c
	src/test_cmds.c
	src/avtp_can.c
	src/tunnel.c
	src/avtp_can_selftest.c
)
target_include_directories(app PRIVATE src)
