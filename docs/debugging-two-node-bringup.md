# Debugging the two-node bring-up with GDB

A record of how the two-node 10BASE-T1S setup (roadmap step 2) was debugged:
the tools and settings that made on-target debugging work, the three problems
found, and what is still open. Firmware:
[`firmware/can_t1s_bridge/`](../firmware/can_t1s_bridge/).

| Node | Hardware | Build | PLCA | MAC |
|---|---|---|---|---|
| A | NUCLEO-F439ZI + MikroE Click Shield, click in socket 3 | `build-shield` (`USE_CARRIER_PCB=0`) | node 0 of 2 (coordinator) | `02:00:00:00:00:01` |
| B | NUCLEO-F439ZI + click on jumper wires, carrier-PCB pins (SPI3) | `build-wired` (`USE_CARRIER_PCB=1`) | node 1 of 2 | `02:00:00:00:00:02` |

---

## 1. Setup that on-target debugging needs

### Flash with OpenOCD

The default runner (`stm32cubeprogrammer`) needs STM32CubeProgrammer installed.
OpenOCD from the Zephyr SDK works without anything extra:

```bash
west flash -r openocd
```

### Let the debugger attach while Zephyr sleeps

With nothing to do, Zephyr's idle thread executes `WFI`. By default the STM32
then stops the clock that the debug port uses to access memory, so the first
connection fails with:

```text
Error: jtag status contains invalid mode value - communication failure
Error: read_memory: read at 0xe0042004 with width=32 and count=1 failed
```

(The message says "jtag", but the ST-LINK uses SWD. `0xE0042004` is
`DBGMCU_CR`, the register OpenOCD tries to set to fix exactly this.) OpenOCD
recovers by resetting the chip, so flashing still works, but attaching to a
running board does not. Fix, in `prj.conf`:

```kconfig
CONFIG_STM32_ENABLE_DEBUG_SLEEP_STOP=y
```

### Symbols for thread inspection

```kconfig
CONFIG_THREAD_NAME=y
CONFIG_DEBUG_THREAD_INFO=y   # also selects CONFIG_THREAD_MONITOR
```

### Attach without resetting the board

The board's OpenOCD config resets the chip when GDB connects
(`gdb-attach` event → `reset halt`), which wipes out the state you want to
look at: GDB then shows the PC in `z_arm_reset`. Replace that event with a plain
halt:

```bash
west attach -r openocd --cmd-pre-init '$_TARGETNAME configure -event gdb-attach { halt }'
```

`west attach` does **not** flash. After changing `prj.conf` or the overlay,
run `west flash` first.

---

## 2. Two boards on one PC: pick the probe explicitly

With two ST-LINKs connected, OpenOCD uses **the first one it finds**. Early in
this work `west flash` and `west attach` reached different boards, and the
wrong build ended up on a board. Symptoms: `compare-sections` reported every
section `MIS-MATCHED!`, and GDB showed nonsense such as
`_kernel.threads = 0xc0`.

Find each probe's serial number (unplug one board to see which is which):

```bash
ls /dev/serial/by-id/
# usb-STMicroelectronics_STM32_STLink_<SERIAL>-if02
```

Use one build directory per board and always pass the serial:

```bash
# Build
west build -b nucleo_f439zi -d build-shield firmware/can_t1s_bridge -- -DDTS_EXTRA_CPPFLAGS=-DUSE_CARRIER_PCB=0
west build -b nucleo_f439zi -d build-wired  firmware/can_t1s_bridge

# Flash
west flash -d build-shield -r openocd --cmd-pre-init 'adapter serial <SERIAL_A>'
west flash -d build-wired  -r openocd --cmd-pre-init 'adapter serial <SERIAL_B>'

# Attach (no reset)
west attach -d build-wired -r openocd --cmd-pre-init 'adapter serial <SERIAL_B>' \
            --cmd-pre-init '$_TARGETNAME configure -event gdb-attach { halt }'

# Serial console
picocom -b 115200 /dev/serial/by-id/usb-STMicroelectronics_STM32_STLink_<SERIAL_B>-if02
```

To check that the board runs the ELF GDB loaded, use `compare-sections` in GDB.
If OpenOCD prints `error executing cortex_m crc algorithm`, the result is not
reliable. Compare a symbol address from a fault dump with the ELF instead
(e.g. `Current thread: 0x200020e0 (idle)` against
`arm-zephyr-eabi-nm build-wired/zephyr/zephyr.elf | grep z_idle_threads`).

---

## 3. Inspecting threads in GDB

OpenOCD's Zephyr thread support fails with this SDK/Zephyr combination:

```text
Error: Only size_t of 4 bytes are supported
Error: RTOS: failed to get register list
```

So `info threads` is not usable. [`tools/gdb/zthreads.gdb`](../tools/gdb/zthreads.gdb)
walks the kernel's thread list directly. Run it **at the `(gdb)` prompt**, not
in the shell (zsh's own `source` reports `command not found: define`):

```gdb
set pagination off
source tools/gdb/zthreads.gdb
zthreads     # name, priority, state, what each thread is blocked on
zstack       # stack used/free per thread (CONFIG_INIT_STACKS fills unused stack with 0xaa)
zbt          # backtrace of every thread, including blocked ones
```

Reading the output:

- `state=0x02` means the thread is pending (blocked); `pended_on` plus
  `info symbol` names the object, e.g. `lan865x_data_0 + 40`.
- In `zbt`, the first frame below the kernel functions (`arch_swap`, `z_swap`,
  `k_sem_take`, `k_mutex_lock`, …) is where the thread waits.
- `zbt` rebuilds a blocked thread's registers from its saved exception frame,
  runs `bt`, and restores the real registers. The `RTOS: failed to get
  register list` lines it prints are OpenOCD noise and can be ignored.

Also useful: `addr2line` turns addresses from a fault dump into source lines.

```bash
arm-zephyr-eabi-addr2line -f -i -e build-wired/zephyr/zephyr.elf 0x0801fefc
```

---

## 4. Problems found

### 4.1 MPU fault at `0x20000000`: wrong build on the board (solved)

`test eth send` ended in:

```text
<err> os: ***** MPU FAULT *****
<err> os:   Instruction Access Violation
<err> os: Faulting instruction address (r15/pc): 0x20000000
<err> os: Current thread: 0x200020e0 (idle)
<err> os: Halting system
```

The CPU jumped to the start of RAM (`lan865x_data_0`, driver data), meaning a
saved return address had been overwritten. After the boards were flashed by
serial number with the build matching their wiring (section 2), the fault did
not come back. The likely cause was the SPI3 (wired) build running on the Click
Shield board: in the two pin maps PC8, PC9 and PD2 carry different signals, so
the firmware drove the wrong lines.

`zstack` on the correctly flashed board showed every thread well within its
stack (largest: LAN865x IRQ thread, 288 of 1536 bytes), so stack overflow was
ruled out.

### 4.2 `test eth send` hangs: shared socket deadlock (solved)

The shell stopped responding after `test eth send`. `zbt` showed:

| Thread | Blocked in | Waiting for |
|---|---|---|
| test RX thread | `zsock_recv()` → `k_queue_get(K_FOREVER)` | a received frame, **while holding the socket's lock** |
| `shell_uart` | `zsock_sendto()` → `k_mutex_lock` | the **same socket's lock** (`fdtable + 12`) |

Zephyr holds a socket's mutex for the whole call (`VTABLE_CALL` in
`subsys/net/lib/sockets/sockets.c`), and a blocking `recv()` on a packet socket
waits inside that call. With no frame arriving, the lock was never released.

Fix in [`test_cmds.c`](../firmware/can_t1s_bridge/src/test_cmds.c): a separate
send-only socket, `zsock_socket(NET_AF_PACKET, NET_SOCK_RAW, 0)`. Protocol 0
receives nothing (`subsys/net/ip/connection.c`), so it holds no lock and does
not fill up with copies of received frames.

### 4.3 A receives only after A has sent something (open)

After a fresh boot of both boards:

1. B: `test eth send 02:00:00:00:00:01 10` → B `tx_ok=10`
2. A: `test stats` → `rx=0`
3. A: `test eth send 02:00:00:00:00:02 10` → afterwards A shows `rx=10`, B shows `rx=10`

B always receives immediately. A gets frames only when it sends. In one run
48 frames came out in one burst, causing
`<err> eth_lan865x: OA RX: Could not allocate packet!` (only 14 RX packets) and
`Raw drop 35` in `net stats`. That error is a symptom of the burst, not a
buffer leak.

What the evidence shows:

- The bus works: B (node 1) reports `beacon_detected=1`, and A → B never loses frames.
- The frames reach A's LAN8651 and wait there. When A sends, the driver checks
  for waiting RX data as part of the send (`lan865x_port_send()` → `rca > 0` →
  wakes the IRQ thread), and the frames come out.
- So **A's driver is not being told that frames arrived**: the IRQ_N
  interrupt does not reach it.

**Step taken: driver patch.** The LAN865x driver only reacts to the falling
*edge* of IRQ_N. If that edge is missed (e.g. IRQ_N already low when the
interrupt is armed), no new edge comes and RX stalls.
[`patches/zephyr/0002-drivers-ethernet-lan865x-handle-missed-irq-edge.patch`](../patches/zephyr/0002-drivers-ethernet-lan865x-handle-missed-irq-edge.patch)
makes the IRQ thread check the *level* of IRQ_N and handle it while it is low.
After 16 back-to-back passes it sleeps one tick, so a stuck line cannot starve
other threads. **Result: A still showed `rx=0` until it sent.** If IRQ_N were
low on the pin the firmware watches, the patch would have handled it. So most
likely the signal does not arrive on that pin at all.

**Suspect: the Click Shield INT pin.** The repo has two different pin maps for
socket 3:

| Source | SPI | CS | INT | RST |
|---|---|---|---|---|
| Firmware option `USE_CARRIER_PCB=0` (from `host-tools/with-click-shield/boards/nucleo144-click-shield-socket3.overlay`) | SPI2 PD3/PC2/PC3 | PC9 | **PD2** | PC8 |
| [`direct-lan8651-stm32f439zi.md`](direct-lan8651-stm32f439zi.md), `click-shield.overlay` (shield v102 schematic) | SPI1 PB3/PB4/PB5 | PG8 | **PG4** | PH1 |

See also [the IRQ_N power-ordering trap](direct-lan8651-stm32f439zi.md#the-irq_n-power-ordering-trap):
if the shield powers the click from its own USB-C before the STM32 boots,
IRQ_N is already low at start-up.

**Next checks:**

1. A: `device list`. `spi@40003800` = SPI2 (`build-shield`), `spi@40013000` = SPI1,
   `spi@40003c00` = SPI3 (`build-wired`). This confirms which build A runs.
2. Reset both boards. B: `test eth send 02:00:00:00:00:01 10` (nothing from A).
   Attach to A without reset and read the input registers:
   ```gdb
   x/wx 0x40020C10    # GPIOD IDR, bit 2 = PD2
   x/wx 0x40021810    # GPIOG IDR, bit 4 = PG4
   ```
   IRQ_N is active-low: the pin that reads **0** is where INT arrives.
   - PG4 low, PD2 high → fix the shield pin map in the overlay.
   - PD2 low → INT arrives, so the patch should have handled it: check that A
     runs the patched build, then investigate the driver.
3. Note whether the Click Shield has its own USB-C cable connected.

**Workaround until fixed:** after booting, send one frame from each board
(`test eth send <other-mac> 1`). This is not acceptable for measurements,
because a stalled receiver looks like frame loss.

---

## 5. Quick reference

| Symptom | First thing to check |
|---|---|
| `jtag status contains invalid mode value` on connect | `CONFIG_STM32_ENABLE_DEBUG_SLEEP_STOP=y` |
| GDB stops at `z_arm_reset` after attach | the attach reset the board: use the `gdb-attach { halt }` override |
| `compare-sections` all `MIS-MATCHED!`, odd values in GDB | wrong board or not flashed: flash and attach with `adapter serial` |
| `Only size_t of 4 bytes are supported`, `info threads` empty | use `tools/gdb/zthreads.gdb` |
| `command not found: define` | the script was sourced in zsh, not in GDB |
| Shell hangs in a command | attach, `zbt`, look at `shell_uart` |
| `Halting system` after a fault | `addr2line` on `pc` and `lr` from the dump, then `zstack` |
| A node receives only after it sends | IRQ_N not reaching the driver (section 4.3) |
