# Shared MRI/MRuby fixture: only display, input and clock effects are injected.
class FakeBatteryDisplay
  attr_accessor :activity, :disable_result, :restore_result, :raise_disable
  attr_reader :calls
  def initialize
    @calls = []
    @activity = 0
    @disable_result = @restore_result = 0
  end
  def hal_set_wake_keys_only(enabled)
    @calls << [:input, enabled]
    0
  end
  def hal_wake_key_activity; @activity; end
  def hal_set_display_enabled(enabled)
    @calls << [:display, enabled]
    raise "Injected ambiguous disable" if !enabled && @raise_disable
    enabled ? @restore_result : @disable_result
  end
end
$checks = 0
def check(value, message)
  raise message unless value
  $checks += 1
end
now = 0.0
n = FakeBatteryDisplay.new
d = BatteryDisplay.new(10, n, ->() { now })
d.holding = true
d.tick
now = 9.9; d.tick
check(n.calls == [[:input, true]], "Disabled too early")
now = 10; d.tick
check(n.calls.last == [:display, false], "No timeout")
now = 500; d.tick
check(n.calls.length == 2, "Repeated disable while dark")
n.activity += 1; d.tick
check(n.calls.last == [:display, true], "Key did not restore screen")
now = 509.9; d.tick
check(n.calls.length == 3, "Wake interval too short")
now = 510; d.tick
check(n.calls.last == [:display, false], "Wake interval never expired")
d.holding = false
check(n.calls[-2..-1] == [[:display, true], [:input, false]], "Must restore before releasing wake mode")

# Repeated battery labels and a held key do not refresh the timeout.
n = FakeBatteryDisplay.new; now = 0
d = BatteryDisplay.new(10, n, ->() { now }); d.holding = true
now = 5; d.holding = true; d.tick
now = 10; d.holding = true; d.tick
check(n.calls == [[:input, true], [:display, false]], "Repeated hold refreshes timeout")

# Missing or removed input keeps the waiting screen visible, then can recover.
n = FakeBatteryDisplay.new; n.activity = -19; now = 0
d = BatteryDisplay.new(10, n, ->() { now }); d.holding = true
now = 20; d.tick
check(n.calls == [[:input, true]], "Blanked without wake input")
n.activity = 0; d.tick
now = 30; d.tick
check(n.calls.last == [:display, false], "Did not accept newly available input")
n.activity = -19; d.tick
check(n.calls.last == [:display, true], "Lost wake input did not restore screen")

# An unsupported display stays dim, with no repetitive unsupported modesets.
n = FakeBatteryDisplay.new; n.disable_result = -95; now = 0
d = BatteryDisplay.new(10, n, ->() { now }); d.holding = true
now = 10; d.tick
now = 20; d.tick
check(n.calls == [[:input, true], [:display, false]], "Unsupported backend retried")

# An exception may follow a physical modeset, so restoration remains owned.
n = FakeBatteryDisplay.new; n.raise_disable = true; n.restore_result = -5; now = 0
d = BatteryDisplay.new(10, n, ->() { now }); d.holding = true
now = 10; d.tick
check(n.calls[-2..-1] == [[:display, false], [:display, true]], "Exception abandoned restoration")
before = n.calls.length
now = 10.5; d.tick
check(n.calls.length == before, "Restore retries are not bounded")
n.restore_result = 0
now = 11; d.tick
check(n.calls.length == before + 1 && n.calls.last == [:display, true], "Restore was not retried")
now = 100; d.tick
check(n.calls.length == before + 1, "Failed timeout restarted automatically")

n = FakeBatteryDisplay.new; now = 0
d = BatteryDisplay.new(10, n, ->() { now }); d.holding = true
now = 10; d.tick
n.restore_result = -5
d.holding = false
check(!n.calls.include?([:input, false]), "Failed restore exposed wake gesture to prompt")
n.restore_result = 0
now = 11; d.tick
check(n.calls[-2..-1] == [[:display, true], [:input, false]], "Restore retry did not release input afterward")

n = FakeBatteryDisplay.new; now = 0
d = BatteryDisplay.new(0, n, ->() { now }); d.holding = true
now = 1000; d.tick
check(n.calls == [[:input, true]], "Zero timeout must stay visible")
puts "Battery display: #{$checks} checks passed"
