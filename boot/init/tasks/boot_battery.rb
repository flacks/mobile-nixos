# Hold normal boot in the initramfs until the battery can support startup.
# This deliberately leaves charger policy entirely in the kernel.
class Tasks::BootBattery < SingletonTask
  def self.enabled?
    config = Configuration["bootBattery"]
    config && config["enable"] && !Configuration["standaloneRecovery"]
  end

  def initialize
    return unless self.class.enabled?
    @config = Configuration["bootBattery"]
    add_dependency(:Task, Tasks::Splash.instance)
    # Splash already waits for modules and udev. Keep USB enumeration and its
    # negotiated current budget available while the main task loop is held.
    if Tasks.constants.include?(:SetupGadgetMode)
      add_dependency(:Task, Tasks::SetupGadgetMode.instance)
    end
    add_dependency(:Mount, "/sys")
    add_dependency(:Mount, "/run")
    (@config["deferredMounts"] || []).each do |mount|
      task = Tasks::Mount.registry[Tasks::Mount.normalize_mountpoint(mount)]
      raise "Missing battery-gated backing mount: #{mount}" unless task
      task.add_dependency(:Target, :BootBattery)
    end
    Targets[:BootBattery].add_dependency(:Task, self)
    Targets[:SwitchRoot].add_dependency(:Target, :BootBattery)
  end

  def now
    Process.clock_gettime(Process::CLOCK_MONOTONIC)
  end

  def run
    return unless @config
    reader = Hal::BootBattery::Reader.new(@config["battery"], @config["inputs"],
      "/sys/class/power_supply", @config["externalPower"])
    policy = Hal::BootBattery::Policy.new(@config)
    backlight = Hal::BootBattery::Backlight.new(@config["backlights"], @config["brightnessPercent"])
    FileUtils.mkdir_p("/run/boot")

    loop do
      sample = reader.read
      action = policy.step(sample, now)
      File.write("/run/boot/battery-gate.json", sample.merge(action: action,
        reason: policy.admission_reason, uptime: now).to_json)
      if action == :boot
        Hal::Recovery.end_battery_hold
        backlight.restore
        Progress.update({label: nil, battery_hold: nil})
        $logger.info("Battery boot gate admitted startup: #{policy.admission_reason}")
        return
      end

      Hal::Recovery.begin_battery_hold
      backlight.dim
      label = if sample[:capacity] && sample[:voltage]
        "Battery #{sample[:capacity]}%. Waiting for #{@config["resumeCapacity"]}% and sufficient voltage before starting."
      else
        "Waiting for battery readings. Connect a charger."
      end
      if @config["externalPower"] && @config["externalPower"]["enable"]
        label = "Battery #{sample[:capacity] || "unknown"}%. Waiting for battery reserve or stable usable charger power before starting."
      end
      label += " Connect a charger." if sample[:online] == false
      Progress.update({label: label, battery_hold: true})
      if action == :poweroff
        Progress.update({label: "Battery too low and charger disconnected. Powering off.", battery_hold: nil})
        $logger.warn("Battery boot gate requested unplugged poweroff")
        begin
          # The initrd's hardshutdown binary invokes the kernel POWER_OFF
          # syscall; do not signal PID 1 or request a reboot here.
          System.run("hardshutdown", "-p")
        rescue System::CommandError
          $logger.warn("Poweroff returned; retaining the battery boot gate")
        end
        # A failed poweroff must never admit the desktop or enter the generic
        # boot-error recovery/reboot path. Re-read supplies before any retry.
      end
      sleep(5)
    end
  end
end
