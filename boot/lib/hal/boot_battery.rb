module Hal
  # Boot admission only. The kernel remains the owner of charging, source
  # negotiation, charge thresholds, voltage limits and thermal protection.
  module BootBattery
    class Reader
      def initialize(battery, inputs, root = "/sys/class/power_supply", external = nil, clock = nil)
        @battery, @inputs, @root = battery, inputs, root
        @external = external if external && external["enable"]
        @clock = clock || -> { Process.clock_gettime(Process::CLOCK_MONOTONIC) }
      end

      def properties(name)
        rows = File.read(File.join(@root, name, "uevent")).split("\n")
        return {} unless rows.all? { |row| row.match(/\A[A-Za-z0-9_]+=.*\z/) }
        pairs = rows.map { |row| row.split("=", 2) }
        pairs.each_with_object({}) do |(key, value), properties|
          # Linux may emit TYPE through both the core and driver properties.
          return {} if properties.key?(key) && properties[key] != value
          properties[key] = value
        end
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

      def signed_current(value)
        return nil unless value && value.match(/\A-?[0-9]+\z/)
        current = value.to_i
        current if current >= -5_000_000 && current <= 5_000_000
      end

      def read
        started = @clock.call if @external
        before = properties(@external["charger"]) if @external
        battery = properties(@battery)
        valid = battery["POWER_SUPPLY_TYPE"] == "Battery" &&
          battery["POWER_SUPPLY_SCOPE"] != "Device" &&
          [nil, "1"].include?(battery["POWER_SUPPLY_PRESENT"])
        online = @inputs.map do |name|
          input = @external && name == @external["charger"] ? before : properties(name)
          next nil if input["POWER_SUPPLY_TYPE"].nil? ||
            input["POWER_SUPPLY_TYPE"] == "Battery" || input["POWER_SUPPLY_SCOPE"] == "Device"
          number(input["POWER_SUPPLY_ONLINE"], 0, 1)
        end
        sample = {
          capacity: valid ? number(battery["POWER_SUPPLY_CAPACITY"], 0, 100) : nil,
          voltage: valid ? number(battery["POWER_SUPPLY_VOLTAGE_NOW"], 1) : nil,
          # One attached source is sufficient to forbid unplugged poweroff.
          # All configured sources must positively report offline for it.
          online: online.include?(1) ? true :
            (!online.empty? && online.all? { |value| value == 0 } ? false : nil),
        }
        if @external
          after = properties(@external["charger"])
          finished = @clock.call
          sample[:external_power] = external_sample(before, battery, after, started, finished)
        end
        sample
      end

      def external_sample(before, battery, after, started, finished)
        duration = finished - started
        # A single uevent is bounded by matching source-state reads. ADC
        # voltage may vary, but must be in range at both ends of capture.
        stable = %w[NAME TYPE SCOPE ONLINE HEALTH STATUS INPUT_CURRENT_LIMIT CURRENT_MAX]
        coherent = stable.all? { |key| before["POWER_SUPPLY_#{key}"] == after["POWER_SUPPLY_#{key}"] }
        minimum_input = @external["minimumInputCurrent"] || 1_800_000
        minimum_voltage = @external["minimumInputVoltage"] || 4_500_000
        maximum_voltage = @external["maximumInputVoltage"] || 5_500_000
        charger_ok = [before, after].all? do |data|
          data["POWER_SUPPLY_NAME"] == @external["charger"] &&
            data["POWER_SUPPLY_TYPE"] == "USB" && data["POWER_SUPPLY_SCOPE"] != "Device" &&
            data["POWER_SUPPLY_ONLINE"] == "1" && data["POWER_SUPPLY_HEALTH"] == "Good" &&
            data["POWER_SUPPLY_STATUS"] == "Charging" &&
            number(data["POWER_SUPPLY_INPUT_CURRENT_LIMIT"], minimum_input, 5_000_000) &&
            number(data["POWER_SUPPLY_CURRENT_MAX"], minimum_input, 5_000_000) &&
            number(data["POWER_SUPPLY_VOLTAGE_NOW"], minimum_voltage, maximum_voltage)
        end
        # Match the board's conservative 5..45 C battery alert interval.
        # Negative/zero net gauge current is not sufficient external power.
        current = signed_current(battery["POWER_SUPPLY_CURRENT_NOW"])
        battery_ok = battery["POWER_SUPPLY_TYPE"] == "Battery" &&
          battery["POWER_SUPPLY_SCOPE"] != "Device" && battery["POWER_SUPPLY_PRESENT"] == "1" &&
          number(battery["POWER_SUPPLY_VOLTAGE_NOW"], 3_600_000, 4_435_000) &&
          number(battery["POWER_SUPPLY_TEMP"], 50, 449) &&
          current && current > 0
        {
          eligible: !!(coherent && charger_ok && battery_ok && duration >= 0 && duration <= 2),
          sampled_at: finished, capture_seconds: duration,
          programmed_input: number(after["POWER_SUPPLY_INPUT_CURRENT_LIMIT"], 0, 5_000_000),
          effective_input: number(after["POWER_SUPPLY_CURRENT_MAX"], 0, 5_000_000),
          battery_current: current,
        }
      end
    end

    class Policy
      attr_reader :admission_reason
      def initialize(config)
        @config = config
        @holding = false
      end

      def step(sample, now)
        @admission_reason = nil
        capacity = sample[:capacity]
        voltage = sample[:voltage]
        minimum = @holding ? @config["resumeCapacity"] : @config["minimumCapacity"]
        ready = capacity && voltage && capacity >= minimum && voltage >= @config["minimumVoltage"]
        if ready && !@holding
          @admission_reason = :battery_reserve
          return :boot
        end

        @holding = true
        @ready_since = ready ? (@ready_since || now) : nil
        if @ready_since && now - @ready_since >= @config["stableSeconds"]
          @admission_reason = :battery_reserve
          return :boot
        end
        if external_ready?(sample, now)
          @admission_reason = :external_power
          return :boot
        end

        @offline_since = sample[:online] == false ? (@offline_since || now) : nil
        return :poweroff if @offline_since && now - @offline_since >= @config["unplugGraceSeconds"]
        :wait
      end

      def external_ready?(sample, now)
        external = @config["externalPower"]
        return false unless external && external["enable"]
        evidence = sample[:external_power] || {}
        time = evidence[:sampled_at]
        duration = evidence[:capture_seconds]
        fresh = time.is_a?(Numeric) && time >= 0 && time <= now && now - time <= 2 &&
          (!@power_last || time > @power_last)
        valid = fresh && evidence[:eligible] == true &&
          duration.is_a?(Numeric) && duration >= 0 && duration <= 2 &&
          sample[:online] == true && sample[:voltage] &&
          sample[:voltage] >= @config["minimumVoltage"]
        if !valid || (@power_last && time - @power_last > 10)
          @power_since = nil
          @power_samples = 0
        end
        @power_last = time if fresh
        return false unless valid
        @power_since ||= time
        @power_samples = (@power_samples || 0) + 1
        @power_samples >= 3 && time - @power_since >= 10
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
