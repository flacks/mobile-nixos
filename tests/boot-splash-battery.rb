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
class SplashTestComplete < StandardError; end
module LVGL
  module Hacks
    module LVTask
      def self.handle_tasks; end
    end
  end
end
module LVGUI
  def self.sleep(seconds)
    expected = $delays[$iteration]
    raise "Unexpected rendering delay #{seconds} in iteration #{$iteration}; expected #{expected}" unless expected && (seconds - expected).abs < 0.000001
    if $iteration == $delays.length - 1
      raise "Missing question or reply" if ARGV[0] == "ask" && ($ask_count != 2 || $reply_count != 2)
      raise "Missing quit" if ARGV[0] == "quit" && $quit_count != 1
      raise SplashTestComplete
    end
    $queue = $updates[$iteration].map { |value| value.to_json }
    $iteration += 1
  end
end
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
  def set_label(*args); end
  def ask_user(placeholder:, identifier:, cb:)
    raise "Question changed" unless placeholder == "Password" && identifier == "fixture"
    $ask_count += 1
    cb.call("answer")
  end
  def quit!(sticky:)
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
  load File.join(root, "boot/splash/main.rb")
rescue SplashTestComplete
  puts "#{mode}: passed"
end
