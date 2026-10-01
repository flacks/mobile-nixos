module BootGUI
  def self.choose(generation)
    # GUI applets do not include init's File.write compatibility helper.
    File.open("/run/boot/choice", "w") do |file|
      file.write({
        generation: generation,
        use_generation_kernel: false,
      }.to_json)
    end
    VTConsole.map_console(1)
    exit 0
  end
end
