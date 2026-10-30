#!/usr/bin/env python3
"""Execute public power-down with a legal handback between sample and request."""
import argparse
import os
import re
from pathlib import Path
import runpy
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    function = runpy.run_path(str(directory / 'test-channels.py'))['function']
    prefix = (directory / 'shutdown-lifecycle.c').read_text().split('/* ACTUAL_FUNCTIONS */')[0]
    old_runtime = 'struct mhi_recovery_runtime { struct mutex irq_lock; bool irqs_enabled,blocked; };'
    runtime = r'''
#define MHI_RECOVERY_STARTING 7
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#define spin_lock_irqsave(p,f) do { (void)(p); (f)=0; } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(p); (void)(f); } while(0)
#define might_sleep() ((void)0)
#define wait_event(w,condition) do { (void)(w); REQUIRE(condition); } while(0)
struct srcu_struct { int unused; };
/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }

struct mhi_controller;
struct mhi_recovery_epoch { int phase; bool old_retired; u64 generation,source_generation; };
struct mhi_recovery_runtime { struct mutex irq_lock; bool irqs_enabled,blocked;
 struct { void *image; bool inflight; } bhi;
 struct mhi_recovery_epoch epoch; int lock,fence_event;
 u64 context_generation,retired_generation,joined_generation;
 bool requested,draining,users_drained,detached;
 struct srcu_struct operations;
 void (*request)(struct mhi_controller*,u64);
};
'''
    if old_runtime not in prefix:
        raise SystemExit('shutdown fixture runtime shape changed')
    prefix = prefix.replace(old_runtime, runtime)
    # Replace only the test leaves with the actual generation-aware functions.
    for name in ['mhi_recovery_request', 'mhi_recovery_context_generation',
                 'mhi_recovery_request_generation']:
        match = re.search(r'^[A-Za-z_][^;{}]*?\b' + re.escape(name) +
                          r'\([^;{}]*\)\s*\{', prefix, re.M)
        if not match:
            raise SystemExit(f'missing fixture leaf: {name}')
        opening = prefix.index('{', match.start())
        position, depth = opening + 1, 1
        while depth:
            depth += (prefix[position] == '{') - (prefix[position] == '}')
            position += 1
        prefix = prefix[:match.start()] + prefix[position:]
    prefix = prefix.replace('static void mhi_recovery_wait_for_retirement(struct mhi_controller*,u64);', '')
    runtime_source = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    bodies = '\n\n'.join(function(runtime_source, name) for name in [
        'mhi_recovery_operation_get', 'mhi_recovery_operation_put',
        'mhi_recovery_context_generation', 'mhi_recovery_request_generation',
        'mhi_recovery_request', 'mhi_recovery_wait_for_retirement', 'mhi_recovery_open_next'])
    hook = r'''
static bool inject_handoff;
static void notified(struct mhi_controller*c,u64 expected) {
 (void)c; REQUIRE(expected==2); requested++;
}
static u64 sample_then_handoff(struct mhi_controller*c) {
 u64 sampled=mhi_recovery_context_generation(c);
 if(inject_handoff) REQUIRE(!mhi_recovery_open_next(c));
 return sampled;
}
#define mhi_recovery_context_generation sample_then_handoff
'''
    power_down = function((args.source / 'drivers/bus/mhi/host/pm.c').read_text(), '__mhi_power_down')
    tail = r'''
#undef mhi_recovery_context_generation
static void mhi_queue_state_transition(struct mhi_controller*c,enum dev_st_transition state) {
 (void)c;(void)state;
}
int main(int argc,char**argv) {
 struct mhi_recovery_runtime r={.blocked=true,.requested=true,
  .draining=true,.users_drained=true,.context_generation=1,.retired_generation=1,.joined_generation=1,
  .epoch={.phase=MHI_RECOVERY_STARTING,.old_retired=true,.generation=2,.source_generation=1},.request=notified};
 struct mhi_device dev={0}; struct mhi_controller c={.recovery=&r,.mhi_dev=&dev};
 REQUIRE(argc==2); inject_handoff=!strcmp(argv[1],"gap");
 /* Prior retirement/handback prerequisites are modeled; this is a CPU
  * scheduler interleaving test, not a claim that hardware was reset.
  */
 __mhi_power_down(&c,true,true);
 REQUIRE(requested==0);
 if(inject_handoff) REQUIRE(!r.blocked && !r.requested && r.context_generation==2);
 printf("PASS: actual stale power-down generation %s\n",argv[1]);
 return 0;
}
'''
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'generation-race.c'
    generated.write_text(prefix + bodies + hook + power_down + tail)
    binary = args.workdir / 'generation-race'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
        '-Wno-unused-function', '-Wno-unused-variable', '-Wno-sign-compare',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for case in ['before-handoff', 'gap']:
        subprocess.run([str(binary), case], env=env, check=True, timeout=10)
    print('PASS: 2 actual-C power-down/handback interleaving cases')


if __name__ == '__main__':
    main()
