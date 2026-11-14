# Executed by the real stage-1 MRuby loader, against build-local fake sysfs.
root = ARGV[0]
raise "Expected fixture root" unless root
checks = 0
check = ->(value, message) do
  checks += 1
  raise message unless value
end
write = ->(name, data) { File.write(File.join(root, name, "uevent"), data) }
reader = Hal::BootBattery::Reader.new("gauge", ["charger", "typec"], root)
check.call(reader.read == {capacity: nil, voltage: nil, online: nil}, "Missing supplies must be unknown")
write.call("gauge", "POWER_SUPPLY_TYPE=Battery\nPOWER_SUPPLY_PRESENT=1\nPOWER_SUPPLY_CAPACITY=078\nPOWER_SUPPLY_VOLTAGE_NOW=4104000\n")
write.call("charger", "POWER_SUPPLY_TYPE=USB\nPOWER_SUPPLY_ONLINE=0\n")
write.call("typec", "POWER_SUPPLY_TYPE=USB\nPOWER_SUPPLY_ONLINE=1\n")
check.call(reader.read == {capacity: 78, voltage: 4104000, online: true}, "Attached Type-C must survive PMIC input off")
{"gauge" => "Battery", "charger" => "USB", "typec" => "USB"}.each do |name, type|
  write.call(name, File.read(File.join(root, name, "uevent")) + "POWER_SUPPLY_TYPE=#{type}\n")
end
check.call(reader.read == {capacity: 78, voltage: 4104000, online: true}, "Linux identical TYPE entries must retain battery and source readings")
write.call("gauge", File.read(File.join(root, "gauge", "uevent")) + "POWER_SUPPLY_CAPACITY=99\n")
check.call(reader.read[:capacity].nil? && reader.read[:voltage].nil?, "Conflicting duplicate gauge data must remain unknown")
write.call("gauge", "POWER_SUPPLY_TYPE=Battery\nPOWER_SUPPLY_CAPACITY=78bad\nPOWER_SUPPLY_VOLTAGE_NOW=0\n")
check.call(reader.read[:capacity].nil? && reader.read[:voltage].nil?, "Invalid gauge values must not admit boot")
write.call("typec", "POWER_SUPPLY_TYPE=USB\nPOWER_SUPPLY_ONLINE=0\n")
check.call(reader.read[:online] == false, "All supplies offline must permit unplugged policy")
write.call("typec", "POWER_SUPPLY_TYPE=USB\nPOWER_SUPPLY_ONLINE=bad\n")
check.call(reader.read[:online].nil?, "Invalid source must be unknown")

policy = Hal::BootBattery::Policy.new({
  "minimumCapacity" => 5, "resumeCapacity" => 5,
  "minimumVoltage" => 3_600_000, "stableSeconds" => 10,
  "unplugGraceSeconds" => 10,
})
sample = {capacity: 4, voltage: 3_700_000, online: true}
check.call(policy.step(sample, 0) == :wait, "Four percent must hold startup")
sample[:capacity] = 5
check.call(policy.step(sample, 5) == :wait, "Five percent must start stability timing")
sample[:voltage] = 3_599_999
check.call(policy.step(sample, 14) == :wait, "Low voltage must reset stability")
sample[:voltage] = 3_600_000
check.call(policy.step(sample, 15) == :wait, "Restored voltage must restart timing")
check.call(policy.step(sample, 24) == :wait, "Nine stable seconds must not release")
check.call(policy.step(sample, 25) == :boot, "Ten stable seconds at five percent must release")

path = File.join(root, "display", "brightness")
File.write(File.join(root, "display", "max_brightness"), "1023\n")
File.write(path, "400\n")
backlight = Hal::BootBattery::Backlight.new(["display"], 5, root)
backlight.dim
check.call(File.read(path) == "51", "Real interpreter must dim backlight")
backlight.restore
check.call(File.read(path) == "400", "Real interpreter must restore backlight")
puts({runtime_checks: checks, passed: true}.to_json)
