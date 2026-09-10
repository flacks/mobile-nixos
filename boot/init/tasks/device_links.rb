# The devtmpfs handed to stage 2 needs the standard descriptor aliases before
# systemd starts. Bash process substitution already uses /dev/fd in stage-2 init.
class Tasks::DeviceLinks < SingletonTask
  def initialize()
    add_dependency(:Mount, "/dev")
    add_dependency(:Mount, "/proc")
    Targets[:Devices].add_dependency(:Task, self)
    Targets[:SwitchRoot].add_dependency(:Task, self)
  end

  def run()
    {
      "fd" => "/proc/self/fd",
      "stdin" => "/proc/self/fd/0",
      "stdout" => "/proc/self/fd/1",
      "stderr" => "/proc/self/fd/2",
    }.each do |name, target|
      path = "/dev/#{name}"
      if File.symlink?(path)
        raise "Unexpected device link: #{path}" unless File.readlink(path) == target
      elsif File.exist?(path)
        raise "Unexpected device entry: #{path}"
      else
        System.symlink(target, path)
      end
    end
  end
end
