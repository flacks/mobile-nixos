# Shared MRI/MRuby regression: real reader and policy, no charger controls.
power_checks = 0
power_check = ->(ok, message) do
  power_checks += 1
  raise message unless ok
end
external_config = {"enable" => true, "charger" => "charger"}
power_config = {
  "minimumCapacity" => 5, "resumeCapacity" => 5,
  "minimumVoltage" => 3_600_000, "stableSeconds" => 10,
  "unplugGraceSeconds" => 10, "externalPower" => external_config,
}
power_sample = ->(time) do
  {capacity: 1, voltage: 3_600_000, online: true,
   external_power: {eligible: true, sampled_at: time, capture_seconds: 0.1}}
end
power_policy = Hal::BootBattery::Policy.new(power_config)
power_check.call(power_policy.step(power_sample.call(0), 0) == :wait, "Strong input needs a stability interval")
power_check.call(power_policy.step(power_sample.call(5), 5) == :wait, "Two power samples do not admit boot")
power_check.call(power_policy.step(power_sample.call(10), 10) == :boot, "Strong measured input admits boot below 5% after ten seconds")
power_check.call(power_policy.admission_reason == :external_power, "External admission is reported")

[:duplicate, :stale, :future, :slow, :gap, :fault, :sag, :offline, :missing].each do |fault|
  policy = Hal::BootBattery::Policy.new(power_config)
  policy.step(power_sample.call(0), 0)
  policy.step(power_sample.call(5), 5)
  item = power_sample.call(10)
  now = 10
  item[:external_power][:sampled_at] = 5 if fault == :duplicate
  item[:external_power][:sampled_at] = 7.9 if fault == :stale
  item[:external_power][:sampled_at] = 10.1 if fault == :future
  item[:external_power][:capture_seconds] = 2.1 if fault == :slow
  if fault == :gap
    now = 16
    item = power_sample.call(now)
  end
  item[:external_power][:eligible] = false if fault == :fault
  item[:voltage] = 3_599_999 if fault == :sag
  item[:online] = false if fault == :offline
  item.delete(:external_power) if fault == :missing
  power_check.call(policy.step(item, now) == :wait, "#{fault} resets external readiness")
  power_check.call(policy.step(power_sample.call(20), 20) == :wait, "#{fault} cannot reuse an old readiness window")
end
policy = Hal::BootBattery::Policy.new(power_config)
[0, 5, 10].each do |time|
  item = power_sample.call(time)
  item[:capacity] = nil
  result = policy.step(item, time)
  power_check.call(result == (time == 10 ? :boot : :wait), "Unknown SOC alone may use complete power evidence")
end
policy = Hal::BootBattery::Policy.new(power_config.merge("externalPower" => {"enable" => false}))
[0, 5, 10, 20].each { |t| power_check.call(policy.step(power_sample.call(t), t) == :wait, "Generic policy never enables external admission implicitly") }
policy = Hal::BootBattery::Policy.new(power_config)
item = power_sample.call(0)
item[:external_power][:capture_seconds] = 2
power_check.call(policy.step(item, 2) == :wait, "Exact two-second capture and age remain eligible")
power_check.call(policy.step(power_sample.call(10), 10) == :wait, "Ten seconds alone cannot replace three samples")
power_check.call(policy.step(power_sample.call(11), 11) == :boot, "Exact ten-second maximum gap remains eligible")

root = ARGV[0]
raise "Expected power fixture root" unless root
clock_time = 100.0
clock = -> { clock_time }
battery_data = {"TYPE" => "Battery", "PRESENT" => "1", "CAPACITY" => "1",
  "VOLTAGE_NOW" => "3600000", "CURRENT_NOW" => "500000", "TEMP" => "250"}
charger_data = {"NAME" => "charger", "TYPE" => "USB", "ONLINE" => "1",
  "HEALTH" => "Good", "STATUS" => "Charging", "VOLTAGE_NOW" => "5000000",
  "INPUT_CURRENT_LIMIT" => "1800000", "CURRENT_MAX" => "1800000"}
put_supply = ->(name, data) do
  File.write(File.join(root, name, "uevent"), data.map { |k, v| "POWER_SUPPLY_#{k}=#{v}\n" }.join)
end
put_supply.call("gauge", battery_data)
put_supply.call("charger", charger_data)
reader = Hal::BootBattery::Reader.new("gauge", ["charger", "typec"], root, external_config, clock)
power_check.call(reader.read[:external_power][:eligible], "Actual reader admits complete measured input")
{"gauge" => "Battery", "charger" => "USB"}.each do |name, type|
  path = File.join(root, name, "uevent")
  File.write(path, File.read(path) + "POWER_SUPPLY_TYPE=#{type}\n")
end
policy = Hal::BootBattery::Policy.new(power_config)
[100, 105, 110].each do |time|
  clock_time = time
  sample = reader.read
  power_check.call(sample[:capacity] == 1 && sample[:external_power][:eligible], "Linux duplicate TYPE entries preserve complete external evidence")
  power_check.call(policy.step(sample, time) == (time == 110 ? :boot : :wait), "Linux duplicate TYPE entries retain ten-second power qualification")
end
path = File.join(root, "charger", "uevent")
File.write(path, File.read(path) + "POWER_SUPPLY_CURRENT_MAX=900000\n")
power_check.call(!reader.read[:external_power][:eligible], "Conflicting effective input values cannot qualify external power")
{
  "CURRENT_MAX" => ["1799999", "900000", nil, "1800000bad"],
  "INPUT_CURRENT_LIMIT" => ["1799999", nil],
  "VOLTAGE_NOW" => ["4499999", "5500001", nil],
  "STATUS" => ["Not charging", nil], "HEALTH" => ["Overheat", nil],
  "ONLINE" => ["0", nil], "NAME" => ["other", nil], "SCOPE" => ["Device"],
}.each do |key, values|
  values.each do |value|
    data = charger_data.merge(key => value)
    data.delete(key) unless value
    put_supply.call("charger", data)
    power_check.call(!reader.read[:external_power][:eligible], "Reader rejects charger #{key}=#{value.inspect}")
  end
end
put_supply.call("charger", charger_data)
{
  "PRESENT" => ["0", nil], "TYPE" => ["USB"], "SCOPE" => ["Device"],
  "VOLTAGE_NOW" => ["3599999", nil], "TEMP" => ["49", "450", nil],
  "CURRENT_NOW" => ["0", "-100000", nil, "500000bad"],
}.each do |key, values|
  values.each do |value|
    data = battery_data.merge(key => value)
    data.delete(key) unless value
    put_supply.call("gauge", data)
    power_check.call(!reader.read[:external_power][:eligible], "Reader rejects battery #{key}=#{value.inspect}")
  end
end
put_supply.call("gauge", battery_data.merge("CURRENT_NOW" => "-100000"))
power_check.call(reader.read[:external_power][:battery_current] == -100000, "Signed negative gauge current is retained as discharging evidence")
put_supply.call("gauge", battery_data)
class ChangingBootPowerReader < Hal::BootBattery::Reader
  attr_accessor :charger_reads, :replacement
  def properties(name)
    data = super
    if name == "charger"
      @charger_reads = (@charger_reads || 0) + 1
      data = data.merge(@replacement) if @charger_reads > 1
    end
    data
  end
end
changing = ChangingBootPowerReader.new("gauge", ["charger", "typec"], root, external_config, clock)
changing.replacement = {"POWER_SUPPLY_ONLINE" => "0"}
power_check.call(!changing.read[:external_power][:eligible], "Disconnect during capture rejects admission")
slow_clock = -> { clock_time += 2.1 }
slow = Hal::BootBattery::Reader.new("gauge", ["charger", "typec"], root, external_config, slow_clock)
power_check.call(!slow.read[:external_power][:eligible], "Slow capture cannot admit boot")
puts({power_checks: power_checks, passed: true}.to_json)
