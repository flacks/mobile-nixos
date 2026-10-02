# Exercise production selection control flow with filesystem and command seams.
require "json"
require "fileutils"
require "tmpdir"
require "singleton"

STAGE = 1
LOADER = "/loader"
Configuration = {"generationSelection" => {
  "timeout" => 5, "hostname" => "phone", "backend" => ["/nix/store/backend", "--policy", "/nix/store/policy"],
}}
module Tasks; end
class SingletonTask
  def log(_message); end
end
module Hal
  module Recovery
    def self.wants_recovery?; false; end
  end
end
module System
  class Reboot < StandardError; end
  class << self
    attr_accessor :commands, :choices
  end
  def self.run(*arguments)
    commands << arguments
    if arguments.first == LOADER
      File.write("/run/boot/choice", {generation: choices.shift, use_generation_kernel: false}.to_json)
    end
  end
  def self.exec(*arguments)
    commands << arguments
    raise Reboot
  end
end
load File.expand_path("../boot/init/tasks/switch_root.rb", __dir__)

def check(value, message)
  raise message unless value
end

Dir.mktmpdir("mobile-generation-selection-", "/dev/shm") do |directory|
  $fixture = directory
  module FixtureFiles
    def read(path, *arguments)
      super(path.start_with?("/run/boot/") ? File.join($fixture, File.basename(path)) : path, *arguments)
    end
    def write(path, *arguments)
      super(path.start_with?("/run/boot/") ? File.join($fixture, File.basename(path)) : path, *arguments)
    end
  end
  File.singleton_class.prepend(FixtureFiles)
  FileUtils.singleton_class.prepend(Module.new do
    def mkdir_p(path, *arguments)
      super(path.start_with?("/run/boot") ? $fixture : path, *arguments)
    end
  end)
  current = "/nix/store/current-system"
  previous = "/nix/store/previous-system"
  menu = {"default" => current, "choices" => [{"id" => current}, {"id" => previous}], "automatic" => true}
  task = Tasks::SwitchRoot.allocate
  task.instance_variable_set(:@generation_menu, menu)
  System.commands = []
  System.choices = [current]
  check(task.choose_generation.path == current, "Default selection changed the system")
  check(System.commands.size == 1, "Default selection ran a boot writer or reboot")

  System.commands = []
  System.choices = [previous]
  begin
    task.choose_generation
    raise "Previous system handed off using the running kernel"
  rescue System::Reboot
  end
  backend = System.commands.find { |command| command.first == "unshare" }
  check(backend && backend.last(2) == ["select", previous], "Previous generation bypassed the verified backend")
  check(backend[1..2] == ["-m", "-u"], "Backend changed parent namespaces")
  check(backend[5].include?('mount --make-rprivate /'), "Mount propagation remained shared")
  check(backend[5].include?('env -u LD_LIBRARY_PATH NIX_REMOTE=local chroot'), "Backend inherited initrd libraries or required a daemon")
  check(System.commands.last == ["reboot", "-f"], "Previous generation did not reboot through OEM firmware")

  System.commands = []
  System.choices = ["/nix/store/not-retained"]
  begin
    task.choose_generation
    raise "Unretained generation accepted"
  rescue RuntimeError => error
    raise unless error.message == "Generation is not retained"
  end
  check(System.commands.size == 1, "Unretained generation reached the boot backend")

  # Counting occurs after menu selection, while the mounted root and /run are
  # still available. An image restored by the backend must reboot through OEM
  # firmware, rather than handing old userspace the failed generation's kernel.
  attempt_task = Tasks::SwitchRoot.allocate
  attempt_task.define_singleton_method(:selected_generation) { Tasks::SwitchRoot::NixOSGeneration.new(current) }
  result = {"version" => 1, "reboot" => false}
  attempt_task.define_singleton_method(:generation_backend) do |*arguments|
    System.commands << arguments
    File.write(arguments.last, result.to_json)
  end
  System.commands = []
  attempt_task.record_boot_attempt
  check(System.commands.empty?, "Disabled recovery invoked the backend")

  Configuration["generationSelection"]["maximumBootAttempts"] = 2
  attempt_task.record_boot_attempt
  check(System.commands == [["begin-boot", current, "/run/boot/generation-attempt.json"]], "Attempt used a different generation")

  result = {"version" => 1, "reboot" => true, "generation" => previous}
  System.commands = []
  begin
    attempt_task.record_boot_attempt
    raise "Restored generation handed off using the failed kernel"
  rescue System::Reboot
  end
  check(System.commands.last(2) == [["sync"], ["reboot", "-f"]], "Fallback bypassed the OEM reboot")

  [ {"version" => 2, "reboot" => false}, {"version" => 1, "reboot" => "false"} ].each do |invalid|
    result = invalid
    System.commands = []
    begin
      attempt_task.record_boot_attempt
      raise "Invalid attempt protocol allowed handoff"
    rescue RuntimeError => error
      raise unless ["Unsupported boot attempt protocol", "Invalid boot attempt result"].include?(error.message)
    end
    check(!System.commands.any? { |command| command.first == "reboot" }, "Invalid attempt result rebooted")
  end

  task.define_singleton_method(:generation_backend) { |*_| raise "Injected writer refusal" }
  System.commands = []
  System.choices = [previous, current]
  check(task.choose_generation.path == current, "Writer refusal prevented choosing the installed system")
  failed_menu = JSON.parse(File.read("/run/boot/generation-menu.json"))
  check(!failed_menu["automatic"] && failed_menu["error"], "Writer refusal silently resumed automatic boot")
  check(!System.commands.any? { |command| command.first == "reboot" }, "Writer refusal rebooted anyway")
end
puts "Generation selection: default handoff, verified previous-image reboot, refusal and recovery passed"
