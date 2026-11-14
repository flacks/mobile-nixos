# Host integration test: run the real task resolver, dependency graph and gate.
# All mount, LVM, unlock and poweroff effects are replaced with event records.
require "singleton"
require "logger"
require "json"
require "fileutils"
require "tmpdir"

ROOT = File.expand_path("..", __dir__)
MODES = %w[recover no-resize backing-mount failed-poweroff external-power disabled standalone]
unless ARGV[0]
  MODES.each do |mode|
    raise "Failed #{mode}" unless system(RbConfig.ruby, __FILE__, mode)
  end
  puts "7 task resolver scenarios passed"
  exit
end
mode = ARGV[0]
raise "Unexpected mode" unless MODES.include?(mode)
$events = []
$mounted = {}
$clock = 0
class ProbeLogger
  def debug(*args); end
  def info(*args); end
  def warn(*args); end
end
$logger = ProbeLogger.new
STAGE = 1
LOADER = "/loader"

Configuration = {
  "bootBattery" => {
    "enable" => mode != "disabled", "battery" => "gauge", "inputs" => ["charger", "typec"],
    "minimumCapacity" => 5, "resumeCapacity" => 10, "minimumVoltage" => 3_600_000,
    "stableSeconds" => 10, "unplugGraceSeconds" => 10, "backlights" => [], "brightnessPercent" => 5,
    "externalPower" => {"enable" => mode == "external-power", "charger" => "charger"},
    "deferredMounts" => mode == "backing-mount" ? ["/run/initramfs/storage"] : [],
  },
  "standaloneRecovery" => mode == "standalone",
}
module Hal
  module Recovery
    def self.wants_recovery?; false; end
    def self.begin_battery_hold; $events << [:recovery_hold]; end
    def self.end_battery_hold; $events << [:recovery_release]; end
  end
end
module Progress
  def self.start; end
  def self.update(state)
    $events << [:label, state[:label]] if state[:label]
    $events << [:battery_hold, state[:battery_hold]] if state.key?(:battery_hold)
  end
end
module System
  class CommandError < StandardError; end
  def self.which(_name); "lvm"; end
  def self.run(*args)
    if args == ["hardshutdown", "-p"]
      $events << [:poweroff]
      raise CommandError, "Injected syscall failure"
    end
    raise "Unexpected command #{args}" unless args[0] == "lvm" || args[0] == "udevadm"
    $events << [:lvm] if args[0] == "lvm"
  end
  def self.mount(source, path, **options)
    path = File.expand_path(path)
    $events << [:mount, path]
    $mounted[path] = true
  end
end

%w[lib/task lib/dependencies tasks/target tasks/mount tasks/auto_resize tasks/luks
   tasks/progress_socket tasks/splash tasks/switch_root lib/mounting].each do |file|
  load File.join(ROOT, "boot/init/#{file}.rb")
end
load File.join(ROOT, "boot/lib/hal/boot_battery.rb")
load File.join(ROOT, "boot/init/tasks/boot_battery.rb")
# The production MRuby uses Ruby 2 keyword forwarding semantics.
Task.singleton_class.send(:ruby2_keywords, :new)

# Preserve initializers and dependency edges, replacing only real effects.
class Tasks::UDev < SingletonTask
  def run; $events << [:udev]; end
end
class Tasks::SetupGadgetMode < SingletonTask
  def initialize; add_dependency(:Mount, "/sys"); end
  def run; $events << [:gadget]; end
end
class Tasks::Splash
  def run; $events << [:splash]; end
end
class Tasks::AutoResize
  # Adversarial ordering: dependencies must protect disks even when these
  # tasks would otherwise be preferred to the battery task by the scheduler.
  def ux_priority; -200; end
  def run; $events << [:resize]; end
end
class Tasks::Luks
  def ux_priority; -200; end
  def run; $events << [:unlock]; end
end
class Tasks::SwitchRoot
  def run; $events << [:switch_root]; end
end
module Mounting
  def self.mountpoint?(path); !!$mounted[path]; end
end
class Hal::BootBattery::Reader
  def read
    $events << [:sample, $clock]
    if ARGV[0] == "external-power"
      {capacity: 1, voltage: 3_600_000, online: true,
       external_power: {eligible: true, sampled_at: $clock, capture_seconds: 0.1}}
    elsif $clock >= 20
      {capacity: 10, voltage: 3_700_000, online: true}
    else
      {capacity: 2, voltage: 3_500_000, online: ARGV[0] != "failed-poweroff"}
    end
  end
end
class Tasks::BootBattery
  def now; $clock; end
  def sleep(seconds)
    raise "Gate did not release" if $clock > 60
    forbidden = $events.any? do |event|
      [:resize, :unlock, :switch_root, :lvm].include?(event[0]) ||
        (event[0] == :mount && ["/mnt", "/run/initramfs/storage"].include?(event[1]))
    end
    raise "Disk or desktop ran while battery gate held: #{$events}" if forbidden
    raise "USB recovery was not ready" unless $events.include?([:gadget])
    expected_hold = $events.last == [:poweroff] ? nil : true
    raise "Splash did not receive wait/poweroff state" unless $events.select { |event| event[0] == :battery_hold }.last == [:battery_hold, expected_hold]
    $clock += seconds
  end
end

# Redirect only known filesystem writes; all other effects must fail loudly.
class << File
  alias_method :original_gate_write, :write
  def write(path, data)
    raise "Unexpected write #{path}" unless path == "/run/boot/battery-gate.json"
    $events << [:gate_status, JSON.parse(data)["action"]]
    $events << [:gate_reason, JSON.parse(data)["reason"]]
  end
end
class << FileUtils
  def mkdir_p(path)
    path = File.expand_path(path)
    raise "Unexpected directory #{path}" unless ["/run/boot", "/mnt", "/dev", "/proc", "/sys", "/run", "/run/initramfs/storage"].include?(path)
  end
end

# /dev/null is only a Files dependency; it is never opened or used for I/O.
Configuration["nixos"] = {"boot" => {"specialFileSystems" => %w[/dev /proc /sys /run].map do |name|
  [name, {"device" => "tmpfs", "fsType" => "tmpfs", "options" => [], "depends" => []}]
end.to_h}}
Configuration["bootFileSystems"] = {"/" => {"device" => "/dev/null", "fsType" => "ext4", "options" => [], "depends" => [], "autoResize" => mode != "no-resize"}}
Configuration["luksDevices"] = {"root" => {"device" => "/dev/null"}}
if mode == "backing-mount"
  Configuration["nixos"]["boot"]["specialFileSystems"]["/run/initramfs/storage"] = {
    "device" => "/dev/null", "fsType" => "ext4", "options" => ["rw"], "depends" => [],
  }
  Configuration["luksUnlockProviders"] = {"root" => {"mounts" => ["/run/initramfs/storage"]}}
end
Mounting.create_special_mount_points
Mounting.create_boot_mount_points
Targets[:Environment]
Targets[:Graphics].add_dependency(:Task, Tasks::UDev.instance)
Targets[:SwitchRoot].add_dependency(:Task, Tasks::UDev.instance)
Tasks::SwitchRoot.instance
if %w[recover no-resize backing-mount failed-poweroff external-power].include?(mode)
  Tasks::Mount.registry["/mnt"].refresh_lvm
end
Tasks.go

if %w[recover no-resize backing-mount failed-poweroff external-power].include?(mode)
  expected_clock = mode == "external-power" ? 10 : 30
  expected_reason = mode == "external-power" ? "external_power" : "battery_reserve"
  raise "Admission reason missing" unless $events.include?([:gate_reason, expected_reason])
  raise "Expected held then admitted boot" unless $clock == expected_clock && $events.include?([:gate_status, "boot"])
  admitted = $events.index([:gate_status, "boot"])
  resumed = $events.each_index.find { |i| i > admitted && $events[i] == [:battery_hold, nil] }
  raise "Splash did not resume at admission" unless resumed && resumed > admitted
  %i[resize unlock switch_root].each do |event|
    next if event == :resize && mode == "no-resize"
    index = $events.index([event])
    raise "Missing or premature #{event}" unless index && index > resumed
  end
  raise "Missing or premature root mount" unless $events.index([:mount, "/mnt"]) > admitted
  if mode == "backing-mount"
    raise "Backing filesystem mounted before admission" unless $events.index([:mount, "/run/initramfs/storage"]) > admitted
  end
  raise "Poweroff handling missing" if mode == "failed-poweroff" && !$events.include?([:poweroff])
  raise "Attached charger caused poweroff" if mode == "recover" && $events.include?([:poweroff])
else
  raise "Inactive gate changed splash polling" if $events.any? { |event| event[0] == :battery_hold }
  raise "Gate unexpectedly polled" if $events.any? { |event| event[0] == :sample }
  if mode == "standalone"
    raise "Recovery created normal disk tasks" unless (Tasks::Luks.registry || {}).empty? && !Tasks::Mount.registry["/mnt"]
  else
    raise "Default boot did not reach stage 2" unless $events.include?([:switch_root])
  end
end
puts "#{mode}: passed"
