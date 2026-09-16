module Hal
  # Boot admission only. The kernel remains the owner of charging, source
  # negotiation, charge thresholds, voltage limits and thermal protection.
  module BootBattery
    class Reader
      def initialize(battery, inputs, root = "/sys/class/power_supply")
        @battery, @inputs, @root = battery, inputs, root
      end

      def properties(name)
        rows = File.read(File.join(@root, name, "uevent")).split("\n")
        return {} unless rows.all? { |row| row.match(/\A[A-Za-z0-9_]+=.*\z/) }
        rows.map { |row| row.split("=", 2) }.to_h
      rescue StandardError
        # A late probe, removed supply or failed read is unknown, not zero.
        {}
      end

      def number(value, minimum, maximum = nil)
        return nil unless value && value.match(/\A[0-9]+\z/)
        value = value.to_i
        return nil if value < minimum || (maximum && value > maximum)
        value
      end

      def read
        battery = properties(@battery)
        valid = battery["POWER_SUPPLY_TYPE"] == "Battery" &&
          battery["POWER_SUPPLY_SCOPE"] != "Device" &&
          [nil, "1"].include?(battery["POWER_SUPPLY_PRESENT"])
        online = @inputs.map do |name|
          input = properties(name)
          next nil if input["POWER_SUPPLY_TYPE"].nil? ||
            input["POWER_SUPPLY_TYPE"] == "Battery" || input["POWER_SUPPLY_SCOPE"] == "Device"
          number(input["POWER_SUPPLY_ONLINE"], 0, 1)
        end
        {
          capacity: valid ? number(battery["POWER_SUPPLY_CAPACITY"], 0, 100) : nil,
          voltage: valid ? number(battery["POWER_SUPPLY_VOLTAGE_NOW"], 1) : nil,
          # One attached source is sufficient to forbid unplugged poweroff.
          # All configured sources must positively report offline for it.
          online: online.include?(1) ? true :
            (!online.empty? && online.all? { |value| value == 0 } ? false : nil),
        }
      end
    end

    class Policy
      def initialize(config)
        @config = config
        @holding = false
      end

      def step(sample, now)
        capacity = sample[:capacity]
        voltage = sample[:voltage]
        minimum = @holding ? @config["resumeCapacity"] : @config["minimumCapacity"]
        ready = capacity && voltage && capacity >= minimum && voltage >= @config["minimumVoltage"]
        return :boot if ready && !@holding

        @holding = true
        @ready_since = ready ? (@ready_since || now) : nil
        return :boot if @ready_since && now - @ready_since >= @config["stableSeconds"]

        @offline_since = sample[:online] == false ? (@offline_since || now) : nil
        return :poweroff if @offline_since && now - @offline_since >= @config["unplugGraceSeconds"]
        :wait
      end
    end

    # Cap only explicitly configured displays, never raise an already dim one.
    # Restore only values still owned by this gate when boot is admitted.
    class Backlight
      def initialize(names, percent, root = "/sys/class/backlight")
        @names, @percent, @root = names, percent, root
        @changed = {}
      end

      def dim
        @names.each do |name|
          path = File.join(@root, name, "brightness")
          begin
            current = Integer(File.read(path), 10)
            maximum = Integer(File.read(File.join(@root, name, "max_brightness")), 10)
            # MRuby division can retain a fraction (1023 * 5 / 100 => 51.15).
            # Sysfs brightness accepts an integer, so round down explicitly.
            cap = [1, (maximum * @percent / 100).to_i].max
            next unless current > cap
            @changed[path] ||= [current, cap]
            File.write(path, cap.to_s)
          rescue StandardError
            # Display readiness must not turn a charge hold into boot failure.
          end
        end
      end

      def restore
        @changed.each do |path, values|
          original, cap = values
          begin
            File.write(path, original.to_s) if Integer(File.read(path), 10) == cap
          rescue StandardError
          end
        end
      end
    end
  end
end
