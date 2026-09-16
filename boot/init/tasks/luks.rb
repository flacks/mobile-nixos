# Opens LUKS devices
class Tasks::Luks < Task
  attr_reader :source
  attr_reader :mapper

  TRIES = 10

  class ExistingLuksTask < StandardError
  end

  class CouldNotUnlock < StandardError
  end

  def self.register(mapper, instance)
    @registry ||= {}
    unless @registry[mapper].nil? then
      raise ExistingLuksTask.new("LUKS task for '#{mapper}' already exists.")
    end
    @registry[mapper] = instance
  end

  def self.registry()
    @registry
  end

  def initialize(source, mapper, info)
    @source = source
    @mapper = mapper

    # Current known and used keys
    #    "device", # First param, source
    #    "allowDiscards",
    #    "bypassWorkqueues",
    #
    # "fallbackToPassword" also controls recovery after an unlock provider fails.
    #
    # Currently known unsupported keys (contributions welcome)
    #    "crypttabExtraOpts",
    #    "fido2",
    #    "header",
    #    "gpgCard",
    #    "keyFile",
    #    "keyFileOffset",
    #    "keyFileSize",
    #    "postOpenCommands",
    #    "preLVM",
    #    "preOpenCommands",
    #    "yubikey",
    @info = info
    if Configuration["bootBattery"] && Configuration["bootBattery"]["enable"] && !Configuration["standaloneRecovery"]
      add_dependency(:Target, :BootBattery)
    end
    @provider = (Configuration["luksUnlockProviders"] || {})[mapper]
    @cryptsetup_args = []
    if @info["allowDiscards"]
      @cryptsetup_args.concat [
        "--allow-discards",
      ]
    end
    if @info["bypassWorkqueues"] then
      @cryptsetup_args.concat [
        "--perf-no_read_workqueue",
        "--perf-no_write_workqueue",
      ]
    end

    add_dependency(:Task, Tasks::UDev.instance)
    add_dependency(:Devices, source)
    add_dependency(:Mount, "/run")
    add_dependency(:Target, :Environment)
    if @provider
      @provider["mounts"].each { |mount| add_dependency(:Mount, mount) }
    end
    # Or else we can't get the passphrase!!
    # TODO: instead of depending on the Splash Task, depend on a new type of
    #       dependency describing a "user input", which would be provided on
    #       the "message bus"
    #       e.g. `add_dependency(:Ask, :passphrase, "Passphrase for #{mapper}")`
    add_dependency(:Task, Tasks::Splash.instance)
    self.class.register(@mapper, self)
  end

  def run()
    FileUtils.mkdir_p("/run/cryptsetup")

    if @provider
      begin
        command = @provider["command"]
        program = command.first
        executable = program.start_with?("/") ? program : System.which(program)
        # Avoid mruby-process's shell fallback for an unresolved executable.
        unless executable && !executable.include?(" ") && File.file?(executable) && File.stat(executable).executable?
          raise System::CommandNotFound.new("LUKS unlock provider could not be resolved")
        end
        Progress.exec_with_message("Unlocking #{mapper}...") do
          System.run(executable, *command.drop(1), source, mapper, *@cryptsetup_args)
        end
        # A successful helper exit must correspond to an actual block mapping.
        path = "/dev/mapper/#{mapper}"
        unless File.exist?(path) && File.stat(path).blockdev?
          raise System::CommandError.new("LUKS unlock provider did not create its mapping")
        end
        Progress.update({label: nil})
        return
      rescue System::CommandError
        unless @info["fallbackToPassword"]
          System.failure("CRYPTSETUP_PROVIDER_FAILED", "Failed to unlock",
            "The unlock provider for #{mapper} failed. Passphrase recovery is disabled.",
            color: "000000", delay: 60)
          return
        end
        Progress.update({label: "Automatic unlock failed; enter recovery passphrase."})
      end
    end

    TRIES.times do
      passphrase = Progress.ask("Passphrase for #{mapper}")

      begin
        Progress.exec_with_message("Checking...") do
          args = [
            "luksOpen",
            source,
            mapper,
            "--key-file=-",
            *@cryptsetup_args,
          ]
          System.run_with_input(passphrase, "cryptsetup", *args)
        end
        Progress.update({label: nil})

        # If we're there, we're done!
        return
      rescue System::CommandError
        Progress.update({label: "Wrong passphrase given..."})
      ensure
        # Release this reference; Ruby strings are not secure-erasure buffers.
        passphrase = nil
      end
    end

    # We failed multiple times.
    System.failure("CRYPTSETUP_FAILED_UNLOCK", "Failed to unlock", "Could not unlock #{source}.\n\nTried #{TRIES} times.", color: "000000", delay: 60)
  end

  def name()
    "#{super}(#{source}, #{mapper})"
  end
end
