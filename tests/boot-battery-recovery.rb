# Exercise actual recovery policy with physical held-key snapshots as the seam.
Configuration = {"device" => {"boot_as_recovery" => false}}
module Evdev
  @held = []
  def self.held=(keys); @held = keys; end
  def self.keys_held(keys); !(keys & @held).empty?; end
end

def check(value, message); raise message unless value; end
r = Hal::Recovery
check(!r.wants_recovery?, "Idle boot entered recovery")
r.begin_battery_hold
Evdev.held = [:KEY_VOLUMEUP]
check(!r.wants_recovery?, "Wake key selected recovery while waiting")
Evdev.held = [:KEY_VOLUMEUP, :KEY_ESC]
check(r.wants_recovery?, "Non-wake recovery key stopped working")
Evdev.held = [:KEY_VOLUMEUP]
Configuration["is_recovery"] = true
check(r.wants_recovery?, "Firmware recovery request ignored")
Configuration["is_recovery"] = false
r.end_battery_hold
check(!r.wants_recovery?, "Held wake key selected recovery on admission")
check(!r.wants_recovery?, "Empty policy poll released held key")
Evdev.held = []
check(!r.wants_recovery?, "Release selected recovery")
Evdev.held = [:KEY_VOLUMEUP]
check(r.wants_recovery?, "Fresh recovery request ignored")
Evdev.held = []
check(!r.wants_recovery?, "Recovery latched without a hold")
r.begin_battery_hold
check(r.wants_recovery?, "Pre-hold intent lost during wait")
r.end_battery_hold
check(r.wants_recovery?, "Pre-hold intent lost at admission")
puts "Battery recovery: pre-hold request and wake-release separation passed"
