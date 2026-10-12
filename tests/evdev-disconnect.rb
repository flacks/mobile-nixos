# Exercise the real scanner with real files and a removed device node.
# Only the libevdev FFI boundary is replaced; no input hardware is required.
require "tmpdir"

module Fiddle
  module BasicTypes; end
  module Importer
    def union(_fields)
      Class.new do
        attr_accessor :value
        def self.malloc(value)
          new.tap { |buffer| buffer.value = value }
        end
      end
    end
    def dlload(_library); end
    def extern(_signature); end
  end
end

module Linux
  module InputEventCodes
    EV_KEY = 1
    KEY_POWER = 116
  end
end

require_relative "../boot/lib/evdev/__init"

module Evdev::FFI
  def self.libevdev_new(); {}; end
  def self.libevdev_set_fd(device, fd)
    device[:held] = File.read("/proc/self/fd/#{fd}") == "held"
    0
  end
  def self.libevdev_fetch_event_value(device, _type, _code, buffer)
    buffer.value = device[:held] ? 1 : 0
    1
  end
  def self.libevdev_free(_device); end
end

class << Dir
  alias fixture_original_glob glob
  attr_accessor :fixture_devices, :fixture_removed
  def glob(pattern, *arguments)
    return fixture_original_glob(pattern, *arguments) unless pattern == "/dev/input/event*"
    devices = fixture_devices.dup
    File.unlink(fixture_removed) if fixture_removed
    self.fixture_removed = nil
    devices
  end
end

class << File
  alias fixture_original_open open
  attr_accessor :fixture_failure, :fixture_opened
  def open(path, *arguments, &block)
    if fixture_failure && path == fixture_failure[0]
      raise fixture_failure[1], path
    end
    result = fixture_original_open(path, *arguments, &block)
    fixture_opened << result if fixture_opened && !block
    result
  end
end

File.fixture_opened = []
Dir.mktmpdir("evdev-disconnect") do |directory|
  removed = File.join(directory, "event4")
  remaining = File.join(directory, "event0")
  File.write(removed, "idle")
  File.write(remaining, "held")
  Dir.fixture_devices = [removed, remaining]
  Dir.fixture_removed = removed
  raise "Remaining power key was ignored" unless Evdev.keys_held([:KEY_POWER])

  # A stale node can remain until udev removes it, but its driver is gone.
  File.write(removed, "idle")
  File.fixture_failure = [removed, Errno::ENODEV]
  raise "Disconnected driver aborted scanning" unless Evdev.keys_held([:KEY_POWER])
  File.fixture_failure = nil

  File.write(remaining, "idle")
  raise "Idle devices reported a held key" if Evdev.keys_held([:KEY_POWER])
  Dir.fixture_devices = [removed]
  Dir.fixture_removed = removed
  raise "Removed-only devices reported a held key" if Evdev.keys_held([:KEY_POWER])

  # Unrelated access failures must still be visible rather than hiding them.
  Dir.fixture_devices = [remaining]
  File.fixture_failure = [remaining, Errno::EACCES]
  begin
    Evdev.keys_held([:KEY_POWER])
    raise "Permission failure was swallowed"
  rescue Errno::EACCES
  ensure
    File.fixture_failure = nil
  end
end
raise "Input descriptor leaked" unless File.fixture_opened.all?(&:closed?)
puts "Evdev: removed nodes/drivers, remaining keys, idle state, errors and cleanup passed"
