/* Exercise property rejection with firmware-established charging still active. */
static void check(const char *name, bool ok);
static struct fake_io probe_io;
static struct smb_chip probe_chip;
static struct smb_match_data probe_match;

static void probe_setup(void)
{
  memset(&probe_io, 0, sizeof(probe_io));
  memset(&probe_chip, 0, sizeof(probe_chip));
  probe_io.read_error = probe_io.write_error = probe_io.ignored_write = -1;
  probe_io.regs[CHARGING_ENABLE_CMD] = CHARGING_ENABLE_CMD_BIT;
  probe_io.regs[WD_CFG] = 0x42;
  probe_chip.regmap = &probe_io;
  probe_match = (struct smb_match_data) {
    .gen = SMB5, .icl_max_ua = 5000000, .icl_step_ua = 50000,
  };
  probe_properties.safety = probe_properties.gauge = true;
  probe_properties.supplier = probe_properties.ceiling = probe_properties.hold = true;
  probe_properties.limit = 900000;
  probe_properties.limit_error = 0;
  watchdog_afp = true;
  hold_balance = true;
}

static bool probe_cut_off(void)
{
  return (probe_io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT) &&
         !(probe_io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT);
}

static void probe_cases(void)
{
  probe_setup();
  check("valid configuration cuts inherited charging before IIO lookup",
        !actual_probe_config(&probe_chip, &probe_match) && probe_cut_off());
  for (int fault = 0; fault < 7; fault++) {
    probe_setup();
    switch (fault) {
    case 0: probe_properties.gauge = false; break;
    case 1: probe_properties.limit = 500000; break;
    case 2: probe_properties.limit = 600000; break;
    case 3: probe_properties.supplier = false; break;
    case 4: probe_properties.limit_error = -EIO; break;
    case 5: probe_properties.hold = false; break;
    case 6:
      probe_properties.supplier = probe_properties.ceiling = false;
      break;
    }
    check("invalid safety configuration cannot retain firmware charging",
          actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off());
    check("early config rejection preserves unrelated watchdog settings",
          probe_io.regs[WD_CFG] == 0x42);
  }
  const int controls[] = {USBIN_CMD_IL, CHARGING_ENABLE_CMD};
  for (unsigned int i = 0; i < ARRAY_SIZE(controls); i++) {
    for (int fault = 0; fault < 3; fault++) {
      probe_setup();
      if (fault == 0) probe_io.write_error = controls[i];
      if (fault == 1) probe_io.read_error = controls[i];
      if (fault == 2) probe_io.ignored_write = controls[i];
      check("unverified early cutoff rejects configuration",
            actual_probe_config(&probe_chip, &probe_match) == -EIO);
      check("both independent cutoff controls are attempted on I/O failure",
            probe_io.input_writes && probe_io.charge_writes);
    }
  }
  probe_setup();
  probe_match.gen = SMB2;
  check("unsupported hardware is rejected without SMB5 register writes",
        actual_probe_config(&probe_chip, &probe_match) == -EINVAL &&
        !probe_io.input_writes && !probe_io.charge_writes);
  probe_setup();
  watchdog_afp = hold_balance = false;
  probe_properties.safety = probe_properties.gauge = false;
  probe_properties.supplier = probe_properties.ceiling = probe_properties.hold = false;
  check("legacy opt-out retains its existing initialization contract",
        !actual_probe_config(&probe_chip, &probe_match) &&
        !probe_io.input_writes && !probe_io.charge_writes);
}
