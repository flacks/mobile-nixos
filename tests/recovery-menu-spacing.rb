# Run the packaged applet in the simulator. Supply only synthetic boot state.
module RecoveryFixture
  def exist?(path)
    return false if path == "/run/boot/generation-menu.json"
    return true if path == "/etc/boot/config"
    return ENV["VIEW"] == "ssh" if path == "/run/boot/ssh-host-key"
    super
  end

  def read(path, *args)
    case path
    when "/etc/boot/config"
      config = {"stage" => 1, "standaloneRecovery" => true}
      config["ssh"] = {"listenAddress" => "172.16.42.1", "port" => 22} unless ENV["VIEW"] == "plain"
      config.to_json
    when "/run/boot/ssh-host-key"
      "Fingerprint: SHA256:#{'A' * 43}\n"
    else
      super
    end
  end
end
class << File
  prepend RecoveryFixture
end

# Retain the SSH label so its final wrapped height is included in the check.
module CaptureConnection
  def set_text(text)
    $connection = self if text.is_a?(String) && text.start_with?("SSH: ")
    super
  end
end
module LVGL
  class LVObject; end
  class LVLabel < LVObject
    prepend CaptureConnection
  end
end

module CheckSpacing
  def main_loop(*args)
    raise "Simulator required" unless LVGL::Introspection.simulator?
    12.times do
      LVGL::Hacks::LVTask.handle_tasks
      sleep 0.02
    end
    window = BootGUI::MainWindow.instance
    screen = window.instance_variable_get(:@screen)
    top = ->(widget) {
      y = 0
      until widget.lv_obj_pointer.to_i == screen.lv_obj_pointer.to_i
        y += widget.get_y
        widget = widget.get_parent
      end
      y
    }
    boundary = top.call(window.instance_variable_get(:@background))
    # The first focus entry is a dummy. The next is Reboot to system.
    button = top.call(window.instance_variable_get(:@focus_group)[1])
    gaps = [button - boundary]
    if ENV["VIEW"] == "ssh"
      y = top.call($connection)
      gaps = [y - boundary, button - y - $connection.get_height]
    elsif $connection
      raise "Unexpected SSH label"
    end
    puts "#{ENV['VIEW']} gaps #{gaps.inspect}, expected #{LVGUI.row_padding}"
    raise "Uneven #{ENV['VIEW']} spacing #{gaps.inspect}" unless gaps.all? { |gap| gap == LVGUI.row_padding }
  end
end
module LVGUI
  class << self
    prepend CheckSpacing
  end
end
$0 = ENV["MENU"]
$PROGRAM_NAME = $0
load $0
