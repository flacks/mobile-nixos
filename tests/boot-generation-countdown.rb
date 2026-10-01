# Exercise the actual countdown without waiting for wall-clock time.
require_relative "../boot/recovery-menu/countdown"

def check(value, message)
  raise message unless value
end

countdown = BootCountdown.new(5, 20.0)
check(countdown.remaining(20.0) == 5, "Initial timeout changed")
check(countdown.remaining(24.01) == 1, "Fractional final second rounded down")
check(!countdown.expired?(24.99), "Boot occurred before the deadline")
check(countdown.expired?(25.0), "Unattended boot missed the deadline")
check(countdown.remaining(30.0) == 0, "Expired countdown went negative")

countdown = BootCountdown.new(5, 20.0)
countdown.pause
check(countdown.paused?, "Input did not pause automatic boot")
check(!countdown.expired?(100.0), "Paused boot resumed without selection")
countdown.pause
check(!countdown.expired?(1000.0), "Repeated input restarted automatic boot")

manual = BootCountdown.new(5, 20.0, automatic: false)
check(manual.paused?, "Recovery request started automatic boot")
check(!manual.expired?(1000.0), "Manual menu booted without selection")
puts "Generation countdown: deadline, input pause and manual recovery passed"
