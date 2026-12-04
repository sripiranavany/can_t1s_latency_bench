# can_t1s_bridge

Zephyr firmware for the CAN-over-10BASE-T1S latency/jitter test bed. It targets the NUCLEO-F439ZI with a MikroE Two-Wire ETH Click (LAN8651, 10BASE-T1S + PLCA) and the on-chip bxCAN (CAN1). The plan is to tunnel CAN over IEEE 1722 (AVTP ACF-CAN) with Open1722.

## Status

| Area | State |
|---|---|
| LAN865x bring-up, PLCA readout | Builds; checked on one board |
| Two-node PLCA (beacon) | Not yet tested |
| CAN1 control, shell (`plca`, `can`, `eth`, `bench`) | Builds; partly checked on one board |
| Data-path tests (`test`) | Builds, **not yet tested on hardware** |
| Settings persistence (`cfg`) | Builds, **not yet tested on hardware** |
| Open1722 / AVTP ACF-CAN forwarding | Not started |
| Bench instrumentation (markers, timestamps, stats) | Not started |

This directory is separate from `host-tools/with-click-shield/`, which is left untouched as the reference prototype.

## Layout

```
CMakeLists.txt
prj.conf
boards/nucleo_f439zi.overlay   SPI2 + LAN865x + PLCA defaults + CAN1 + settings partition
src/main.c                     bring-up, MAC setting, loads saved config
src/bridge.h                   shared declarations
src/plca_cfg.c                 PLCA get/set wrapper (phy_*_plca_cfg)
src/can_if.c                   CAN start/stop/bitrate/mode wrapper
src/shell_cmds.c               plca / can / eth shell commands
src/bench_cfg.c, bench_cfg.h   measurement settings (bench commands)
src/cfg_store.c                persistent settings (cfg commands)
src/test_cmds.c                CAN / Ethernet data-path tests (test commands)
```

## Wiring (SPI2)

Same pins as socket 3 of the MikroE Click Shield for Nucleo-144; set the socket's logic-level switch to 3V3.

| Click pin | STM32 |
|---|---|
| SCK | PD3 |
| MISO | PC2 |
| MOSI | PC3 |
| CS | PC9 |
| RST | PC8 |
| INT | PD2 |
| 3V3 / GND | - |

CAN1: PD1 = TX, PD0 = RX, to an external transceiver (MCP2562 on the carrier PCB). bxCAN is classic CAN only, 1 Mbit/s max.

RST is not on PH1, so the HSE crystal clock stays, which matters for timing.

### CAN SPE CARRIER PCB

The carrier uses different pins (SPI3). Set `USE_CARRIER_PCB` to `1` in `boards/nucleo_f439zi.overlay` and rebuild. The pins match ST UM1974 Rev 11, Table 21 (J7 = CN11, J8 = CN12). Not yet tested on hardware.

| Click pin | STM32 |
|---|---|
| SCK | PC10 |
| MISO | PC11 |
| MOSI | PC12 |
| CS | PD2 |
| RST | PC9 |
| INT | PC8 |

PC8, PC9 and PD2 carry different signals in the two setups, so do not run a build on the other setup's hardware.

## Build and flash

```
west build -b nucleo_f439zi -p always firmware/can_t1s_bridge
west flash
```

## Shell

Connect to the ST-LINK virtual COM port at 115200 8N1 (for example `picocom -b 115200 /dev/ttyACM0`).

| Command | Purpose |
|---|---|
| `plca show` | PLCA config and beacon status |
| `plca set <node-id> <node-count>` | Node 0 is the coordinator. The node-id must be below the node-count |
| `plca enable` / `plca disable` | Enable PLCA / fall back to CSMA/CD |
| `can show` | Bitrate, mode, state |
| `can bitrate <bps>` | 10000 to 1000000 |
| `can mode normal\|loopback` | Controller mode |
| `can start` / `can stop` | Start or stop the controller |
| `eth show` | Interface state and MAC |
| `eth mac <aa:bb:cc:dd:ee:ff>` | Set the MAC; briefly takes the interface down |

### Measurement settings

These are stored and validated now; the generator and recorder that use them come with the AVTP forwarding phase. Output is produced after a run, never during it, so printing does not disturb timing.

| Command | Purpose |
|---|---|
| `bench show` | Show all measurement settings |
| `bench role autonomous\|measurement` | Autonomous only forwards; measurement also generates frames and records timestamps |
| `bench dir can2eth\|eth2can\|both` | Forwarding direction |
| `bench count <n>` | Number of frames, 0 = until stopped |
| `bench period <us>` | Gap between generated frames, minimum 100 us |
| `bench size <0..8>` | CAN payload bytes |
| `bench id <id> [ext]` | CAN ID, 11-bit by default or 29-bit with `ext` |
| `bench warmup <n>` | Leading frames excluded from statistics |
| `bench output none\|summary\|csv\|raw` | Result format dumped after the run |
| `bench marker on\|off` | Marker GPIOs for logic-analyzer timing |
| `bench reset` | Restore defaults |

### Persistent settings

| Command | Purpose |
|---|---|
| `cfg save` | Store PLCA, MAC, CAN bitrate/mode and `bench` settings; applied at every boot |
| `cfg load` | Re-apply the stored settings |
| `cfg erase` | Delete them; defaults return after a reset |

Settings live in flash at `0x08100000` (32 KB). Do not save during a measurement run.

### Data-path tests

| Command | Purpose |
|---|---|
| `test can send [count]` | Send CAN frames using the `bench id` and `bench size` settings |
| `test eth send <dst-mac> [count]` | Send EtherType `0x88b5` frames |
| `test stats` / `test clear` | Show / zero TX and RX counters |

- **One board, CAN:** `can mode loopback`, `test can send 10`, `test stats`: expect `tx_ok=10 rx=10`. This checks the controller only, not the transceiver or wiring.
- **Two boards, CAN:** `can mode normal` on both; send on one and check `rx` on the other. With no other node to acknowledge, sends fail.
- **Two boards, Ethernet:** `test eth send <other board's MAC> 100`, then check `eth: rx` on the other board.

## First two-node test

| Step | Board A | Board B |
|---|---|---|
| 1 | `plca set 0 2` | `plca set 1 2` |
| 2 | `eth mac 02:00:00:00:00:00` | `eth mac 02:00:00:00:00:01` |
| 3 | `plca show` | `plca show`: expect `beacon_detected=1` |

Both boards are wired to the same two-wire segment, with the bus terminated at each end.

## Known caveats

- Built against Zephyr 4.4.99.
- Every board needs its own MAC and PLCA node-id; the overlay defaults are identical.
- Logging is kept light on purpose, because logging during a measurement run perturbs timing.
