/* Exercise property rejection with firmware-established charging still active. */
static void check(const char *name, bool ok);
static struct fake_io probe_io;
static struct smb_chip probe_chip;
static struct smb_match_data probe_match;
static bool probe_cut_off(void);

static void probe_setup(void)
{
  memset(&probe_io, 0, sizeof(probe_io));
  memset(&probe_chip, 0, sizeof(probe_chip));
  probe_io.read_error = probe_io.write_error = probe_io.ignored_write = -1;
  probe_io.read_error_after_write = -1;
  probe_io.regs[CHARGING_ENABLE_CMD] = CHARGING_ENABLE_CMD_BIT;
  probe_io.regs[WD_CFG] = 0x42;
  probe_chip.regmap = &probe_io;
  probe_match = (struct smb_match_data) {
    .gen = SMB5, .icl_max_ua = 5000000, .icl_step_ua = 50000,
    .fcc_step_ua = 50000, .fcc_max_ua = 3000000,
    .fv_min_uv = 3600000, .fv_max_uv = 4790000, .fv_step_uv = 10000,
  };
  probe_properties.safety = probe_properties.gauge = true;
  probe_properties.supplier = probe_properties.ceiling = probe_properties.hold = true;
  probe_properties.limit = 900000;
  probe_properties.limit_error = 0;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = false;
  probe_properties.higher_input = 1800000;
  probe_properties.higher_fcc = 2000000;
  probe_properties.active = false;
  probe_properties.active_limit = 1000000;
  probe_properties.active_error = 0;
  skin_channel_error = 0;
  watchdog_afp = true;
  hold_balance = true;
  sleep_monitor = false;
  probe_properties.boot_present = false;
  probe_properties.boot_input = 1800000;
  probe_properties.boot_error = 0;
  boot_input_cells = 1;
  probe_properties.taper_present = false;
  probe_properties.taper_uv = 4250000;
  probe_properties.taper_error = 0;taper_cells = 1;battery_info_error = 0;
}

static void taper_probe_setup(void)
{
  probe_setup();probe_properties.taper_present = probe_properties.active = true;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
}
static void taper_config_cases(void)
{
  taper_probe_setup();
  check("taper parses only behind inherited charging cutoffs",
        !actual_probe_config(&probe_chip, &probe_match) && probe_cut_off() &&
        probe_chip.taper_voltage_uv == 4250000);
  for (int three = 0; three < 2; three++) {
    for (int boot = 0; boot < 2; boot++) {
      taper_probe_setup();probe_properties.higher_input = three ? 3000000 : 1800000;
      probe_properties.boot_present = boot;sleep_monitor = true;
      check("taper supports both hardware ceilings with unchanged optional boot intent",
            !actual_probe_config(&probe_chip,&probe_match) && probe_cut_off() &&
            probe_chip.higher_input_ua == (three ? 3000000U : 1800000U) &&
            probe_chip.input_requested_ua == (boot ? 1800000U : 900000U));
    }
  }
  for (int fault = 0; fault < 15; fault++) {
    taper_probe_setup();
    if (fault == 0) probe_properties.safety = false;
    if (fault == 1) probe_properties.gauge = false;
    if (fault == 2) probe_properties.supplier = false;
    if (fault == 3) probe_properties.hold = false;
    if (fault == 4) probe_properties.active = false;
    if (fault == 5) probe_properties.higher_input_present = false;
    if (fault == 6) probe_properties.higher_fcc_present = false;
    if (fault == 7) watchdog_afp = false;
    if (fault == 8) hold_balance = false;
    if (fault == 9) probe_properties.taper_uv = 0;
    if (fault == 10) probe_properties.taper_uv = 4249999;
    if (fault == 11) probe_properties.taper_error = -EIO;
    if (fault == 12) taper_cells = 2;
    if (fault == 13) taper_cells = -EIO;
    if (fault == 14) probe_properties.ceiling = false;
    check("partial malformed taper opt-in is rejected with both cutoffs",
          actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off());
  }
  for (int control = 0; control < 2; control++) {
    for (int fault = 0; fault < 4; fault++) {
      probe_setup();probe_properties.taper_present = true;
      watchdog_afp = hold_balance = false;
      probe_properties.safety = probe_properties.gauge = probe_properties.supplier = false;
      probe_properties.ceiling = probe_properties.hold = false;
      int reg = control ? CHARGING_ENABLE_CMD : USBIN_CMD_IL;
      if (fault == 1) probe_io.write_error = reg;
      if (fault == 2) probe_io.read_error = reg;
      if (fault == 3) probe_io.ignored_write = reg;
      check("taper property alone still attempts both early cutoffs before rejecting",
            actual_probe_config(&probe_chip,&probe_match) < 0 &&
            probe_io.input_writes && probe_io.charge_writes && (fault || probe_cut_off()));
    }
  }
  taper_probe_setup();probe_match.gen = SMB2;
  check("taper refuses unsupported generation without SMB5 writes",
        actual_probe_config(&probe_chip,&probe_match) < 0 &&
        !probe_io.input_writes && !probe_io.charge_writes);

  for (int fault = 0; fault < 7; fault++) {
    taper_probe_setup();
    if (actual_probe_config(&probe_chip,&probe_match)) abort();
    /* Independently exercise real battery initialization while parser is RED. */
    probe_chip.taper_voltage_uv = 4250000;
    battery_info = (struct power_supply_battery_info) {
      .temp_alert_min=5,.temp_alert_max=45,.voltage_max_design_uv=4435000,
      .constant_charge_voltage_max_uv=4400000,.constant_charge_current_max_ua=2000000,
    };
    if (fault == 1) battery_info.constant_charge_voltage_max_uv = 4399999;
    if (fault == 2) probe_match.fv_step_uv = 30000;
    if (fault == 3) battery_info.constant_charge_voltage_max_uv = 0;
    if (fault == 4) battery_info.constant_charge_current_max_ua = 1000000;
    if (fault == 5) battery_info_error = -ENODEV;
    if (fault == 6) probe_match.fv_step_uv = 0;
    struct power_supply supply = {.drv_data=&probe_chip,.num_supplies=1};
    int rc = smb_power_supply_init(&supply);
    check("taper validates effective float and complete battery limits while off",
          (fault ? rc < 0 : !rc) && probe_cut_off() && !battery_info_refs);
  }
  probe_setup();
}

static void boot_input_config_cases(void)
{
  probe_setup();
  probe_properties.active = true;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
  probe_properties.boot_present = true;
  sleep_monitor = true;
  check("boot request selects intent with initial input and FCC still inhibited",
        !actual_probe_config(&probe_chip, &probe_match) && probe_cut_off() &&
        probe_chip.input_requested_ua == 1800000 &&
        probe_chip.input_max_ua == 900000 &&
        !probe_io.regs[USBIN_CURRENT_LIMIT_CFG] &&
        !probe_io.regs[FAST_CHARGE_CURRENT_CFG]);
  const unsigned int invalid[] = {0, 100000, 500000, 900000, 1700000, 1800001, 2000000, ~0U};
  for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
    probe_setup();
    probe_properties.active = true;
    probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
    sleep_monitor = true;
    probe_properties.boot_present = true;
    probe_properties.boot_input = invalid[i];
    check("unsupported boot intent cannot retain inherited charging",
          actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off() &&
          probe_chip.input_requested_ua == 900000);
  }
  probe_setup();
  probe_properties.boot_present = true;
  probe_properties.boot_error = -EIO;
  check("unreadable boot intent refuses behind both cutoffs",
        actual_probe_config(&probe_chip, &probe_match) == -EIO && probe_cut_off() &&
        probe_chip.input_requested_ua == 900000);
  const int cells[] = {0, 2, 3, -EINVAL, -EIO};
  for (size_t i = 0; i < ARRAY_SIZE(cells); i++) {
    probe_setup();
    probe_properties.active = true;
    probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
    probe_properties.boot_present = true;
    sleep_monitor = true;
    boot_input_cells = cells[i];
    check("boot intent requires exactly one readable u32 cell",
          actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off() &&
          probe_chip.input_requested_ua == 900000);
  }
  probe_setup();
  watchdog_afp = hold_balance = false;
  probe_properties.safety = probe_properties.supplier = probe_properties.hold = false;
  probe_properties.ceiling = false;
  probe_properties.boot_present = true;
  check("isolated boot property cuts firmware charging before rejecting",
        actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off());

  for (int fault = 0; fault < 11; fault++) {
    probe_setup();
    probe_properties.active = true;
    probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
    probe_properties.boot_present = true;
    sleep_monitor = true;
    if (fault == 0) probe_properties.higher_input_present = false;
    if (fault == 1) probe_properties.higher_fcc_present = false;
    if (fault == 2) probe_properties.active = false;
    if (fault == 3) watchdog_afp = false;
    if (fault == 4) hold_balance = false;
    if (fault == 5) sleep_monitor = false;
    if (fault == 6) probe_properties.safety = false;
    if (fault == 7) probe_properties.supplier = false;
    if (fault == 8) probe_properties.hold = false;
    if (fault == 9) skin_channel_error = -ENODEV;
    if (fault == 10) probe_properties.ceiling = false;
    check("boot intent requires complete higher configuration and all guards",
          actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off() &&
          probe_chip.input_requested_ua != 1800000);
  }
  probe_setup();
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

static void active_fcc_config_cases(void)
{
  probe_setup();
  probe_properties.active = true;
  check("explicit1A opt-in is parsed behind inherited charging cutoffs",
        !actual_probe_config(&probe_chip, &probe_match) && probe_cut_off() &&
        probe_chip.active_fcc_ua == 1000000 && probe_chip.legacy_fcc_ua == 500000);
  const unsigned int invalid[] = {0, 500000, 999999, 1000001, 1500000};
  for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
    probe_setup();
    probe_properties.active = true;
    probe_properties.active_limit = invalid[i];
    check("unsupported active-current opt-ins fail closed",
          actual_probe_config(&probe_chip, &probe_match) == -EINVAL && probe_cut_off());
  }
  probe_setup();
  probe_properties.active = true;
  probe_properties.active_error = -EIO;
  check("unreadable active-current property cannot keep inherited charging",
        actual_probe_config(&probe_chip, &probe_match) == -EIO && probe_cut_off());
  for (int error = 0; error < 4; error++) {
    probe_setup();
    probe_properties.active = true;
    if (error == 0) probe_match.fcc_step_ua = 0;
    if (error == 1) probe_match.fcc_step_ua = 60000;
    if (error == 2) probe_match.fcc_max_ua = 500000;
    if (error == 3) probe_match.fcc_step_ua = 1000;
    check("active current requires a valid representable hardware range",
          actual_probe_config(&probe_chip, &probe_match) == -EINVAL && probe_cut_off());
  }
  probe_setup();
  probe_properties.active = true;
  if (actual_probe_config(&probe_chip, &probe_match)) abort();
  /* Establish the intended opt-in for the independent initialization case
   * even while the parser above is RED, without simulating init's behavior. */
  probe_chip.active_fcc_ua = 1000000;
  probe_chip.legacy_fcc_ua = 500000;
  battery_info = (struct power_supply_battery_info) {
    .temp_alert_min = 5, .temp_alert_max = 45,
    .voltage_max_design_uv = 4435000,
    .constant_charge_voltage_max_uv = 4400000,
    .constant_charge_current_max_ua = 1000000,
  };
  struct power_supply supply = {.drv_data = &probe_chip, .num_supplies = 1};
  check("initialization declares the1A ceiling but programs legacy500mA off",
        !smb_power_supply_init(&supply) && probe_cut_off() &&
        probe_io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
        probe_chip.safety_fcc_sel == 10 && probe_chip.fcc_audit_limit_ua == 500000 &&
        probe_chip.safety_current_max == 1000000 && !battery_info_refs);
  battery_info.constant_charge_current_max_ua = 500000;
  check("an opt-in above the declared battery ceiling is rejected",
        smb_power_supply_init(&supply) == -EINVAL && probe_cut_off() && !battery_info_refs);
}

static void higher_config_cases(void)
{
  probe_setup();
  probe_properties.active = true;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
  check("higher opt-in parses both limits while boot request stays900mA",
        !actual_probe_config(&probe_chip, &probe_match) && probe_cut_off() &&
        probe_chip.higher_input_ua == 1800000 && probe_chip.higher_fcc_ua == 2000000 &&
        probe_chip.charging_skin_chan == &skin_value &&
        probe_chip.input_requested_ua == 900000 && probe_chip.input_max_ua == 900000);
  probe_setup(); probe_properties.active=true;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
  skin_channel_error=-ENODEV;
  check("higher opt-in requires named charging skin channel behind cutoffs",
        actual_probe_config(&probe_chip,&probe_match)==-ENODEV && probe_cut_off());
  for (int fault = 0; fault < 9; fault++) {
    probe_setup(); probe_properties.active = true;
    probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
    if (fault == 0) probe_properties.higher_input_present = false;
    if (fault == 1) probe_properties.higher_fcc_present = false;
    if (fault == 2) probe_properties.higher_input = 1500000;
    if (fault == 3) probe_properties.higher_fcc = 1800000;
    if (fault == 4) probe_properties.active = false;
    if (fault == 5) watchdog_afp = false;
    if (fault == 6) hold_balance = false;
    if (fault == 7) probe_match.fcc_max_ua = 1500000;
    if (fault == 8) probe_match.icl_max_ua = 1500000;
    check("incomplete or unsupported higher configuration fails behind cutoffs",
          actual_probe_config(&probe_chip, &probe_match) < 0 && probe_cut_off());
  }
  probe_setup(); probe_properties.active = true;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
  if (actual_probe_config(&probe_chip, &probe_match)) abort();
  battery_info.constant_charge_current_max_ua = 2000000;
  struct power_supply supply = {.drv_data = &probe_chip, .num_supplies = 1};
  check("higher absolute battery ceiling still initializes FCC at500mA",
        !smb_power_supply_init(&supply) && probe_cut_off() &&
        probe_chip.safety_current_max == 2000000 && probe_chip.safety_fcc_sel == 10 &&
        probe_chip.fcc_audit_limit_ua == 500000 && !battery_info_refs);
  battery_info.constant_charge_current_max_ua = 1000000;
  check("higher current rejects a mismatched battery ceiling",
        smb_power_supply_init(&supply) == -EINVAL && probe_cut_off() && !battery_info_refs);
}
