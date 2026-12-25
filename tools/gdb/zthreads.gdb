# Zephyr thread inspection without OpenOCD RTOS awareness (Cortex-M, no FPU).
#   source tools/gdb/zthreads.gdb   (from the repo root)
#   zthreads      list threads, state, what each is pended on
#   zstack        stack high-water mark per thread (needs CONFIG_INIT_STACKS)
#   zbt           backtrace of every thread, including blocked ones
#
# Needs CONFIG_THREAD_MONITOR and CONFIG_THREAD_NAME (CONFIG_DEBUG_THREAD_INFO
# selects the monitor). Run it in GDB, not in the shell. See
# docs/debugging-two-node-bringup.md.

define zthreads
  set $t = _kernel.threads
  while $t
    printf "%-26s %p prio=%3d state=0x%02x pended_on=%p ", $t->name, $t, $t->base.prio, $t->base.thread_state, $t->base.pended_on
    if $t->base.pended_on
      info symbol $t->base.pended_on
    else
      printf "\n"
    end
    set $t = $t->next_thread
  end
end

# Backtrace of a switched-out thread: rebuild its registers from the
# exception frame on its stack, run bt, then put the real registers back.
define zbt_one
  set $th = (struct k_thread *)$arg0
  set $f = (uint32_t *)$th->callee_saved.psp
  set $save_sp = $sp
  set $save_pc = $pc
  set $save_lr = $lr
  set $save_r7 = $r7
  set $sp = (uint32_t)$f + 32 + (($f[7] & 0x200) ? 4 : 0)
  set $lr = $f[5]
  set $pc = $f[6]
  set $r7 = $th->callee_saved.v4
  bt 12
  set $sp = $save_sp
  set $pc = $save_pc
  set $lr = $save_lr
  set $r7 = $save_r7
end

# Stack high-water mark per thread (needs CONFIG_INIT_STACKS: unused = 0xaa).
define zstack
  set $s = _kernel.threads
  while $s
    set $p = (unsigned char *)$s->stack_info.start
    set $n = $s->stack_info.size
    set $i = 0
    while $i < $n && $p[$i] == 0xaa
      set $i = $i + 1
    end
    printf "%-26s start=0x%08x size=%5u used=%5u free=%5u %s\n", $s->name, $s->stack_info.start, $n, $n - $i, $i, ($i == 0) ? "<-- OVERFLOW?" : ""
    set $s = $s->next_thread
  end
end

define zbt
  set $cur = _kernel.cpus[0].current
  set $u = _kernel.threads
  while $u
    printf "\n===== %s (%p) state=0x%02x =====\n", $u->name, $u, $u->base.thread_state
    if $u == $cur
      bt 12
    else
      zbt_one $u
    end
    set $u = $u->next_thread
  end
end
