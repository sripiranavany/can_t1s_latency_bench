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

### 4.3 A node receives only after it has sent something (fixed)

After a fresh boot, a board shows `rx=0` until it sends a frame itself. Then the
waiting frames come out in one burst (13 received, the rest dropped with
`<err> eth_lan865x: OA RX: Could not allocate packet!`, because there are only
14 RX packets). That error is a symptom of the burst, not a buffer leak.

**Both boards do this.** It first looked like a fault of A only, because B had
always sent something before it was tested as a receiver. The tunnel test, where
B only listens, showed the same stall on B: 0 of 1000 frames until
`test eth send 02:00:00:00:00:01 1`, then 13 at once.

What the evidence shows:

- The bus, MAC addresses and PLCA are fine: the frames wait in the LAN8651.
- **INT is wired correctly on both boards.** The driver only finishes its start-up
  when INT signals the end of the chip reset; without it `lan865x_init()` fails
  and there is no Ethernet interface. (The Click Shield INT pin was the earlier
  suspect.)

**Cause: start-up order in the driver.** The chip needs one data chunk
exchange before IRQ_N signals new frames. Zephyr does it at the end of the reset,
*before* it enables data transfer (`OA_CONFIG0_SYNC`), and never repeats it. The
first TX is then the first exchange. The Linux driver (`oa_tc6_init()`) does an
empty exchange *after* enabling data transfer.

**Patches:**

- [`0003-...-read-chunk-after-sync.patch`](../patches/zephyr/0003-drivers-ethernet-lan865x-read-chunk-after-sync.patch)
  reads one chunk after data transfer is enabled. This is the fix.
- [`0002-...-handle-missed-irq-edge.patch`](../patches/zephyr/0002-drivers-ethernet-lan865x-handle-missed-irq-edge.patch)
  checks the level of IRQ_N as well as its edge. It did not fix this stall.

**Result with patch 0003:** after flashing both boards, B received 1000 of 1000
tunnel frames from A without having sent anything, and A received 1000 of 1000
from B. A later A to B run delivered 100000 of 100000.

**Workaround without patch 0003:** after booting, send one frame from each board
(`test eth send <other-mac> 1`) before starting a run.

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
| A node receives only after it sends | build without Zephyr patch 0003 (section 4.3) |
