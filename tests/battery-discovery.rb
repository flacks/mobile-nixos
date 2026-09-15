# Run with: ruby tests/battery-discovery.rb
require "tmpdir"
require "fileutils"

module LVGUI
  module HAL; end
  class Widget
    attr_reader :text
    def set_text(text); @text = text; end
  end
end
module LVGL
  module Symbols
    CHARGE = "charge"
    BATTERY_FULL = "full"
    BATTERY_3 = "three"
    BATTERY_2 = "two"
    BATTERY_1 = "one"
    BATTERY_EMPTY = "empty"
  end
end

load File.expand_path("../boot/lib/lvgui/lvgui/hal.rb", __dir__)
load File.expand_path("../boot/lib/lvgui/lvgui/battery.rb", __dir__)

checks = 0
failures = []
check = ->(name, result) do
  checks += 1
  failures << name unless result
end

Dir.mktmpdir("mobile-battery-discovery-", "/dev/shm") do |root|
  LVGUI::HAL::Battery.send(:remove_const, :NODE_BASE)
  LVGUI::HAL::Battery.const_set(:NODE_BASE, root)
  supply = ->(name, type, scope = nil) do
    path = File.join(root, name)
    FileUtils.mkdir_p(path)
    data = "POWER_SUPPLY_NAME=#{name}\nPOWER_SUPPLY_TYPE=#{type}\n"
    data += "POWER_SUPPLY_SCOPE=#{scope}\n" if scope
    data += "POWER_SUPPLY_CAPACITY=78\nPOWER_SUPPLY_STATUS=Discharging\n"
    File.write(File.join(path, "uevent"), data)
    path
  end

  check.call("no supply is allowed during early boot", LVGUI::HAL::Battery.main_battery.nil?)
  supply.call("usb-input", "USB", "System")
  supply.call("accessory", "Battery", "Device")
  FileUtils.mkdir_p(File.join(root, "vanished-supply"))
  check.call("chargers, peripheral batteries and vanished supplies are skipped",
             LVGUI::HAL::Battery.main_battery.nil?)

  widget = LVGUI::Battery.allocate
  widget.update_text
  check.call("widget starts empty before the gauge probes", widget.text == "")

  gauge = supply.call("bq27411-0", "Battery")
  check.call("gauge is discovered by its supply type",
             LVGUI::HAL::Battery.main_battery&.name == "bq27411-0")
  widget.update_text
  check.call("widget discovers a gauge on a later refresh", widget.text == "three 78%")

  legacy = supply.call("BAT0", "Battery", "System")
  check.call("established battery names keep their selection priority",
             LVGUI::HAL::Battery.main_battery&.name == "BAT0")
  FileUtils.rm_rf(legacy)
  FileUtils.rm_rf(gauge)
  check.call("removed generic gauge is no longer returned", LVGUI::HAL::Battery.main_battery.nil?)
end

failures.each { |name| warn "FAIL: #{name}" }
puts "#{checks} checks, #{failures.length} failures"
exit(failures.empty? ? 0 : 1)
