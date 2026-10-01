# Monotonic countdown shared by the menu and its host-side verification.
class BootCountdown
  def initialize(seconds, now, automatic: true)
    @deadline = now + seconds
    @paused = !automatic
  end

  def pause()
    @paused = true
  end

  def paused?()
    @paused
  end

  def remaining(now)
    [(@deadline - now).ceil, 0].max
  end

  def expired?(now)
    !paused? && remaining(now) == 0
  end
end
