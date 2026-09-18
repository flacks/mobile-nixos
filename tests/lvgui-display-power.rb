# Exercise the actual native binding without acquiring a display on the builder.
# The backend transition and retained-buffer cases run in LVGUI's check phase.
[true, false].each do |enabled|
  result = LVGUI::Native.hal_set_display_enabled(enabled)
  raise "Uninitialized backend must return a negative errno" unless result.is_a?(Integer) && result < 0
end

begin
  LVGUI::Native.hal_set_display_enabled
  raise "Missing display state was accepted"
rescue ArgumentError
end

begin
  LVGUI::Native.hal_set_display_enabled(true, false)
  raise "Extra display state was accepted"
rescue ArgumentError
end

puts "Native display power binding and unavailable-backend errors passed"

[true, false].each do |enabled|
  result = LVGUI::Native.hal_set_wake_keys_only(enabled)
  raise "Unexpected wake input result" unless result.is_a?(Integer) && result <= 0
end
raise "Uninitialized wake input must be unavailable" unless LVGUI::Native.hal_wake_key_activity < 0
puts "Native wake input bindings passed"
