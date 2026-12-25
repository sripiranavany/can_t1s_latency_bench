# can_t1s_bridge

Zephyr firmware for the CAN-over-10BASE-T1S latency/jitter test bed. It targets the NUCLEO-F439ZI with a MikroE Two-Wire ETH Click (LAN8651, 10BASE-T1S + PLCA) and the on-chip bxCAN (CAN1). The plan is to tunnel CAN over IEEE 1722 (AVTP ACF-CAN) with Open1722.

## Status

| Area | State |
|---|---|
| LAN865x bring-up, PLCA readout | Builds; checked on one board |
| Two-node PLCA (beacon), raw Ethernet A to B | Works on two boards |
| Receiving before the first send | Fixed by Zephyr patch 0003; confirmed on both boards (see `docs/debugging-two-node-bringup.md`) |
| CAN1 control, shell (`plca`, `can`, `eth`, `bench`) | Builds; partly checked on one board |
| Data-path tests (`test`) | Builds, **not yet tested on hardware** |
| Settings persistence (`cfg`) | Builds, **not yet tested on hardware** |
| Open1722 module, CAN <-> AVTP conversion | Builds, **not yet tested on hardware** |
| CAN2 as test node | Controller works in loopback on both boards; pins and real CAN wiring **not yet tested** |
| CAN over AVTP tunnel (`bridge`), one direction per board | Works on two boards with CAN in loopback, no errors: A to B 100000 of 100000 frames, B to A 1000 of 1000 (one frame per ms). Real CAN wiring **not yet tested** |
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
src/avtp_can.c, avtp_can.h     CAN frame <-> AVTP (NTSCF + ACF-CAN) conversion
src/avtp_can_selftest.c        checks for the conversion (test avtp)
src/tunnel.c                   CAN over AVTP tunnel and its counters (bridge commands)
src/seq_track.h                finds gaps in sequence numbers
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

Both CAN controllers need an external transceiver (MCP2562 on the carrier PCB). bxCAN is classic CAN only, 1 Mbit/s max.

| Signal | Click Shield build | Carrier / wired build |
|---|---|---|
| CAN1 TX | PD1 (CN11-55) | PD1 (CN11-55) |
| CAN1 RX | PD0 (CN11-57) | PD0 (CN11-57) |
| CAN2 TX | PB13 (CN12-30) | PB6 (CN12-17) |
| CAN2 RX | PB12 (CN12-16) | PB5 (CN12-29) |

CAN1 is the bridge. CAN2 plays the outside CAN device, wired to the same CAN bus as CAN1 of its own board: it sends the test frames on the sending board and receives them on the other.

On the Click Shield build, leave socket 2 empty (PB12 is listed as its CS) and remove jumper JP7 on the Nucleo, which connects PB13 to the unused on-board Ethernet PHY.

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

The firmware needs [Open1722](https://github.com/COVESA/Open1722) in `deps/open1722`. In a workspace made from this repo's `west.yml`, `west update` puts it there. With a separate Zephyr installation, clone it once from the repo root:

```
git clone https://github.com/COVESA/Open1722 deps/open1722
git -C deps/open1722 checkout 714067b0134cf36f89464dbc6ec25529c0e189c7   # v0.9.8, as in west.yml
```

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
| `can show` | Bitrate, mode, state of CAN1 and CAN2 |
| `can bitrate <bps>` | 10000 to 1000000 |
| `can mode normal\|loopback` | Mode of both controllers |
| `can start` / `can stop` | Start or stop both controllers |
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
| `test can send [count]` | Send CAN frames on CAN1 using the `bench id` and `bench size` settings |
| `test can2 send [count]` | The same on CAN2 |
| `test eth send <dst-mac> [count]` | Send EtherType `0x88b5` frames |
| `test avtp` | Self-test of the CAN <-> AVTP conversion; needs no wiring |
| `test stats` / `test clear` | Show / zero TX and RX counters |

- **One board, CAN:** `can mode loopback`, `test can send 10`, `test stats`: expect `tx_ok=10 rx=10`. This checks the controller only, not the transceiver or wiring.
- **One board, real CAN bus:** connect CAN1 and CAN2 through two transceivers. `can mode normal`, `test clear`, `test can send 10`, `test can2 send 10`, `test stats`: expect `can: tx_ok=10 rx=10` and `can2: tx_ok=10 rx=10`.
- **Two boards, CAN:** `can mode normal` on both; send on one and check `rx` on the other. With no other node to acknowledge, sends fail.
- **Two boards, Ethernet:** `test eth send <other board's MAC> 100`, then check `eth: rx` on the other board.

### CAN over AVTP tunnel

| Command | Purpose |
|---|---|
| `bridge start tx <dst-mac>` | Forward CAN1 to the other board; zeroes the counters |
| `bridge start rx [check]` | Forward AVTP to CAN1; `check` also verifies the data written by `bridge gen`. Zeroes the counters |
| `bridge gen [count]` | Send numbered test frames (default `bench count`, 0 = until stopped), one per `bench period`. Sent from CAN2, or from CAN1 in loopback mode |
| `bridge stop` | Stop and keep the counters |
| `bridge stats` | Show the counters for each step |

Each board forwards one direction only. The mode is not stored by `cfg save`.

**A to B test without CAN transceivers.** Both controllers run in loopback, so only the T1S pair is needed. Start B first; restart both for every run.

| Step | Board B (receiver) | Board A (sender) |
|---|---|---|
| 1 | `can mode loopback`, `can start` | `can mode loopback`, `can start` |
| 2 | `bridge start rx check` | |
| 3 | | `bridge start tx <B's MAC>` |
| 4 | | `bench period 1000`, `bridge gen 1000` |
| 5 | `bridge stats` | `bridge stats` |

**With real CAN wiring,** use `can mode normal` on both boards instead of `can mode loopback`. The frames then start at CAN2 on A and end at CAN2 on B, and `can2_received` must match the other totals as well.

Pass: `generated`, `can_received`, `avtp_sent` (A), `avtp_received` and `can_sent` (B) are all equal, and every error counter is 0.

| Counter | A non-zero value means |
|---|---|
| `queue_full`, `can_overrun` | A could not keep up with CAN |
| `avtp_err` | A could not send on Ethernet |
| `seq_lost` | Packets lost between A and B. The number has 8 bits, so losing exactly 256 in a row does not show |
| `bad` | B received a malformed AVTP packet |
| `payload_lost`, `data_err` | Test frames missing or damaged; a damaged frame counts in both |
| `can_err` | B could not send on CAN |
| `can2_lost`, `can2_data_err`, `can2_overrun` | Test frames missing or damaged between CAN1 and CAN2 on B, or already lost before |

Frames lost at the very end of a run leave no gap, so always compare the totals too.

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
