# Run the real splash message loop and LVGUI loop with fake rendering and IPC.
# Native tests concatenate the same source with this fixture; host tests load it.
require "json"
root = File.expand_path("..", __dir__)
source = File.read(File.join(root, "boot/lib/lvgui/lvgui/__init.rb"))
eval("module LVGUI\n" + source.lines.find { |line| line.include?("REFRESH_RATE =") } +
     source[source.index("  def self.main_loop(")...source.index("  def self.focus_group(")] + "\nend")

# Runtime fixtures (shared verbatim with the native loader).
mode = ARGV[0]
normal = 1.0 / LVGUI::REFRESH_RATE
held = {"battery_hold" => true, "label" => "Waiting for battery"}
case mode
when "hold-release"
  $updates = [[held], [held], [{"label" => "Starting"}], []]
  $delays = [normal, 0.5, 0.5, normal, normal]
when "ask"
  ask = held.merge("command" => {"name" => "ask", "identifier" => "fixture", "placeholder" => "Password"})
  $updates = [[held], [ask], [ask], [{"battery_hold" => true}], []]
  $delays = [normal, 0.5, normal, normal, 0.5, 0.5]
when "quit"
  $updates = [[held], [held.merge("command" => {"name" => "quit"})], []]
  $delays = [normal, 0.5, normal, normal]
when "dark-ask", "dark-quit", "poweroff"
  finish = case mode
  when "dark-ask"
    held.merge("command" => {"name" => "ask", "identifier" => "fixture", "placeholder" => "Password"})
  when "dark-quit"
    held.merge("command" => {"name" => "quit"})
  else
    {"label" => "Powering off", "battery_hold" => nil}
  end
  $updates = [[held], [held], [held], [finish], []]
  $delays = [normal, 0.5, 0.5, 0.5, normal, normal]
when "ordinary"
  $updates = [[{"label" => "Starting"}], [{"battery_hold" => "true"}], [{"battery_hold" => false}], []]
  $delays = [normal, normal, normal, normal, normal]
when "default-loop"
  $updates = [[], []]
  $delays = [normal, normal, normal]
else
  raise "Unknown test mode"
end
$iteration = 0
$queue = []
$ask_count = 0
$quit_count = 0
$reply_count = 0
$elapsed = 0.0
$display_calls = []
$display_enabled = true
$wake_only = false
module Process
  def self.clock_gettime(_clock); $elapsed; end
end
class SplashTestComplete < StandardError; end
module LVGL
  module Hacks
    module LVTask
      def self.handle_tasks; end
    end
  end
end
module LVGUI
  module Native
    def self.hal_set_wake_keys_only(enabled); $wake_only = enabled; 0; end
    def self.hal_wake_key_activity
      ["dark-ask", "dark-quit", "poweroff"].include?(ARGV[0]) ? 0 : -19
    end
    def self.hal_set_display_enabled(enabled)
      $display_calls << enabled
      $display_enabled = enabled
      0
    end
  end
  def self.sleep(seconds)
    expected = $delays[$iteration]
    raise "Unexpected rendering delay #{seconds} in iteration #{$iteration}; expected #{expected}" unless expected && (seconds - expected).abs < 0.000001
    if $iteration == $delays.length - 1
      raise "Missing question or reply" if ARGV[0] == "ask" && ($ask_count != 2 || $reply_count != 2)
      raise "Missing quit" if ARGV[0] == "quit" && $quit_count != 1
      if ["dark-ask", "dark-quit", "poweroff"].include?(ARGV[0])
        raise "Did not blank and restore" unless $display_calls == [false, true]
        raise "Missing dark prompt" if ARGV[0] == "dark-ask" && $ask_count != 1
        raise "Missing dark quit" if ARGV[0] == "dark-quit" && $quit_count != 1
      end
      raise SplashTestComplete
    end
    $queue = $updates[$iteration].map { |value| value.to_json }
    $elapsed += seconds
    $iteration += 1
  end
end
Configuration = {"bootBattery" => {"displayTimeoutSeconds" => 1}}
module Args
  def self.get(_name, fallback); fallback; end
end
module LibZMQ
  DONTWAIT = 1
end
module ZMQ
  class Sub
    def initialize(*args); end
    def recv(*args)
      raise Errno::EWOULDBLOCK if $queue.empty?
      $queue.shift
    end
  end
  class Pub
    def initialize(*args); end
    def send(raw)
      reply = JSON.parse(raw)
      raise "Wrong reply" unless reply == {"type" => "reply", "identifier" => "fixture", "value" => "answer"}
      $reply_count += 1
    end
  end
end
class UI
  def fade_in(*args); end
  def set_progress(*args); end
  def show_recovery_notice(*args); end
  def set_label(text)
    raise "Poweroff notice remained dark" if text == "Powering off" && !$display_enabled
  end
  def ask_user(placeholder:, identifier:, cb:)
    raise "Prompt did not restore presentation" unless $display_enabled && !$wake_only
    raise "Question changed" unless placeholder == "Password" && identifier == "fixture"
    $ask_count += 1
    cb.call("answer")
  end
  def quit!(sticky:)
    raise "Quit did not restore presentation" unless $display_enabled && !$wake_only
    $quit_count += 1
  end
end
if mode == "default-loop"
  begin
    LVGUI.main_loop
  rescue SplashTestComplete
    puts "#{mode}: passed"
    exit
  end
end

# Host runner (the native derivation replaces this with the actual source).
begin
  load File.join(root, "boot/splash/battery_display.rb")
  load File.join(root, "boot/splash/main.rb")
rescue SplashTestComplete
  puts "#{mode}: passed"
end
