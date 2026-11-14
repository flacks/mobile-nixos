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
    Path('power.rb').write_text('\n'.join([source, helper, Path('${./boot-battery-power.rb}').read_text()]))
    # Exercise the real render loop and splash message consumer with fake IPC
    # and rendering, using the same fixtures as the host Ruby test.
    gui = (root / 'lib/lvgui/lvgui/__init.rb').read_text()
    rate = next(line for line in gui.splitlines() if 'REFRESH_RATE =' in line)
    main_loop = gui[gui.index('  def self.main_loop('):gui.index('  def self.focus_group(')]
    splash_test = Path('${./boot-splash-battery.rb}').read_text()
    fixture = splash_test[splash_test.index('# Runtime fixtures'):splash_test.index('# Host runner')]
    splash = (root / 'splash/main.rb').read_text()
    display = (root / 'splash/battery_display.rb').read_text()
    Path('splash.rb').write_text('\n'.join([source, 'module LVGUI', rate, main_loop, 'end', fixture,
        display, 'begin', splash, 'rescue SplashTestComplete', 'puts "#{ARGV[0]}: passed"', 'end']))
    Path('display.rb').write_text(display + '\n' + Path('${./boot-battery-display.rb}').read_text())
    Path('recovery.rb').write_text((root / 'lib/hal/recovery.rb').read_text() + '\n' + Path('${./boot-battery-recovery.rb}').read_text())
    PY
    mrbc -g -o $out/tasks.mrb tasks.rb
    mrbc -g -o $out/runtime.mrb runtime.rb
    mrbc -g -o $out/power.mrb power.rb
    mrbc -g -o $out/splash.mrb splash.rb
    mrbc -g -o $out/display.mrb display.rb
    mrbc -g -o $out/recovery.mrb recovery.rb
    for mode in recover no-resize backing-mount failed-poweroff external-power disabled standalone; do
      ${mobile-nixos.stage-1.script-loader}/bin/loader $out/tasks.mrb "$mode" >> $out/results
    done
    ${mobile-nixos.stage-1.script-loader}/bin/loader $out/runtime.mrb "$PWD/fixture" >> $out/results
    ${mobile-nixos.stage-1.script-loader}/bin/loader $out/power.mrb "$PWD/fixture" >> $out/results
    for mode in hold-release ask quit ordinary default-loop dark-ask dark-quit poweroff; do
      ${mobile-nixos.stage-1.script-loader}/bin/loader $out/splash.mrb "$mode" >> $out/results
    done
    ${mobile-nixos.stage-1.script-loader}/bin/loader $out/display.mrb >> $out/results
    ${mobile-nixos.stage-1.script-loader}/bin/loader $out/recovery.mrb >> $out/results
    cat $out/results
  ''
