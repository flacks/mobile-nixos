{
  runCommand,
  mruby,
  mobile-nixos,
  python3,
}:

runCommand "mobile-boot-battery-tests"
  {
    nativeBuildInputs = [
      mruby
      python3
    ];
  }
  ''
    mkdir -p $out fixture/{gauge,charger,typec,display}
    python3 - <<'PY'
    from pathlib import Path
    root = Path('${../boot}')
    test = Path('${./boot-battery-tasks.rb}').read_text()
    # Replace only the MRI host loader and Ruby-3 keyword compatibility shim.
    # The task resolver, gate, effects, scenarios and assertions stay identical.
    modes = next(line for line in test.splitlines() if line.startswith('MODES = '))
    prelude = test[test.index('mode = ARGV[0]'):test.index('%w[lib/task')]
    body = test[test.index('# Preserve initializers'):]
    libraries = sorted((root / 'lib/00-monkey_patches').glob('*.rb'))
    files = ['lib/task', 'lib/dependencies', 'tasks/target', 'tasks/mount',
             'tasks/auto_resize', 'tasks/luks', 'tasks/progress_socket',
             'tasks/splash', 'tasks/switch_root', 'lib/mounting']
    source = '\n'.join(p.read_text() for p in libraries)
    helper = (root / 'lib/hal/boot_battery.rb').read_text()
    tasks = '\n'.join((root / f'init/{p}.rb').read_text() for p in files)
    gate = (root / 'init/tasks/boot_battery.rb').read_text()
    Path('tasks.rb').write_text('\n'.join([source, modes, prelude, tasks, helper, gate, body]))
    Path('runtime.rb').write_text('\n'.join([source, helper, Path('${./boot-battery-runtime.rb}').read_text()]))
    PY
    mrbc -g -o $out/tasks.mrb tasks.rb
    mrbc -g -o $out/runtime.mrb runtime.rb
    for mode in recover no-resize backing-mount failed-poweroff disabled standalone; do
      ${mobile-nixos.stage-1.script-loader}/bin/loader $out/tasks.mrb "$mode" >> $out/results
    done
    ${mobile-nixos.stage-1.script-loader}/bin/loader $out/runtime.mrb "$PWD/fixture" >> $out/results
    cat $out/results
  ''
