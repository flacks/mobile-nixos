# Presentation only: PID 1 owns battery sampling, admission and poweroff.
# Keep errors here from affecting those independent safety decisions.
class BatteryDisplay
  def initialize(timeout, native = LVGUI::Native, clock = nil)
    @timeout, @native = timeout, native
    @clock = clock || ->() { Process.clock_gettime(Process::CLOCK_MONOTONIC) }
    @holding = false
    @restore_needed = false
    @failed = false
  end

  def holding=(holding)
    return if @holding == holding
    @holding = holding
    if holding
      # Reserve these gestures even on a backend that cannot turn off a panel.
      @input_ready = @native.hal_set_wake_keys_only(true) == 0
      @input_reserved = @input_ready
      @activity = @native.hal_wake_key_activity
      @deadline = @clock.call + @timeout
    else
      restore
      release_input unless @restore_needed
    end
  rescue StandardError => error
    fail_visible(error)
  end

  def tick
    now = @clock.call
    if @failed || !@holding
      # Retry a failed restore, without issuing modesets at animation rate.
      restore if @restore_needed && (!@retry_at || now >= @retry_at)
      return
    end
    return unless @input_ready && @timeout > 0
    activity = @native.hal_wake_key_activity
    if activity < 0
      # Hot removal of the last wake device must not leave a dark screen.
      restore
      @deadline = now + @timeout
    elsif activity != @activity
      restore
      @deadline = now + @timeout
    elsif now >= @deadline && !@restore_needed
      # Own restoration before the call: exceptions may follow a real modeset.
      @restore_needed = true
      result = @native.hal_set_display_enabled(false)
      unless result == 0
        # The native API guarantees a returned error leaves display state
        # unchanged. An exception is ambiguous and still requires restoration.
        @restore_needed = false
        fail_visible("display disable returned #{result}")
      end
    end
    @activity = activity
  rescue StandardError => error
    fail_visible(error)
  end

  def restore
    return unless @restore_needed
    result = @native.hal_set_display_enabled(true)
    if result == 0
      @restore_needed = false
      @retry_at = nil
      release_input unless @holding
    else
      @failed = true
      @retry_at = @clock.call + 1
      $stderr.puts "[splash] Display restore returned #{result}"
    end
  rescue StandardError => error
    @failed = true
    @retry_at = @clock.call + 1
    $stderr.puts "[splash] Display restore failed: #{error}"
  end

  def release_input
    return unless @input_reserved
    @native.hal_set_wake_keys_only(false)
    @input_reserved = false
  end

  def fail_visible(error)
    @failed = true
    $stderr.puts "[splash] Battery screen timeout disabled: #{error}"
    restore
  end
end
