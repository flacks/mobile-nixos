# Run with: ruby tests/boot-battery-policy.rb
require "tmpdir"
require "fileutils"
load File.expand_path("../boot/lib/hal/boot_battery.rb", __dir__)

checks = 0
check = ->(name, actual, expected) do
  checks += 1
  raise "#{name}: #{actual.inspect}, expected #{expected.inspect}" unless actual == expected
end
config = {
  "minimumCapacity" => 5, "resumeCapacity" => 10,
  "minimumVoltage" => 3_600_000, "stableSeconds" => 10,
  "unplugGraceSeconds" => 10,
}
sample = ->(capacity = 2, voltage = 3_500_000, online = true) do
  {capacity: capacity, voltage: voltage, online: online}
end
new_policy = -> { Hal::BootBattery::Policy.new(config) }

check.call("normal boot on battery", new_policy.call.step(sample.call(78, 4_104_000, false), 0), :boot)
check.call("initial capacity boundary", new_policy.call.step(sample.call(5, 3_600_000), 0), :boot)
check.call("SOC alone cannot admit a low voltage battery", new_policy.call.step(sample.call(79, 3_300_000), 0), :wait)
check.call("high voltage alone cannot admit low SOC", new_policy.call.step(sample.call(1, 4_100_000), 0), :wait)

p = new_policy.call
check.call("low battery remains in initrd", p.step(sample.call, 0), :wait)
check.call("recovery uses higher capacity", p.step(sample.call(5, 3_700_000), 20), :wait)
check.call("recovery starts stability interval", p.step(sample.call(10, 3_700_000), 30), :wait)
check.call("stability interval is not sample count", p.step(sample.call(10, 3_700_000), 39), :wait)
check.call("recovered battery admits boot", p.step(sample.call(10, 3_700_000), 40), :boot)

p = new_policy.call
p.step(sample.call, 0)
p.step(sample.call(10, 3_700_000), 10)
check.call("lost voltage invalidates readiness", p.step(sample.call(10, nil), 19), :wait)
p.step(sample.call(10, 3_700_000), 20)
check.call("invalid sample resets stability", p.step(sample.call(10, 3_700_000), 29), :wait)
check.call("new stable interval completes", p.step(sample.call(10, 3_700_000), 30), :boot)

equal_config = config.merge("resumeCapacity" => 5)
p = Hal::BootBattery::Policy.new(equal_config)
check.call("equal threshold still holds a depleted battery", p.step(sample.call(4, 3_700_000), 0), :wait)
check.call("five percent starts the recovery interval", p.step(sample.call(5, 3_600_000), 5), :wait)
check.call("five percent cannot bypass voltage protection", p.step(sample.call(5, 3_599_999), 14), :wait)
check.call("restored voltage starts a fresh interval", p.step(sample.call(5, 3_600_000), 15), :wait)
check.call("equal threshold retains the full stable interval", p.step(sample.call(5, 3_600_000), 24), :wait)
check.call("stable five percent admits startup", p.step(sample.call(5, 3_600_000), 25), :boot)

p = new_policy.call
check.call("unplug allows cable change", p.step(sample.call(2, 3_500_000, false), 0), :wait)
check.call("no early shutdown", p.step(sample.call(2, 3_500_000, false), 9), :wait)
check.call("unplugged low battery powers off", p.step(sample.call(2, 3_500_000, false), 10), :poweroff)
p = new_policy.call
p.step(sample.call(2, 3_500_000, false), 0)
check.call("unknown input is not unplugged", p.step(sample.call(2, 3_500_000, nil), 10), :wait)
check.call("unknown input stays fail closed", p.step(sample.call(nil, nil, nil), 1000), :wait)
check.call("known attached input prevents shutdown", p.step(sample.call, 2000), :wait)
p.step(sample.call(2, 3_500_000, false), 2010)
check.call("reconnection resets unplug timer", p.step(sample.call, 2019), :wait)
check.call("second unplug starts fresh grace", p.step(sample.call(2, 3_500_000, false), 2020), :wait)

Dir.mktmpdir("boot-battery-", "/dev/shm") do |root|
  write = ->(name, properties) do
    FileUtils.mkdir_p(File.join(root, name))
    File.write(File.join(root, name, "uevent"), properties.map { |k, v| "POWER_SUPPLY_#{k}=#{v}\n" }.join)
  end
  reader = Hal::BootBattery::Reader.new("gauge", ["charger", "typec"], root)
  check.call("late battery and charger probes", reader.read, sample.call(nil, nil, nil))
  battery = {"TYPE" => "Battery", "PRESENT" => 1, "CAPACITY" => "078", "VOLTAGE_NOW" => 4_104_000}
  write.call("gauge", battery)
  write.call("charger", {"TYPE" => "USB", "ONLINE" => 0})
  check.call("one missing source is not offline", reader.read, sample.call(78, 4_104_000, nil))
  write.call("typec", {"TYPE" => "USB", "ONLINE" => 1})
  check.call("Type-C attachment prevents PMIC-off reboot loop", reader.read[:online], true)
  write.call("typec", {"TYPE" => "USB", "ONLINE" => 0})
  check.call("all observed sources offline", reader.read[:online], false)
  ["101", "-1", "78garbage", "", "7\n8"].each do |value|
    write.call("gauge", battery.merge("CAPACITY" => value))
    check.call("reject invalid SOC #{value.inspect}", reader.read[:capacity], nil)
  end
  write.call("gauge", battery.merge("PRESENT" => 0))
  check.call("absent battery cannot admit boot", reader.read[:capacity], nil)
  write.call("gauge", battery.merge("SCOPE" => "Device"))
  check.call("peripheral battery cannot admit boot", reader.read[:capacity], nil)
  write.call("gauge", battery.merge("TYPE" => "USB"))
  check.call("charger is not a battery", reader.read[:voltage], nil)

  light = File.join(root, "display")
  FileUtils.mkdir_p(light)
  File.write(File.join(light, "max_brightness"), "1000")
  File.write(File.join(light, "brightness"), "400")
  dimmer = Hal::BootBattery::Backlight.new(["display", "late-display"], 5, root)
  dimmer.dim
  check.call("display is capped during the hold", File.read(File.join(light, "brightness")), "50")
  dimmer.dim
  dimmer.restore
  check.call("repeated dim does not lose original level", File.read(File.join(light, "brightness")), "400")
  File.write(File.join(light, "brightness"), "20")
  dimmer.dim
  check.call("dimming never raises a lower setting", File.read(File.join(light, "brightness")), "20")
  dimmer.restore
  check.call("changed brightness is not overwritten on exit", File.read(File.join(light, "brightness")), "20")
end
puts "#{checks} checks passed"
