# Run with: ruby tests/usb-gadget-max-power.rb
require "minitest/autorun"
require "singleton"
require "fileutils"
require "logger"

Configuration = {}
$logger = Logger.new(File::NULL)
module Tasks; end
class SingletonTask; end

module System
  class << self
    attr_accessor :events, :fail_power_write

    def write(path, value)
      raise IOError, "simulated configfs error" if fail_power_write && path.end_with?("/MaxPower")
      events << [:write, path, value]
    end

    def symlink(source, destination)
      events << [:symlink, source, destination]
    end
  end
end

load File.expand_path("../modules/stage-1/tasks/usb-gadget-task.rb", __dir__)

class USBGadgetMaxPowerTest < Minitest::Test
  def activate(value = :missing, fail_power_write: false)
    Configuration.replace({
      "usb" => value == :missing ? {} : { "maxPower" => value },
      "boot" => { "usb" => { "functions" => { "rndis" => "rndis.usb0" } } }
    })
    System.events = []
    System.fail_power_write = fail_power_write
    gadget = System::ConfigFSUSB::Gadget.new("g1")
    gadget.features = ["rndis"]
    FileUtils.stub(:mkdir_p, ->(path) { System.events << [:mkdir, path] }) do
      Dir.stub(:children, ["test-udc"]) do
        gadget.activate!
      end
    end
    System.events
  end

  def test_existing_configurations_preserve_the_kernel_default
    [:missing, nil].each do |value|
      events = activate(value)
      refute events.any? { |event| event[1].end_with?("/MaxPower") }
      assert_equal [:write, "/sys/kernel/config/usb_gadget/g1/UDC", "test-udc"], events.last
    end
  end

  def test_explicit_budget_is_written_before_functions_and_controller_binding
    [0, 500, 900].each do |value|
      events = activate(value)
      power = events.index([:write, "/sys/kernel/config/usb_gadget/g1/configs/c.1/MaxPower", value])
      refute_nil power
      assert_operator power, :<, events.index { |event| event[0] == :symlink }
      assert_operator power, :<, events.index { |event| event[1].end_with?("/UDC") }
    end
  end

  def test_failed_budget_write_prevents_binding_the_gadget
    assert_raises(IOError) { activate(500, fail_power_write: true) }
    refute System.events.any? { |event| event[1].end_with?("/UDC") }
  end
end
