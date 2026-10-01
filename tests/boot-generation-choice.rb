# The native loader runner concatenates selection.rb instead of using require.
require "json"
require_relative "../boot/recovery-menu/selection"

# Match the GUI applet's API even when running under MRI on the host.
class << File
  undef_method :write if method_defined?(:write)
  alias fixture_original_open open
  def open(path, *arguments, &block)
    fixture_original_open(path == "/run/boot/choice" ? ARGV[0] : path, *arguments, &block)
  end
end
module VTConsole
  @mapped = nil
  def self.map_console(number); @mapped = number; end
  def self.mapped; @mapped; end
end
class ChoiceComplete < StandardError; end
module Kernel
  def exit(status)
    raise "Unexpected choice exit status" unless status == 0
    raise ChoiceComplete
  end
end

begin
  BootGUI.choose("/nix/store/fixture-system")
  raise "Choice did not finish the applet"
rescue ChoiceComplete
  choice = JSON.parse(File.read(ARGV[0]))
  raise "Selected system lost" unless choice["generation"] == "/nix/store/fixture-system"
  raise "Stage-1 choice requested kexec" unless choice["use_generation_kernel"] == false
  raise "Console mapping not restored" unless VTConsole.mapped == 1
end
puts "Generation choice: supported file API, complete selection and console restoration passed"
