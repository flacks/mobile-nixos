/* Host-only injected I/O and clock fixture for the actual driver C. */

static struct fake_io io;
static struct smb_chip chip;
static int checks, failures;
static void check(const char *name, bool ok) {
  checks++;
  if (!ok) {
    printf("FAIL: %s\n", name);
    failures++;
  }
}
static void setup(void) {
  memset(&io, 0, sizeof(io));
  memset(&chip, 0, sizeof(chip));
  queued = cancels = 0;
  chip.gen = SMB5;
  chip.safety_afp_enabled = enable_afp;
  io.prop_error = io.read_error = io.write_error = io.ignored_write = -1;
  io.read_error_after_write = -1;
  io.props[POWER_SUPPLY_PROP_PRESENT] = 1;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4100000;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 350000;
  io.props[POWER_SUPPLY_PROP_TEMP] = 250;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 60;
  io.health = POWER_SUPPLY_HEALTH_GOOD;
  io.regs[INT_RT_STS] = USBIN_PLUGIN_RT_STS_BIT;
  io.regs[FLOAT_VOLTAGE_CFG] = 80;
  io.regs[FAST_CHARGE_CURRENT_CFG] = 10;
  io.regs[SMB5_THERMREG_SRC_CFG] = 0x13;
  io.regs[USBIN_CMD_IL] = USBIN_SUSPEND_BIT;
  chip.regmap = chip.battery_psy = &io;
  chip.charge_control_start = 75;
  chip.charge_control_end = 80;
  chip.charge_control_inhibited = true;
  chip.safety_enabled = chip.safety_ready = chip.safety_input_held = true;
  chip.safety_temp_min = 50;
  chip.safety_temp_max = 450;
  chip.safety_voltage_max = 4435000;
  chip.safety_current_max = 500000;
  chip.safety_fv_sel = 80;
  chip.safety_fcc_sel = 10;
  if (smb_safety_watchdog_init(&chip))
    abort();
}
static bool stopped(void) {
  return !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT) &&
         (io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT) && chip.safety_input_held;
}
static void running(void) {
  if (smb_charge_control_apply(&chip) || stopped())
    abort();
}

static struct power_supply psy;
static void source_setup(void) {
  setup();
  memset(&supplier, 0, sizeof(supplier));
  supplier.error = supplier.change_prop = -1;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 1;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_PD;
  supplier.values[POWER_SUPPLY_PROP_VOLTAGE_MIN] = 5000000;
  supplier.values[POWER_SUPPLY_PROP_VOLTAGE_MAX] = 5000000;
  supplier.values[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 5000000;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
  chip.source_control = true;
  chip.input_max_ua = chip.input_requested_ua = 900000;
  chip.input_programmed_ua = 500000;
  chip.icl_max_ua = 5000000;
  chip.icl_step_ua = 50000;
  io.regs[USBIN_CURRENT_LIMIT_CFG] = 10;
  io.regs[USBIN_ICL_OPTIONS] = 2;
  io.regs[CMD_ICL_OVERRIDE] = 1;
  io.regs[USBIN_LOAD_CFG] = 0;
  io.regs[APSD_STATUS] = APSD_DTC_STATUS_DONE_BIT;
  io.regs[APSD_RESULT_STATUS] = DCP_CHARGER_BIT;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 74;
  jiffies = 10000;
  psy.drv_data = &chip;
  chip.chg_psy = &psy;
}

static bool usb_held(void) {
  return !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT) &&
         !(io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT) &&
         !chip.safety_input_held && chip.charge_control_inhibited;
}
static void hold_start(void) {
  source_setup();
  chip.usb_hold_enabled = true;
  running();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  if (smb_charge_control_apply(&chip) || !stopped() || !chip.usb_hold_armed)
    abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -350000;
}
static void hold_open(void) {
  hold_start();
  jiffies = chip.usb_hold_after;
  if (smb_charge_control_apply(&chip) || !usb_held())
    abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
}

static int baseline_cases(void) {
  setup();
  check("valid battery releases input and enables charging",
        smb_charge_control_apply(&chip) == 0 && !stopped() &&
            io.regs[CHARGING_ENABLE_CMD] == 1 && io.pets == 1);
  setup();
  chip.safety_ready = false;
  check("startup never enables input",
        smb_charge_control_apply(&chip) == 0 && stopped() && io.pets == 0);
  setup();
  running();
  chip.safety_stopped = true;
  check("stopped monitor cuts both",
        smb_charge_control_apply(&chip) == 0 && stopped());
  setup();
  running();
  chip.safety_user_suspend = true;
  check("manual cutoff", smb_charge_control_apply(&chip) == 0 && stopped());
  for (int i = 0; i < PROP_COUNT; i++) {
    setup();
    running();
    io.prop_error = i;
    chip.charge_control_end = 100;
    int pets = io.pets;
    check("sensor failure stops even with percentage limits off",
          smb_charge_control_apply(&chip) < 0 && stopped() && io.pets == pets);
  }
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_PRESENT] = 0;
  check("missing battery",
        smb_charge_control_apply(&chip) == -ENODEV && stopped());
  for (int temp = 50; temp <= 450; temp += 400) {
    setup();
    running();
    io.props[POWER_SUPPLY_PROP_TEMP] = temp;
    check("temperature boundary cutoff",
          smb_charge_control_apply(&chip) == -ERANGE && stopped());
  }
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  smb_charge_control_apply(&chip);
  io.props[POWER_SUPPLY_PROP_TEMP] = 440;
  check("hot recovery hysteresis holds",
        smb_charge_control_apply(&chip) < 0 && stopped());
  io.props[POWER_SUPPLY_PROP_TEMP] = 420;
  check("hot recovery inside range",
        smb_charge_control_apply(&chip) == 0 && !stopped());
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_TEMP] = 40;
  smb_charge_control_apply(&chip);
  io.props[POWER_SUPPLY_PROP_TEMP] = 60;
  check("cold recovery hysteresis holds",
        smb_charge_control_apply(&chip) < 0 && stopped());
  io.props[POWER_SUPPLY_PROP_TEMP] = 80;
  check("cold recovery inside range",
        smb_charge_control_apply(&chip) == 0 && !stopped());
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4435000;
  check("overvoltage cuts input and latches",
        smb_charge_control_apply(&chip) == -EOVERFLOW && stopped() &&
            chip.safety_fault_latch);
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4200000;
  check("cutoff cannot self-clear when voltage relaxes",
        smb_charge_control_apply(&chip) == -EOVERFLOW && stopped());
  io.regs[INT_RT_STS] = 0;
  check("physical disconnection clears latch",
        smb_charge_control_apply(&chip) == 0 && !chip.safety_fault_latch);
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 501000;
  check("measured charge current exceeds configured ceiling",
        smb_charge_control_apply(&chip) == -EFBIG && stopped());
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("overcurrent remains latched while physically connected",
        smb_charge_control_apply(&chip) == -EFBIG && stopped());
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -1500000;
  check("high discharge current is not high charge current",
        smb_charge_control_apply(&chip) == 0 && !stopped());
  setup();
  running();
  io.health = POWER_SUPPLY_HEALTH_OVERHEAT;
  check("hardware battery health fault",
        smb_charge_control_apply(&chip) == -EHWPOISON && stopped());
  setup();
  running();
  io.health = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
  check("hardware overvoltage also latches cutoff",
        smb_charge_control_apply(&chip) == -EOVERFLOW &&
            chip.safety_fault_latch && stopped());
  unsigned int corrupt[] = {FLOAT_VOLTAGE_CFG, FAST_CHARGE_CURRENT_CFG,
                            SNARL_BARK_BITE_WD_CFG, WD_CFG,
                            SMB5_THERMREG_SRC_CFG};
  for (unsigned int i = 0; i < sizeof(corrupt) / sizeof(corrupt[0]); i++) {
    setup();
    running();
    io.regs[corrupt[i]] = 0;
    check("changed hardware protection/limit configuration",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  unsigned int thermal[] = {SMB5_DIE_TEMP_STATUS, SMB5_CONNECTOR_TEMP_STATUS};
  for (unsigned int i = 0; i < 2; i++) {
    setup();
    running();
    io.regs[thermal[i]] = BIT(1);
    check("PMIC/connector high temperature",
          smb_charge_control_apply(&chip) == -EHWPOISON && stopped());
  }
  unsigned int reads[] = {INT_RT_STS,
                          SMB5_THERMREG_SRC_CFG,
                          SMB5_CONNECTOR_TEMP_STATUS,
                          SMB5_DIE_TEMP_STATUS,
                          FLOAT_VOLTAGE_CFG,
                          FAST_CHARGE_CURRENT_CFG,
                          SNARL_BARK_BITE_WD_CFG,
                          WD_CFG,
                          CHARGING_ENABLE_CMD};
  for (unsigned int i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
    setup();
    running();
    io.read_error = reads[i];
    check("hardware read error still attempts both cutoff paths",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  setup();
  running();
  io.write_error = USBIN_CMD_IL;
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("input-write failure still disables charger",
        smb_charge_control_apply(&chip) < 0 &&
            io.regs[CHARGING_ENABLE_CMD] == 0 && io.input_writes > 0 &&
            io.charge_writes > 0);
  setup();
  running();
  io.write_error = CHARGING_ENABLE_CMD;
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("charger-write failure still suspends input",
        smb_charge_control_apply(&chip) < 0 &&
            (io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT));
  setup();
  io.ignored_write = USBIN_CMD_IL;
  check("unaccepted input release fails readback and disables charging",
        smb_charge_control_apply(&chip) == -EIO && stopped());
  setup();
  io.write_error = BARK_BITE_WDOG_PET;
  check("watchdog feed failure cuts both paths",
        smb_charge_control_apply(&chip) == -EIO && stopped());
  setup();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("percentage stop inhibits input and main charging",
        smb_charge_control_apply(&chip) == 0 && !io.regs[CHARGING_ENABLE_CMD] &&
            (io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT) && io.pets == 0);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 77;
  check("percentage hysteresis remains inhibited",
        smb_charge_control_apply(&chip) == 0 && stopped());
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  check("percentage resume re-audits before releasing input",
        smb_charge_control_apply(&chip) == 0 && io.regs[CHARGING_ENABLE_CMD] &&
            !(io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT) && io.pets == 1);
  setup();
  running();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  int previous_pets = io.pets;
  check("crossing stop threshold cuts a live input",
        smb_charge_control_apply(&chip) == 0 && stopped() &&
            io.pets == previous_pets);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 77;
  check("held input persists in hysteresis band",
        smb_charge_control_apply(&chip) == 0 && stopped());
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("unsafe start threshold cannot release input",
        smb_charge_control_apply(&chip) < 0 && stopped());
  io.props[POWER_SUPPLY_PROP_TEMP] = 250;
  check("safe start threshold restores guarded charging",
        smb_charge_control_apply(&chip) == 0 && !stopped());
  setup();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 85;
  chip.safety_error = -EHWPOISON;
  check("healthy threshold hold clears stale fault status",
        smb_charge_control_apply(&chip) == 0 && stopped() &&
            !chip.safety_error);
  setup();
  chip.charge_control_end = 100;
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("100-percent preference cannot bypass safety",
        smb_charge_control_apply(&chip) < 0 && stopped());
  setup();
  chip.safety_enabled = false;
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("legacy driver behavior preserved outside opt-in",
        smb_charge_control_apply(&chip) == 0 && io.regs[CHARGING_ENABLE_CMD]);
  struct device dev = {.data = &chip};
  setup();
  running();
  check("suspend cuts input before sleeping",
        smb_suspend(&dev) == 0 && stopped() && chip.safety_stopped &&
            cancels == 1);
  check("resume only schedules an audit", smb_resume(&dev) == 0 && stopped() &&
                                              !chip.safety_stopped &&
                                              queued == 1);
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("unsafe resume cannot release input",
        smb_charge_control_apply(&chip) < 0 && stopped());
  io.props[POWER_SUPPLY_PROP_TEMP] = 250;
  check("safe resume passes complete audit",
        smb_charge_control_apply(&chip) == 0 && !stopped());
  setup();
  running();
  io.write_error = USBIN_CMD_IL;
  check("failed suspend cutoff aborts sleep and schedules retry",
        smb_suspend(&dev) < 0 && !chip.safety_stopped && queued == 1 &&
            io.regs[CHARGING_ENABLE_CMD] == 0);
  setup();
  running();
  chip.initial_charge_enable = 1;
  chip.initial_usb_suspend = 0;
  smb_restore_charge_state(&chip);
  check("probe cleanup does not restore unsafe inherited charging", stopped());
  setup();
  chip.safety_enabled = false;
  check("unguarded legacy suspend is unchanged",
        smb_suspend(&dev) == 0 && cancels == 0);

  unsigned int limit;
  source_setup();
  check("qualified fixed 5 V PD supplies the 900 mA board budget",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
  check("guarded policy programs 900 mA and begins below start",
        !smb_charge_control_apply(&chip) && !stopped() &&
            chip.input_programmed_ua == 900000 &&
            io.regs[USBIN_CURRENT_LIMIT_CFG] == 18 &&
            (io.regs[USBIN_ICL_OPTIONS] & 7) == 6 &&
            io.regs[CHARGING_ENABLE_CMD] == 1);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  check("stable source preserves a continuous cycle through 79 percent",
        !smb_charge_control_apply(&chip) && !stopped());
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("source budget cannot bypass the 80 percent input cutoff",
        !smb_charge_control_apply(&chip) && stopped());
  source_setup();
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  check("explicit Type-C current supplies the 900 mA board ceiling",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
  struct {
    int advertised;
    unsigned int expected;
  } caps[] = {{99999, 0},       {100000, 100000}, {149999, 100000},
              {150000, 150000}, {499999, 150000}, {500000, 500000},
              {899999, 500000}, {900000, 900000}, {1500000, 900000},
              {3000000, 900000}};
  for (unsigned int i = 0; i < ARRAY_SIZE(caps); i++) {
    source_setup();
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = caps[i].advertised;
    check("rounded budget never exceeds advertised current",
          !smb_source_get_limit(&chip, &limit) && limit == caps[i].expected);
  }
  int currents[] = {-1, 0, 3000001, 2147483647};
  for (unsigned int i = 0; i < ARRAY_SIZE(currents); i++) {
    source_setup();
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = currents[i];
    check("invalid source current cuts input",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  int props[] = {POWER_SUPPLY_PROP_ONLINE,      POWER_SUPPLY_PROP_USB_TYPE,
                 POWER_SUPPLY_PROP_VOLTAGE_MIN, POWER_SUPPLY_PROP_VOLTAGE_MAX,
                 POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CURRENT_MAX};
  for (unsigned int i = 0; i < ARRAY_SIZE(props); i++) {
    source_setup();
    supplier.error = props[i];
    check("failed supplier read cuts both controls",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  int voltages[] = {POWER_SUPPLY_PROP_VOLTAGE_MIN,
                    POWER_SUPPLY_PROP_VOLTAGE_MAX,
                    POWER_SUPPLY_PROP_VOLTAGE_NOW};
  for (unsigned int i = 0; i < ARRAY_SIZE(voltages); i++) {
    source_setup();
    supplier.values[voltages[i]] = 9000000;
    check("higher or variable voltage cannot open input",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  source_setup();
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 2;
  check("programmable online mode rejected",
        smb_charge_control_apply(&chip) < 0 && stopped());
  source_setup();
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_PD_PPS;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 2;
  check("active PPS contract rejected",
        smb_charge_control_apply(&chip) < 0 && stopped());
  source_setup();
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] =
      POWER_SUPPLY_USB_TYPE_PD_SPR_AVS;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 3;
  check("active AVS contract rejected",
        smb_charge_control_apply(&chip) < 0 && stopped());
  int capabilities[] = {POWER_SUPPLY_USB_TYPE_PD, POWER_SUPPLY_USB_TYPE_PD_PPS,
                        POWER_SUPPLY_USB_TYPE_PD_SPR_AVS,
                        POWER_SUPPLY_USB_TYPE_PD_PPS_SPR_AVS};
  for (unsigned int i = 0; i < ARRAY_SIZE(capabilities); i++) {
    source_setup();
    supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = capabilities[i];
    check("fixed 5 V contract accepted independently of advertised "
          "programmable capability",
          !smb_source_get_limit(&chip, &limit) && limit == 900000 &&
              !smb_charge_control_apply(&chip) &&
              chip.input_programmed_ua == 900000 && !stopped());
  }
  unsigned int results[] = {0,
                            SDP_CHARGER_BIT,
                            CDP_CHARGER_BIT,
                            OCP_CHARGER_BIT,
                            FLOAT_CHARGER_BIT,
                            QC_2P0_BIT | DCP_CHARGER_BIT,
                            QC_3P0_BIT | DCP_CHARGER_BIT};
  for (unsigned int i = 0; i < ARRAY_SIZE(results); i++) {
    source_setup();
    io.regs[APSD_RESULT_STATUS] = results[i];
    check("legacy APSD result cannot cap a validated fixed PD contract",
          !smb_source_get_limit(&chip, &limit) && limit == 900000);
  }
  source_setup();
  io.regs[APSD_STATUS] = 0;
  check("fixed PD does not wait for legacy APSD",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
  source_setup();
  io.regs[APSD_STATUS] |= QC_CHARGER_BIT;
  check("legacy QC indication does not override an active fixed PD contract",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
  source_setup();
  io.regs[APSD_RESULT_STATUS] |= ICL_OVERRIDE_LATCH_BIT;
  check("non-type APSD latch does not invalidate pure DCP",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
  source_setup();
  chip.input_max_ua = 500000;
  check("board ceiling wins over supplier capability",
        !smb_source_get_limit(&chip, &limit) && limit == 500000);
  source_setup();
  chip.input_requested_ua = 200000;
  check("userspace request is rounded downward independently",
        !smb_source_get_limit(&chip, &limit) && limit == 150000);
  source_setup();
  supplier.change_prop = POWER_SUPPLY_PROP_CURRENT_MAX;
  supplier.change_value = 500000;
  check("changing capability during reads fails closed",
        smb_charge_control_apply(&chip) == -EAGAIN && stopped());
  source_setup();
  supplier.change_prop = POWER_SUPPLY_PROP_ONLINE;
  supplier.change_value = 0;
  check("offline change during reads fails closed",
        smb_charge_control_apply(&chip) == -EAGAIN && stopped());
  source_setup();
  running();
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 0;
  check("offline supplier clears old 900 mA configuration",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.input_programmed_ua == 100000);
  source_setup();
  running();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  smb_handle_usb_plugin(0, &chip);
  check("plugin IRQ cuts old budget before worker runs",
        stopped() && chip.input_programmed_ua == 100000);
  check("source IRQ starts a complete sampling hold",
        chip.safety_start_after == jiffies + SMB_SAFETY_POLL_MS);
  jiffies = chip.safety_start_after;
  check("reconnect at 79 percent retains threshold hold",
        !smb_charge_control_apply(&chip) && stopped());
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  check("reconnected source may resume at 75 percent",
        !smb_charge_control_apply(&chip) && !stopped());
  source_setup();
  running();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 500000;
  check("reduced budget ends old cycle and programs 500 mA",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.input_programmed_ua == 500000);
  source_setup();
  running();
  io.regs[INT_RT_STS] = 0;
  check("physical absence overrides stale supplier reports",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.input_programmed_ua == 100000);
  unsigned int addresses[] = {USBIN_CURRENT_LIMIT_CFG, USBIN_ICL_OPTIONS,
                              CMD_ICL_OVERRIDE, USBIN_LOAD_CFG};
  for (unsigned int i = 0; i < ARRAY_SIZE(addresses); i++) {
    for (int mode = 0; mode < 3; mode++) {
      source_setup();
      io.regs[addresses[i]] = addresses[i] == CMD_ICL_OVERRIDE ? 0 : 0xff;
      if (mode == 0)
        io.read_error = addresses[i];
      if (mode == 1)
        io.write_error = addresses[i];
      if (mode == 2)
        io.ignored_write = addresses[i];
      check("partial limit change cuts both controls and latches",
            smb_charge_control_apply(&chip) < 0 && stopped() &&
                chip.safety_fault_latch == -ECOMM);
    }
  }
  source_setup();
  io.ignored_write = USBIN_CMD_IL;
  io.regs[USBIN_CMD_IL] = 0;
  check("failed input hold cannot change source limit",
        smb_charge_control_apply(&chip) < 0 &&
            chip.input_programmed_ua == 500000 &&
            !io.regs[CHARGING_ENABLE_CMD]);
  source_setup();
  queued = 0;
  chip.safety_ready = false;
  smb_external_power_changed(&psy);
  check("early supplier callback cannot schedule work", queued == 0);
  chip.safety_ready = true;
  smb_external_power_changed(&psy);
  check("ready supplier callback queues guarded work", queued == 1);
  chip.safety_stopped = true;
  smb_external_power_changed(&psy);
  check("suspend or removal prevents supplier requeue", queued == 1);
  source_setup();
  union power_supply_propval request = {.intval = 200000};
  check("standard input limit writes preserve source ceiling",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
                          &request) &&
            chip.input_requested_ua == 200000 &&
            chip.input_programmed_ua == 150000);
  request.intval = 900001;
  check("request above board ceiling is rejected",
        smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
                         &request) == -EINVAL &&
            chip.input_requested_ua == 200000);
  request.intval = -1;
  check("negative legacy request cannot wrap",
        smb_set_property(&psy, POWER_SUPPLY_PROP_CURRENT_MAX, &request) ==
                -EINVAL &&
            chip.input_requested_ua == 200000);
  request.intval = 900000;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 500000;
  check("legacy setter cannot exceed current source capability",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_CURRENT_MAX, &request) &&
            chip.input_requested_ua == 900000 &&
            chip.input_programmed_ua == 500000);

  hold_start();
  unsigned long deadline = chip.usb_hold_after;
  int hold_pets = io.pets;
  check("crossing 80 cuts both controls before USB hold admission",
        stopped() && chip.usb_hold_armed);
  jiffies = deadline - 1;
  check("repeated notifications cannot shorten or extend the admission wait",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.usb_hold_after == deadline && io.pets == hold_pets);
  jiffies = deadline;
  check("fresh discharge sample opens USB with main charger verified off",
        !smb_charge_control_apply(&chip) && usb_held() &&
            io.pets == hold_pets + 1);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  for (int soc = 80; soc >= 76; soc--) {
    jiffies += SMB_SAFETY_POLL_MS;
    io.props[POWER_SUPPLY_PROP_CAPACITY] = soc;
    check("USB hold persists throughout the hysteresis band",
          !smb_charge_control_apply(&chip) && usb_held());
  }
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  check("natural 75 percent restart enables charging and resets hold state",
        !smb_charge_control_apply(&chip) && !stopped() &&
            io.regs[CHARGING_ENABLE_CMD] && !chip.usb_hold_armed &&
            !chip.usb_hold_blocked);
  hold_start();
  jiffies = chip.usb_hold_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1;
  check("positive current before admission keeps input off for this cycle",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.usb_hold_blocked && !chip.usb_hold_armed);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -350000;
  jiffies += 60000;
  check("discharge after fallback cannot reopen input within the same cycle",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_blocked);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  check("fallback releases only when a new charge cycle starts",
        !smb_charge_control_apply(&chip) && io.regs[CHARGING_ENABLE_CMD] &&
            !chip.usb_hold_blocked);
  hold_open();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1000;
  check(
      "positive current during USB hold immediately selects input-off fallback",
      !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_blocked);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  chip.charge_control_end = 100;
  check("disabling thresholds starts a new cycle with all guards intact",
        !smb_charge_control_apply(&chip) && io.regs[CHARGING_ENABLE_CMD] &&
            !chip.usb_hold_blocked);
  hold_open();
  chip.charge_control_end = 77;
  check("lower target requires discharge instead of holding above the target",
        !smb_charge_control_apply(&chip) && stopped() && !chip.usb_hold_armed &&
            !chip.usb_hold_blocked);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 77;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -350000;
  check("reaching the lower target begins a fresh admission interval",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
  jiffies = chip.usb_hold_after;
  check("lowered target can enter USB hold after its fresh sample",
        !smb_charge_control_apply(&chip) && usb_held());
  hold_open();
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 500000;
  check("source reduction cuts USB hold and begins lower-budget admission",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed &&
            chip.input_programmed_ua == 500000);
  jiffies += 60000;
  check("500 mA hold contributes limited input after admission",
        !smb_charge_control_apply(&chip) && usb_held() && chip.usb_hold_armed);
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
  check("restoring 900 mA starts a fresh wait",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
  jiffies = chip.usb_hold_after;
  check("restored qualified source may supply USB hold",
        !smb_charge_control_apply(&chip) && usb_held());
  hold_open();
  smb_handle_usb_plugin(0, &chip);
  check("reconnect IRQ immediately disarms hold and cuts the old source",
        stopped() && !chip.usb_hold_armed);
  jiffies = chip.safety_start_after;
  check("source startup wait is followed by fresh hold admission",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
  jiffies = chip.usb_hold_after;
  check("reconnect within the band restores USB power with charging off",
        !smb_charge_control_apply(&chip) && usb_held());
  hold_open();
  request.intval = 0;
  check("manual cutoff disarms USB hold",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            stopped() && !chip.usb_hold_armed);
  request.intval = 1;
  check("manual resume cannot skip admission",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            stopped() && chip.usb_hold_armed);
  hold_open();
  check("suspend cuts USB hold and disarms its admission",
        !smb_suspend(&dev) && stopped() && !chip.usb_hold_armed);
  check("resume keeps input off until worker rechecks",
        !smb_resume(&dev) && stopped());
  check("first resume audit starts a fresh wait",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
  jiffies = chip.usb_hold_after;
  check("safe resume may restore USB hold after the wait",
        !smb_charge_control_apply(&chip) && usb_held());
  hold_open();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1;
  smb_charge_control_apply(&chip);
  smb_suspend(&dev);
  smb_resume(&dev);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  jiffies += 60000;
  check("suspend cannot clear a current fallback",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_blocked);
  hold_open();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1;
  smb_charge_control_apply(&chip);
  smb_handle_usb_plugin(0, &chip);
  jiffies = chip.safety_start_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("quick source reconnect cannot clear a current fallback",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_blocked);
  for (int prop = 0; prop < PROP_COUNT; prop++) {
    hold_open();
    io.prop_error = prop;
    int before_pets = io.pets;
    check("battery property failure cuts USB hold without feeding watchdog",
          smb_charge_control_apply(&chip) < 0 && stopped() &&
              !chip.usb_hold_armed && io.pets == before_pets);
  }
  for (unsigned int i = 0; i < ARRAY_SIZE(props); i++) {
    hold_open();
    supplier.error = props[i];
    check("supplier failure cuts USB hold and disarms admission",
          smb_charge_control_apply(&chip) < 0 && stopped() &&
              !chip.usb_hold_armed);
  }
  hold_open();
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  check("thermal fault cuts USB hold", smb_charge_control_apply(&chip) < 0 &&
                                           stopped() && !chip.usb_hold_armed);
  io.props[POWER_SUPPLY_PROP_TEMP] = 400;
  check("thermal recovery requires fresh admission",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
  hold_open();
  io.regs[CHARGING_ENABLE_CMD] = CHARGING_ENABLE_CMD_BIT;
  io.ignored_write = CHARGING_ENABLE_CMD;
  check("failed main-charge disable cannot retain USB input",
        smb_charge_control_apply(&chip) < 0 &&
            (io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT));
  hold_start();
  jiffies = chip.usb_hold_after;
  io.ignored_write = USBIN_CMD_IL;
  check("unaccepted USB hold release fails closed",
        smb_charge_control_apply(&chip) < 0 && stopped() &&
            !chip.usb_hold_armed);
  hold_open();
  io.write_error = BARK_BITE_WDOG_PET;
  check("watchdog feed failure terminates USB hold",
        smb_charge_control_apply(&chip) < 0 && stopped() &&
            !chip.usb_hold_armed);
  hold_open();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 501000;
  check("absolute overcurrent still latches the independent fault",
        smb_charge_control_apply(&chip) == -EFBIG && stopped() &&
            chip.safety_fault_latch == -EFBIG);
  hold_open();
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4435000;
  check("absolute voltage cutoff still latches during USB hold",
        smb_charge_control_apply(&chip) == -EOVERFLOW && stopped() &&
            chip.safety_fault_latch == -EOVERFLOW);
  hold_start();
  chip.usb_hold_armed = false;
  jiffies = ~0UL - SMB_SAFETY_POLL_MS / 2;
  /* Keep the independent startup gate satisfied across the wrap. */
  chip.safety_start_after = jiffies;
  check("admission arms correctly near jiffies wrap",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
  deadline = chip.usb_hold_after;
  jiffies = deadline - 1;
  check("jiffies wrap cannot admit USB early",
        !smb_charge_control_apply(&chip) && stopped());
  jiffies = deadline;
  check("jiffies wrap preserves the exact admission deadline",
        !smb_charge_control_apply(&chip) && usb_held());

  for (unsigned int i = 0; i < ARRAY_SIZE(results); i++) {
    source_setup();
    supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
    io.regs[APSD_RESULT_STATUS] = results[i];
    check("explicit Type-C current is independent of legacy detection",
          !smb_source_get_limit(&chip, &limit) && limit == 900000);
  }
  hold_open();
  smb_handle_usb_plugin(0, &chip);
  io.regs[APSD_RESULT_STATUS] = OCP_CHARGER_BIT;
  jiffies = chip.safety_start_after;
  check("same fixed PD source with changed OCP result starts fresh hold "
        "admission",
        !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed &&
            chip.input_programmed_ua == 900000);
  jiffies = chip.usb_hold_after;
  check("same-source OCP reconnect restores USB holding after fresh admission",
        !smb_charge_control_apply(&chip) && usb_held());
  hold_open();
  io.read_error = APSD_RESULT_STATUS;
  check("a legacy detection read is not required for a validated fixed PD "
        "contract",
        !smb_charge_control_apply(&chip) && usb_held());

  printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}

static bool afp_on(void) {
  return chip.safety_afp_armed &&
         (io.regs[WD_CFG] & WATCHDOG_TRIGGER_AFP_EN_BIT);
}
static bool afp_off(void) {
  return !chip.safety_afp_armed &&
         !(io.regs[WD_CFG] & WATCHDOG_TRIGGER_AFP_EN_BIT);
}
static void clear_cutoff_evidence(void) {
  require_cutoff_reads = true;
  input_cut_read = charge_cut_read = false;
  unsafe_disarms = 0;
}
static int policy_cases(void) {
  enable_afp = false;
  baseline_cases();
  enable_afp = true;
  baseline_cases();
  check("all existing policy paths protect input before release",
        unprotected_releases == 0);
  source_setup();
  check("startup watchdog configuration leaves AFP off", afp_off());
  running();
  check("eligible charging arms AFP", afp_on());
  clear_cutoff_evidence();
  check("normal cutoff disarms only after both readbacks",
        !smb_safety_stop(&chip) && stopped() && afp_off() && input_cut_read &&
            charge_cut_read && !unsafe_disarms);
  require_cutoff_reads = false;
  hold_open();
  check("USB system-power hold is protected", afp_on() && usb_held());
  int pets_before = io.pets;
  smb_handle_wdog_bark(0, &chip);
  check("bark IRQ itself does not feed", io.pets == pets_before);
  struct device dev = {.data = &chip};
  clear_cutoff_evidence();
  check("suspend disarms after verified cutoff",
        !smb_suspend(&dev) && stopped() && afp_off() && !unsafe_disarms);
  require_cutoff_reads = false;
  check("resume does not arm or feed before a full audit",
        !smb_resume(&dev) && afp_off() && io.pets == pets_before);
  check("resume starts fresh hold admission",
        !smb_charge_control_apply(&chip) && stopped() && afp_off());
  jiffies = chip.usb_hold_after;
  check("fresh resume admission arms before opening input",
        !smb_charge_control_apply(&chip) && afp_on() && usb_held());
  for (int control = 0; control < 2; control++) {
    for (int mode = 0; mode < 3; mode++) {
      source_setup();
      running();
      unsigned int address = control ? CHARGING_ENABLE_CMD : USBIN_CMD_IL;
      if (mode == 0)
        io.write_error = address;
      if (mode == 1)
        io.read_error = address;
      if (mode == 2)
        io.ignored_write = address;
      int clears = afp_clears, previous_pets = io.pets;
      check("failed or unverifiable cutoff preserves armed AFP without feeding",
            smb_safety_stop(&chip) < 0 && afp_on() && afp_clears == clears &&
                io.pets == previous_pets);
      io.write_error = io.read_error = io.ignored_write = -1;
      clear_cutoff_evidence();
      check("successful cutoff retry can disarm", !smb_safety_stop(&chip) &&
                                                      stopped() && afp_off() &&
                                                      !unsafe_disarms);
      require_cutoff_reads = false;
    }
  }
  for (int mode = 0; mode < 3; mode++) {
    hold_open();
    if (mode == 0)
      io.write_error = WD_CFG;
    if (mode == 1)
      io.read_error = WD_CFG;
    if (mode == 2)
      io.ignored_write = WD_CFG;
    int previous_pets = io.pets;
    check("disarm failure is returned with both paths cut and no feed",
          smb_safety_stop(&chip) < 0 && stopped() && io.pets == previous_pets &&
              chip.safety_afp_armed);
    io.write_error = io.read_error = io.ignored_write = -1;
    check("disarm can be retried without releasing input",
          !smb_safety_stop(&chip) && stopped() && afp_off());
  }
  for (int mode = 0; mode < 2; mode++) {
    hold_start();
    jiffies = chip.usb_hold_after;
    if (mode == 0)
      io.write_error = WD_CFG;
    if (mode == 1)
      io.ignored_write = WD_CFG;
    check("failed arm cannot release USB input",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  hold_open();
  io.regs[WD_CFG] &= ~WATCHDOG_TRIGGER_AFP_EN_BIT;
  pets_before = io.pets;
  check("unexpected AFP removal aborts rather than refreshing watchdog",
        smb_charge_control_apply(&chip) == -EUCLEAN && stopped() && afp_off() &&
            io.pets == pets_before);
  hold_start();
  io.regs[WD_CFG] |= WATCHDOG_TRIGGER_AFP_EN_BIT;
  pets_before = io.pets;
  check("unexpected AFP enable during held input is detected and cleared after "
        "cutoff",
        smb_charge_control_apply(&chip) == -EUCLEAN && stopped() && afp_off() &&
            io.pets == pets_before);
  hold_open();
  io.write_error = WD_CFG;
  check("failed suspend disarm aborts suspend and schedules recovery",
        smb_suspend(&dev) < 0 && stopped() && !chip.safety_stopped);
  io.write_error = -1;
  check("worker retains cutoff during recovery admission",
        !smb_charge_control_apply(&chip) && stopped() && afp_off());
  jiffies = chip.usb_hold_after;
  check("healthy recovery arms only after fresh hold admission",
        !smb_charge_control_apply(&chip) && usb_held() && afp_on());
  check("no test released USB without protection", unprotected_releases == 0);
  printf("Selective AFP total: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}

static void deadline_setup(void) {
  delay_read_addr = delay_write_addr = delay_prop = -1;
  io_delay = 0;
  require_cutoff_reads = false;
  enable_afp = true;
  hold_open();
}
static void advance_to_watchdog_deadline(long delta_ms) {
  u64 now_ms = ktime_to_ms(ktime_get_boottime());
  u64 target_ms = chip.safety_feed_deadline_ms + delta_ms;
  assert(target_ms >= now_ms);
  jiffies += target_ms - now_ms;
}
static bool timeout_latched(void) {
  return chip.safety_fault_latch == -ETIMEDOUT;
}
static int deadline_cases(void) {
  policy_cases();
  deadline_setup();
  int pets = io.pets;
  advance_to_watchdog_deadline(-1);
  check("healthy feed before bark renews the deadline",
        !smb_charge_control_apply(&chip) && usb_held() && afp_on() &&
            io.pets == pets + 1 &&
            chip.safety_feed_deadline_ms == ktime_to_ms(ktime_get_boottime()) + 16000);
  for (int delay = 0; delay <= 9000; delay += 9000) {
    deadline_setup();
    pets = io.pets;
    advance_to_watchdog_deadline(delay);
    check("bark deadline or later stops and latches without feeding",
          smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
              stopped() && afp_off() && io.pets == pets);
    check("notifications cannot clear the expired deadline latch",
          smb_charge_control_apply(&chip) == -ETIMEDOUT && stopped() &&
              io.pets == pets);
    union power_supply_propval request = {.intval = 0};
    check("manual stop succeeds while preserving the timeout latch",
          !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
              timeout_latched() && stopped());
    request.intval = 1;
    check("manual resume cannot clear a timeout latch",
          smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) ==
                  -ETIMEDOUT &&
              stopped() && io.pets == pets);
    io.regs[INT_RT_STS] = 0;
    supplier.values[POWER_SUPPLY_PROP_ONLINE] = 0;
    check("observed physical removal clears the latch with input off",
          !smb_charge_control_apply(&chip) && !chip.safety_fault_latch &&
              stopped() && !chip.safety_feed_valid);
    io.regs[INT_RT_STS] = USBIN_PLUGIN_RT_STS_BIT;
    supplier.values[POWER_SUPPLY_PROP_ONLINE] = 1;
    check("reconnected source begins fresh hold admission",
          !smb_charge_control_apply(&chip) && stopped() &&
              chip.usb_hold_armed && io.pets == pets);
    jiffies = chip.usb_hold_after;
    check("fresh admission after reconnect restores protected input",
          !smb_charge_control_apply(&chip) && usb_held() && afp_on() &&
              io.pets == pets + 1);
  }
  deadline_setup();
  pets = io.pets;
  advance_to_watchdog_deadline(0);
  union power_supply_propval request = {.intval = 0};
  check("manual stop as the first late operation records timeout before "
        "disarming",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            timeout_latched() && stopped() && afp_off() && io.pets == pets);
  deadline_setup();
  pets = io.pets;
  advance_to_watchdog_deadline(0);
  struct device dev = {.data = &chip};
  check("late suspend still cuts paths but preserves the missed deadline",
        !smb_suspend(&dev) && timeout_latched() && stopped() && afp_off());
  smb_resume(&dev);
  check("resume after late suspend cannot refeed",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && stopped() &&
            io.pets == pets);
  deadline_setup();
  pets = io.pets;
  check("timely suspend disarms without a timeout",
        !smb_suspend(&dev) && !chip.safety_fault_latch && stopped() &&
            afp_off());
  jiffies += 3600000;
  smb_resume(&dev);
  check("long intentional sleep does not create a deadline fault",
        !smb_charge_control_apply(&chip) && !chip.safety_fault_latch &&
            stopped());
  jiffies = chip.usb_hold_after;
  check("normal wake reenters with a fresh deadline",
        !smb_charge_control_apply(&chip) && usb_held() && afp_on() &&
            io.pets == pets + 1);
  deadline_setup();
  pets = io.pets;
  request.intval = 0;
  smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request);
  jiffies += 3600000;
  request.intval = 1;
  check("long intentional manual stop does not create a deadline fault",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            !chip.safety_fault_latch && stopped() && io.pets == pets);
  deadline_setup();
  pets = io.pets;
  advance_to_watchdog_deadline(-1);
  delay_prop = POWER_SUPPLY_PROP_TEMP;
  io_delay = 2;
  check("audit crossing the deadline cuts off before another feed",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
            stopped() && io.pets == pets);
  deadline_setup();
  pets = io.pets;
  advance_to_watchdog_deadline(-1);
  delay_write_addr = BARK_BITE_WDOG_PET;
  io_delay = 2;
  check("late feed completion cannot overwrite the old expired deadline",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
            stopped() && afp_off() && io.pets == pets + 1);
  deadline_setup();
  request.intval = 0;
  advance_to_watchdog_deadline(-1);
  delay_write_addr = WD_CFG;
  io_delay = 2;
  check("slow disarm records expiry before invalidating the deadline",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            timeout_latched() && stopped() && afp_off());
  deadline_setup();
  smb_safety_stop(&chip);
  chip.usb_hold_armed = false;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  delay_write_addr = BARK_BITE_WDOG_PET;
  io_delay = 16000;
  check("slow first feed cannot arm or release input",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
            stopped() && afp_off());
  deadline_setup();
  smb_safety_stop(&chip);
  chip.usb_hold_armed = false;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  delay_write_addr = WD_CFG;
  io_delay = 16000;
  check("slow AFP arm cannot release input after its deadline",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
            stopped() && afp_off());
  deadline_setup();
  smb_safety_stop(&chip);
  chip.usb_hold_armed = false;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  delay_write_addr = USBIN_CMD_IL;
  io_delay = 16000;
  check("late input-write completion is detected and both paths recut",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
            stopped() && afp_off());
  for (int control = 0; control < 2; control++) {
    deadline_setup();
    pets = io.pets;
    advance_to_watchdog_deadline(0);
    io.write_error = control ? CHARGING_ENABLE_CMD : USBIN_CMD_IL;
    check("failed cutoff after timeout retains AFP and forbids feeding",
          smb_charge_control_apply(&chip) < 0 && timeout_latched() &&
              afp_on() && io.pets == pets);
    io.write_error = -1;
    check("cutoff retry keeps the timeout latch",
          smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
              stopped() && afp_off() && io.pets == pets);
  }
  deadline_setup();
  smb_safety_stop(&chip);
  chip.usb_hold_armed = false;
  jiffies = ~0UL - 10000;
  test_clock_offset = 1000 - jiffies;
  chip.safety_start_after = jiffies;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  check("watchdog deadline uses boottime independently of jiffies wrap",
        !smb_charge_control_apply(&chip) && afp_on() &&
            chip.safety_feed_deadline_ms ==
                ktime_to_ms(ktime_get_boottime()) + 16000);
  advance_to_watchdog_deadline(0);
  check("expiry comparison survives jiffies wrap",
        jiffies < 16000 && smb_charge_control_apply(&chip) == -ETIMEDOUT &&
            timeout_latched() && stopped());
  test_clock_offset = 0;

  deadline_setup();
  pets = io.pets;
  advance_to_watchdog_deadline(0);
  io.regs[INT_RT_STS] = 0;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 0;
  check("physical absence seen first cannot be immediately relatched on disarm",
        !smb_charge_control_apply(&chip) && !chip.safety_fault_latch &&
            stopped() && afp_off() && io.pets == pets);
  deadline_setup();
  pets = io.pets;
  advance_to_watchdog_deadline(0);
  smb_handle_usb_plugin(0, &chip);
  check("source IRQ without observed absence cannot erase a timeout",
        timeout_latched() && stopped() && afp_off() && io.pets == pets);
  jiffies = chip.safety_start_after;
  check("quick return with no observed absence retains the timeout latch",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
            stopped() && io.pets == pets);
  io.read_error = INT_RT_STS;
  check("failed presence read cannot clear the timeout latch",
        smb_charge_control_apply(&chip) < 0 && timeout_latched() && stopped() &&
            io.pets == pets);
  deadline_setup();
  advance_to_watchdog_deadline(0);
  chip.safety_fault_latch = -EOVERFLOW;
  check("deadline handling preserves an earlier voltage fault",
        smb_charge_control_apply(&chip) == -EOVERFLOW &&
            chip.safety_fault_latch == -EOVERFLOW && stopped());
  enable_afp = false;
  hold_open();
  pets = io.pets;
  jiffies += 60000;
  check("default-off policy retains existing long-gap behavior",
        !smb_charge_control_apply(&chip) && usb_held() && io.pets == pets + 1 &&
            !chip.safety_fault_latch);
  printf("Deadline total: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}

static void legacy_setup(int result, int enumerated) {
  source_setup();
  enable_afp = true;
  chip.safety_afp_enabled = true;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 0;
  io.regs[APSD_STATUS] =
      APSD_DTC_STATUS_DONE_BIT | (enumerated ? ENUMERATION_DONE_BIT : 0);
  io.regs[APSD_RESULT_STATUS] = result;
  apsd_change_after = apsd_reads = 0;
}
static int legacy_cases(void) {
  deadline_cases();
  unsigned int limit;
  int recognized[] = {SDP_CHARGER_BIT, CDP_CHARGER_BIT, DCP_CHARGER_BIT,
                      OCP_CHARGER_BIT};
  for (unsigned int i = 0; i < ARRAY_SIZE(recognized); i++) {
    legacy_setup(recognized[i], 1);
    unsigned int expected =
        (recognized[i] == CDP_CHARGER_BIT || recognized[i] == DCP_CHARGER_BIT)
            ? 900000
            : 500000;
    check("default-current detected source supplies bounded input",
          !smb_source_get_limit(&chip, &limit) && limit == expected);
    check("low battery receives guarded legacy charging",
          !smb_charge_control_apply(&chip) && !stopped() && afp_on() &&
              io.regs[CHARGING_ENABLE_CMD] == 1 &&
              !(io.regs[USBIN_CMD_IL] & 1) &&
              chip.input_programmed_ua == expected);
  }
  legacy_setup(SDP_CHARGER_BIT, 0);
  check("unenumerated default USB uses one 100 mA unit load",
        !smb_source_get_limit(&chip, &limit) && limit == 100000);
  legacy_setup(DCP_CHARGER_BIT, 0);
  chip.input_requested_ua = 150000;
  check("legacy fallback honors a smaller explicit request",
        !smb_source_get_limit(&chip, &limit) && limit == 150000);
  legacy_setup(DCP_CHARGER_BIT, 0);
  chip.input_max_ua = 100000;
  check("legacy fallback honors a smaller board limit",
        !smb_source_get_limit(&chip, &limit) && limit == 100000);
  int unknown[] = {0, FLOAT_CHARGER_BIT, QC_2P0_BIT, QC_3P0_BIT,
                   SDP_CHARGER_BIT | DCP_CHARGER_BIT};
  for (unsigned int i = 0; i < ARRAY_SIZE(unknown); i++) {
    legacy_setup(unknown[i], 1);
    int pets = io.pets;
    check("unknown or conflicting legacy detection cannot release input",
          smb_charge_control_apply(&chip) < 0 && stopped() && afp_off() &&
              io.pets == pets);
  }
  legacy_setup(DCP_CHARGER_BIT, 0);
  io.regs[APSD_STATUS] = 0;
  check("incomplete detection waits with both paths off",
        smb_charge_control_apply(&chip) == -EAGAIN && stopped());
  int registers[] = {APSD_STATUS, APSD_RESULT_STATUS};
  for (unsigned int i = 0; i < ARRAY_SIZE(registers); i++) {
    legacy_setup(DCP_CHARGER_BIT, 0);
    io.read_error = registers[i];
    check("legacy detection read failure cuts both paths",
          smb_charge_control_apply(&chip) == -EIO && stopped() && afp_off());
  }
  legacy_setup(DCP_CHARGER_BIT, 0);
  apsd_change_after = 2;
  apsd_new_value = SDP_CHARGER_BIT;
  check("legacy detection budget change during admission is rejected",
        smb_charge_control_apply(&chip) == -EAGAIN && stopped());
  apsd_change_after = 0;
  int props[] = {POWER_SUPPLY_PROP_ONLINE,      POWER_SUPPLY_PROP_USB_TYPE,
                 POWER_SUPPLY_PROP_VOLTAGE_MIN, POWER_SUPPLY_PROP_VOLTAGE_MAX,
                 POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CURRENT_MAX};
  for (unsigned int i = 0; i < ARRAY_SIZE(props); i++) {
    legacy_setup(DCP_CHARGER_BIT, 0);
    supplier.error = props[i];
    check("default fallback does not hide supplier read errors",
          smb_charge_control_apply(&chip) == -ENODEV && stopped());
    legacy_setup(DCP_CHARGER_BIT, 0);
    supplier.change_prop = props[i];
    supplier.change_value = -1;
    check("every supplier property is revalidated before input release",
          smb_charge_control_apply(&chip) == -EAGAIN && stopped());
  }
  int pds[] = {POWER_SUPPLY_USB_TYPE_PD, POWER_SUPPLY_USB_TYPE_PD_PPS,
               POWER_SUPPLY_USB_TYPE_PD_SPR_AVS,
               POWER_SUPPLY_USB_TYPE_PD_PPS_SPR_AVS};
  for (unsigned int i = 0; i < ARRAY_SIZE(pds); i++) {
    legacy_setup(DCP_CHARGER_BIT, 0);
    supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = pds[i];
    check("zero active PD current cannot fall back to legacy detection",
          smb_charge_control_apply(&chip) == -ERANGE && stopped());
  }
  int budgets[] = {100000, 150000, 500000};
  for (unsigned int i = 0; i < ARRAY_SIZE(budgets); i++) {
    deadline_setup();
    union power_supply_propval request = {.intval = budgets[i]};
    int pets = io.pets;
    check("lower budget first cuts both paths and starts admission",
          !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
                            &request) &&
              stopped() && afp_off() && chip.usb_hold_armed && io.pets == pets);
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -350000;
    jiffies = chip.usb_hold_after;
    check("battery assistance does not prohibit limited source input",
          !smb_charge_control_apply(&chip) && usb_held() && afp_on() &&
              chip.input_programmed_ua == budgets[i]);
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1000;
    check("unexpected battery charging still blocks a limited input hold",
          !smb_charge_control_apply(&chip) && stopped() && afp_off() &&
              chip.usb_hold_blocked);
    deadline_setup();
    request.intval = budgets[i];
    smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request);
    jiffies = chip.usb_hold_after;
    smb_charge_control_apply(&chip);
    pets = io.pets;
    advance_to_watchdog_deadline(0);
    check("limited input retains deadline cutoff and no refeed",
          smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
              stopped() && afp_off() && io.pets == pets);
  }

  int advertised[] = {100000, 150000, 500000, 900000, 1500000, 3000000};
  for (unsigned int i = 0; i < ARRAY_SIZE(advertised); i++) {
    legacy_setup(0, 0);
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = advertised[i];
    unsigned int expected = advertised[i] < 900000 ? advertised[i] : 900000;
    io.read_error = APSD_STATUS;
    check("positive Type-C source uses its own budget without BC1.2 reads",
          !smb_source_get_limit(&chip, &limit) && limit == expected);
    chip.input_requested_ua = 100000;
    check("Type-C advertisement cannot exceed a lower requested ceiling",
          !smb_source_get_limit(&chip, &limit) && limit == 100000);
  }
  int charging_ports[] = {CDP_CHARGER_BIT, DCP_CHARGER_BIT};
  for (unsigned int i = 0; i < ARRAY_SIZE(charging_ports); i++) {
    legacy_setup(charging_ports[i], 0);
    chip.usb_hold_enabled = true;
    check("recognized charging port can charge within the board ceiling",
          !smb_charge_control_apply(&chip) &&
              chip.input_programmed_ua == 900000 && afp_on());
    io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
    check("recognized charging port honors upper threshold and fresh hold "
          "admission",
          !smb_charge_control_apply(&chip) && stopped() && chip.usb_hold_armed);
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    jiffies = chip.usb_hold_after;
    check("recognized charging port can supply guarded system power",
          !smb_charge_control_apply(&chip) && usb_held() && afp_on());
    legacy_setup(charging_ports[i], 0);
    chip.input_requested_ua = 500000;
    check("BC1.2 capability cannot raise a reduced request",
          !smb_source_get_limit(&chip, &limit) && limit == 500000);
    legacy_setup(charging_ports[i], 0);
    supplier.values[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 9000000;
    check("recognized BC1.2 cannot admit a higher voltage",
          smb_charge_control_apply(&chip) == -ERANGE && stopped());
  }
  printf("Normal source total: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}

static void balance_setup(unsigned int budget) {
  hold_balance = false;
  test_clock_offset = 0;
  deadline_setup();
  hold_balance = true;
  chip.usb_hold_armed = false;
  chip.input_requested_ua = budget;
  if (smb_hold_pause_input(&chip) || smb_charge_control_apply(&chip) ||
      !stopped())
    abort();
  jiffies = chip.usb_hold_after;
  if (smb_charge_control_apply(&chip) || !usb_held() ||
      !chip.hold_balance.initialized)
    abort();
}
static int tick(int ua, unsigned long ms) {
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = ua;
  jiffies += ms;
  return smb_charge_control_apply(&chip);
}
static int baseline_main(void) {
  legacy_cases();
  balance_setup(500000);
  check("500 mA accounting opts into the physically tested HC mode",
        (io.regs[USBIN_ICL_OPTIONS] & 7) == 1 &&
            !(io.regs[CMD_ICL_OVERRIDE] & 1) && (io.regs[USBIN_LOAD_CFG] & 16));
  check("normal holding polls every second",
        smb_charge_control_poll_delay(&chip) == 1000);
  check("positive current is accounted without losing useful input",
        !tick(54000, 1000) && usb_held() &&
            chip.hold_balance.charge_uams == 54000000);
  u64 last = chip.hold_balance.last_ms;
  s64 debt = chip.hold_balance.charge_uams;
  bool early = true;
  for (int n = 0; n < 99; n++) {
    jiffies++;
    if (smb_charge_control_apply(&chip) || chip.hold_balance.last_ms != last ||
        chip.hold_balance.charge_uams != debt)
      early = false;
  }
  check("notification bursts neither double count nor delay accounting",
        early && smb_charge_control_poll_delay(&chip) == 901);
  for (unsigned int budget = 100000; budget <= 900000; budget += 400000) {
    balance_setup(budget);
    check("all admitted budgets use the same bounded account",
          !tick(-2000000, 1000) && usb_held() &&
              chip.hold_balance.charge_uams == -SMB_HOLD_BUDGET_UAMS);
  }
  balance_setup(500000);
  bool sustained = true;
  for (int n = 0; n < 17; n++)
    if (tick(100000, 1000) || !usb_held())
      sustained = false;
  check("positive allowance remains available before its boundary", sustained);
  check("allowance boundary stops input and AFP with main off",
        !tick(100000, 1000) && stopped() && afp_off() &&
            chip.hold_balance.suspended &&
            chip.hold_balance.charge_uams == SMB_HOLD_BUDGET_UAMS);
  check("input-off accounting remains on its one-second cadence",
        smb_charge_control_poll_delay(&chip) == 1000);
  check("overshoot during input-off interval is retained",
        !tick(50000, 1000) && stopped() &&
            chip.hold_balance.charge_uams == 1850000000);
  check("partial repayment cannot reopen input",
        !tick(-1000000, 1000) && stopped() &&
            chip.hold_balance.charge_uams == 850000000);
  check("measured repayment readmits protected input",
        !tick(-1000000, 1000) && usb_held() && afp_on() &&
            chip.hold_balance.charge_uams == -150000000);
  balance_setup(500000);
  bool hour = true;
  for (int n = 0; n < 3600; n++)
    if (tick(0, 1000) || !usb_held())
      hour = false;
  check("normal holding has no diagnostic expiry or SOC window",
        hour && chip.hold_balance.initialized);

  // Source and manual lifecycle cuts retain debt and never credit an off gap.
  balance_setup(500000);
  chip.hold_balance.charge_uams = 400000000;
  jiffies += 200;
  union power_supply_propval request = {.intval = 900000};
  check("source budget change pauses after verified input cutoff",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
                          &request) &&
            stopped() && chip.hold_balance.paused && !chip.hold_balance.fault);
  check("short unobserved input tail receives a conservative debit",
        chip.hold_balance.charge_uams == 500000000);
  last = chip.hold_balance.resume_after_ms;
  debt = chip.hold_balance.charge_uams;
  check("repeated input-off callbacks cannot refresh pause or erase debt",
        !smb_hold_pause_input(&chip) &&
            chip.hold_balance.resume_after_ms == last &&
            chip.hold_balance.charge_uams == debt);
  jiffies = chip.usb_hold_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -400000;
  check("first fresh off sample preserves debt without crediting the gap",
        !smb_charge_control_apply(&chip) && stopped() &&
            !chip.hold_balance.paused && chip.hold_balance.charge_uams == debt);
  check("fresh partial discharge still holds input",
        !tick(-400000, 1000) && stopped());
  check("fresh repayment after source change restores the new budget",
        !tick(-400000, 1000) && usb_held() &&
            chip.input_programmed_ua == 900000);
  balance_setup(500000);
  tick(-400000, 1000);
  request.intval = 0;
  check("manual stop discards accumulated discharge credit",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            stopped() && chip.hold_balance.paused &&
            chip.hold_balance.charge_uams == 0);
  jiffies += 3600000;
  request.intval = 1;
  check("long manual stop does not invent a monitoring fault",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) &&
            stopped() && !chip.hold_balance.fault);
  jiffies = chip.usb_hold_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("manual resume waits for fresh input-off data",
        !smb_charge_control_apply(&chip) && usb_held() &&
            chip.hold_balance.charge_uams == 0);
  balance_setup(500000);
  tick(50000, 1000);
  jiffies += 100;
  struct device dev = {.data = &chip};
  check("system suspend verifies cutoff and preserves positive debt",
        !smb_suspend(&dev) && stopped() && chip.hold_balance.paused &&
            chip.hold_balance.charge_uams == 100000000);
  jiffies += 3600000;
  smb_resume(&dev);
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -500000;
  check("long sleep cannot be counted as discharge credit",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.hold_balance.charge_uams == 100000000);
  check("fresh discharge after resume readmits useful input",
        !tick(-500000, 1000) && usb_held());

  // Account faults survive source/notification changes until a real charge
  // cycle.
  balance_setup(500000);
  int pets = io.pets;
  check("missing input-on sample fails closed before feeding",
        tick(0, 1501) == -ENODATA && stopped() && chip.hold_balance.fault &&
            io.pets == pets);
  io.regs[INT_RT_STS] = 0;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 0;
  smb_handle_usb_plugin(0, &chip);
  smb_charge_control_apply(&chip);
  io.regs[INT_RT_STS] = USBIN_PLUGIN_RT_STS_BIT;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 1;
  smb_handle_usb_plugin(0, &chip);
  jiffies = chip.safety_start_after;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  check("reconnection cannot erase the account fault",
        smb_charge_control_apply(&chip) == -ENODATA && stopped() &&
            chip.hold_balance.fault);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  check("verified permitted recharge creates a new accounting epoch",
        !smb_charge_control_apply(&chip) && !chip.charge_control_inhibited &&
            afp_on() && !chip.hold_balance.initialized &&
            !chip.hold_balance.fault && chip.hold_balance.charge_uams == 0);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("natural upper threshold discards the active-charge average first",
        !smb_charge_control_apply(&chip) && stopped() &&
            !chip.hold_balance.initialized);
  jiffies = chip.usb_hold_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("new hold starts only after fresh main-charge-off interval",
        !smb_charge_control_apply(&chip) && usb_held() &&
            chip.hold_balance.initialized);

  balance_setup(500000);
  tick(50000, 1000);
  debt = chip.hold_balance.charge_uams;
  chip.charge_control_start = 70;
  check("GNOME threshold adjustment alone preserves the account",
        !smb_charge_control_apply(&chip) &&
            chip.hold_balance.charge_uams == debt);
  chip.charge_control_end = 100;
  check("GNOME Maximize admits a verified normal charge cycle",
        !smb_charge_control_apply(&chip) && !chip.charge_control_inhibited &&
            !chip.hold_balance.initialized && afp_on());
  chip.charge_control_start = 75;
  chip.charge_control_end = 80;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 81;
  check("GNOME Preserve above target cuts main and input",
        !smb_charge_control_apply(&chip) && stopped() &&
            !chip.hold_balance.initialized);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("return to target begins fresh accounted holding",
        !smb_charge_control_apply(&chip) && usb_held() &&
            chip.hold_balance.initialized);

  int controls[] = {USBIN_CMD_IL, CHARGING_ENABLE_CMD};
  for (unsigned int n = 0; n < ARRAY_SIZE(controls); n++) {
    balance_setup(500000);
    debt = chip.hold_balance.charge_uams = 600000000;
    io.write_error = controls[n];
    request.intval = 0;
    check("failed lifecycle cutoff cannot qualify a pause",
          smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) < 0 &&
              chip.hold_balance.fault && chip.hold_balance.charge_uams == debt);
  }
  int guards[] = {POWER_SUPPLY_PROP_CURRENT_NOW, POWER_SUPPLY_PROP_VOLTAGE_NOW,
                  POWER_SUPPLY_PROP_CAPACITY};
  for (unsigned int n = 0; n < ARRAY_SIZE(guards); n++) {
    balance_setup(500000);
    io.prop_error = guards[n];
    check("sensor errors still cut input before any new feed",
          smb_charge_control_apply(&chip) == -EIO && stopped() && afp_off());
  }
  balance_setup(500000);
  jiffies += 1499;
  delay_prop = POWER_SUPPLY_PROP_CURRENT_NOW;
  io_delay = 2;
  pets = io.pets;
  check("slow gauge read crossing cadence fails before feed",
        smb_charge_control_apply(&chip) == -ENODATA && stopped() &&
            io.pets == pets);
  balance_setup(500000);
  test_clock_offset--;
  check("backwards accounting clock cannot gain credit",
        smb_charge_control_apply(&chip) == -ENODATA && stopped());
  balance_setup(500000);
  chip.hold_balance.charge_uams = 600000000;
  chip.hold_balance.fault = true;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  io.ignored_write = CHARGING_ENABLE_CMD;
  check("failed active-charge enable cannot reset account or fault",
        smb_charge_control_apply(&chip) < 0 && chip.hold_balance.fault &&
            chip.hold_balance.charge_uams == 600000000);
  balance_setup(500000);
  chip.hold_balance.charge_uams = 600000000;
  chip.hold_balance.fault = true;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  io.write_error = BARK_BITE_WDOG_PET;
  check("failed final admission cannot reset account or fault",
        smb_charge_control_apply(&chip) < 0 && chip.hold_balance.fault &&
            chip.hold_balance.charge_uams == 600000000);
  balance_setup(500000);
  request.intval = 0;
  smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request);
  jiffies += 10000;
  request.intval = 1;
  smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request);
  jiffies = chip.usb_hold_after;
  io.regs[USBIN_CMD_IL] = 0;
  check("unexpected input-on state prevents paused-account reanchoring",
        smb_charge_control_apply(&chip) == -EUCLEAN && stopped() &&
            chip.hold_balance.fault);

  struct smb_hold_balance state = {};
  check("full signed current range has bounded negative credit",
        smb_hold_balance_sample(&state, 0, 0, true, 500000) == SMB_HOLD_ALLOW &&
            smb_hold_balance_sample(&state, 1000, INT_MIN, true, 500000) ==
                SMB_HOLD_ALLOW &&
            state.charge_uams == -SMB_HOLD_BUDGET_UAMS);
  state.charge_uams = S64_MAX - 1;
  check("positive arithmetic overflow latches without wrapping",
        smb_hold_balance_sample(&state, 2000, 500000, true, 500000) ==
                SMB_HOLD_FAULT &&
            state.charge_uams == S64_MAX - 1);
  state = (struct smb_hold_balance){
      .initialized = true, .charge_uams = S64_MAX - 1, .last_ms = 1000};
  smb_hold_balance_pause(&state, 1001, true, true, 500000);
  check("pause-tail overflow cannot erase debt",
        state.fault && state.charge_uams == S64_MAX - 1);
  state = (struct smb_hold_balance){.initialized = true, .last_ms = 1000};
  smb_hold_balance_pause(&state, 2501, true, true, 500000);
  check("late lifecycle stop cannot hide a missing input-on sample",
        state.fault);
  state = (struct smb_hold_balance){
      .initialized = true, .last_ms = 1000, .charge_uams = 2000000000};
  smb_hold_balance_pause(&state, 3601000, false, true, 500000);
  check("known input-off pause preserves overshoot without guessing its "
        "discharge",
        state.paused && !state.fault && state.charge_uams == 2000000000);
  smb_hold_balance_pause(&state, 3602000, false, false, 500000);
  check("failed repeated cutoff invalidates an existing pause",
        state.fault && state.charge_uams == 2000000000);
  state = (struct smb_hold_balance){.initialized = true, .last_ms = 1000};
  smb_hold_balance_pause(&state, 1100, true, true, 500000);
  smb_hold_balance_pause(&state, 1099, false, true, 500000);
  check("backwards clock during a pause cannot silently reanchor it",
        state.fault);
  state = (struct smb_hold_balance){.initialized = true, .last_ms = 1000};
  smb_hold_balance_pause(&state, 1100, true, true, 500000);
  smb_hold_balance_pause(&state, 1200, true, true, 500000);
  check("unexpected input admission during a pause invalidates the account",
        state.fault);
  balance_setup(500000);
  chip.hold_balance.charge_uams = SMB_HOLD_BUDGET_UAMS - 100000;
  io.write_error = USBIN_CMD_IL;
  check("allowance cutoff failure latches account uncertainty",
        tick(100000, 1000) < 0 && chip.hold_balance.fault);
  io.write_error = -1;
  check("a later successful cutoff cannot hide the prior failure",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.hold_balance.fault);
  jiffies = chip.usb_hold_after;
  check("fresh hold admission still rejects the failed-cutoff account",
        smb_charge_control_apply(&chip) == -ENODATA && stopped() &&
            chip.hold_balance.fault);

  balance_setup(500000);
  chip.hold_balance.charge_uams = 250000000;
  jiffies += 100;
  smb_handle_usb_plugin(0, &chip);
  debt = chip.hold_balance.charge_uams;
  check("physical edge preserves charge and cuts input immediately",
        stopped() && afp_off() && chip.hold_balance.paused &&
            debt == 300000000);
  jiffies += 3600000;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -400000;
  smb_charge_control_apply(&chip);
  jiffies = chip.usb_hold_after;
  check("physical return does not credit time without observations",
        !smb_charge_control_apply(&chip) && stopped() &&
            chip.hold_balance.charge_uams == debt);
  check("physical return readmits only after observed repayment",
        !tick(-400000, 1000) && usb_held());
  balance_setup(500000);
  pets = io.pets;
  check("coalescing does not skip the absolute positive-current guard",
        tick(500001, 1) == -EFBIG && stopped() && io.pets == pets);
  balance_setup(500000);
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4435000;
  check("accounting cannot bypass the independent voltage cutoff",
        smb_charge_control_apply(&chip) == -EOVERFLOW && stopped() &&
            afp_off());
  balance_setup(500000);
  io.props[POWER_SUPPLY_PROP_TEMP] = 450;
  check("accounting cannot bypass the temperature cutoff",
        smb_charge_control_apply(&chip) == -ERANGE && stopped() && afp_off());
  balance_setup(500000);
  advance_to_watchdog_deadline(0);
  pets = io.pets;
  check("watchdog deadline still owns late input cutoff",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && stopped() &&
            chip.safety_fault_latch == -ETIMEDOUT && io.pets == pets);
  balance_setup(500000);
  u64 clock = chip.hold_balance.last_ms;
  jiffies = ~0UL - 500;
  test_clock_offset = clock - jiffies;
  chip.safety_start_after = chip.usb_hold_after = jiffies - 1;
  chip.safety_feed_deadline_ms = ktime_to_ms(ktime_get_boottime()) + 16000;
  check("normal monotonic accounting survives jiffies wrap",
        !tick(0, 1000) && usb_held() &&
            chip.hold_balance.last_ms == clock + 1000);
  hold_balance = false;
  printf("Normal balance total: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}

static struct device consumer_device;
static void current_setup(void)
{
 legacy_setup(SDP_CHARGER_BIT, 1);
 provider_exists = provider_bound = supply_exists = true;
 provider_busy = provider_locked = false;
 supply_error = budget_error = budget_reads = change_after = notify_at_read = 0;
 budget_value = 500000; changed_value = 2000;
 budget_supply.dev.parent = &budget_device;
 budget_device.node = &budget_node;
 consumer_device.node = &budget_node;
 chip.dev = &consumer_device;
 chip.usb_current_node = &budget_node;
 work_pending = false; work_delay = -1;
 assert(!device_refs && !supply_refs);
}
static int usb_current_baseline_main(void)
{
 int prior = baseline_main();
 check("existing safety cases pass", prior == 0);
 probe_cases();
 const int permissions[] = {0, 2000, 100000, 500000, 900000};
 const unsigned int expected[] = {0, 0, 100000, 500000, 900000};
 for (size_t i = 0; i < ARRAY_SIZE(permissions); i++) {
  current_setup(); budget_value = permissions[i]; unsigned int limit = UINT_MAX;
  check("provider budget replaces PMIC enumeration", !smb_source_get_limit(&chip, &limit) && limit == expected[i]);
  check("read releases supply before provider unlock", !supply_refs && !device_refs && !provider_locked);
 }
 current_setup(); io.regs[APSD_STATUS] = APSD_DTC_STATUS_DONE_BIT;
 unsigned int limit = 0;
 check("configured current does not wait for enumeration bit", !smb_source_get_limit(&chip, &limit) && limit == 500000);
 for (int mode = 0; mode < 8; mode++) {
  current_setup();
  switch (mode) {
   case 0: provider_exists = false; break;
   case 1: provider_busy = true; break;
   case 2: provider_bound = false; break;
   case 3: supply_exists = false; break;
   case 4: supply_error = -EIO; break;
   case 5: budget_error = -ENODEV; break;
   case 6: budget_value = -1; break;
   case 7: budget_value = 900001; break;
  }
  check("unavailable or invalid budget cuts input and charging", smb_charge_control_apply(&chip) < 0 && stopped());
  check("error paths release all references", !device_refs && !supply_refs && !provider_locked);
 }
 current_setup(); budget_supply.dev.parent = NULL;
 check("reject power supply from wrong controller", smb_charge_control_apply(&chip) == -EINVAL && stopped());
 current_setup(); budget_value = 2000;
 check("suspend allowance below hardware minimum cuts input", !smb_charge_control_apply(&chip) && stopped());
 current_setup(); budget_value = 0;
 check("zero permission cuts input despite stale enumeration", !smb_charge_control_apply(&chip) && stopped());
 current_setup(); change_after = 1;
 check("changing budget invalidates source snapshot", smb_charge_control_apply(&chip) == -EAGAIN && stopped());
 current_setup(); change_after = 2;
 check("budget lost after source snapshot is caught before release", smb_charge_control_apply(&chip) == -EAGAIN && stopped());
 current_setup();
 check("unchanged configured budget permits guarded input", !smb_charge_control_apply(&chip) && !stopped() && chip.input_programmed_ua == 500000);
 provider_bound = false;
 check("controller removal revokes input on next audit", smb_charge_control_apply(&chip) == -ENODEV && stopped());
 provider_bound = true; budget_value = 100000;
 check("provider return uses its fresh unit-load budget", !smb_source_get_limit(&chip, &limit) && limit == 100000);
 const int charging_ports[] = {OCP_CHARGER_BIT, DCP_CHARGER_BIT, CDP_CHARGER_BIT};
 for (size_t i = 0; i < ARRAY_SIZE(charging_ports); i++) {
  current_setup(); provider_exists = false; io.regs[APSD_RESULT_STATUS] = charging_ports[i];
  check("charging port budget is independent of absent gadget", !smb_source_get_limit(&chip, &limit) && limit >= 500000 && !budget_reads);
 }
 const int types[] = {POWER_SUPPLY_USB_TYPE_C, POWER_SUPPLY_USB_TYPE_PD, POWER_SUPPLY_USB_TYPE_PD_PPS};
 for (size_t i = 0; i < ARRAY_SIZE(types); i++) {
  current_setup(); provider_exists = false;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = types[i];
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
  check("explicit Type-C and fixed PD budgets remain independent", !smb_source_get_limit(&chip, &limit) && limit == 900000 && !budget_reads);
 }
 current_setup(); notify_at_read = 1;
 smb_charge_control_work(&chip.charge_control_work.work);
 check("periodic requeue preserves immediate notification during audit", work_pending && work_delay == 0);
 current_setup();
 smb_charge_control_work(&chip.charge_control_work.work);
 check("ordinary safety audit still schedules its deadline", work_pending && work_delay == SMB_SAFETY_POLL_MS);
 current_setup();
 smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, &budget_supply);
 check("provider notification queues immediate audit", work_pending && work_delay == 0);
 work_pending = false; work_delay = -1;
 budget_device.node = NULL;
 smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, &budget_supply);
 check("unrelated power supply does not wake consumer", !work_pending);
 printf("USB current consumer total: %d checks, %d failures\n", checks, failures);
 return failures ? 1 : 0;
}

/* Low SOC must not bypass the startup audit or prevent valid source recovery.
 * These are injected gauge values, not a physical depleted-battery test.
 */
static void low_soc_cases(void)
{
  int before = checks;
  const int capacities[] = {0, 1, 3};
  enable_afp = hold_balance = true;
  test_clock_offset = 0;
  for (int source = 0; source < 3; source++) {
    for (int maximize = 0; maximize < 2; maximize++) {
      for (size_t i = 0; i < ARRAY_SIZE(capacities); i++) {
        current_setup();
        chip.usb_hold_enabled = true;
        io.props[POWER_SUPPLY_PROP_CAPACITY] = capacities[i];
        io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 3550000;
        io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -400000;
        if (maximize) {
          chip.charge_control_start = 0;
          chip.charge_control_end = 100;
        }
        if (source == 1) {
          io.regs[APSD_STATUS] = APSD_DTC_STATUS_DONE_BIT;
          io.regs[APSD_RESULT_STATUS] = OCP_CHARGER_BIT;
          budget_value = 100000;
        } else if (source == 2) {
          supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_PD;
          supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
        }
        io.regs[CHARGING_ENABLE_CMD] = CHARGING_ENABLE_CMD_BIT;
        io.regs[USBIN_CMD_IL] = 0;
        chip.safety_input_held = false;
        chip.safety_start_after = jiffies + SMB_SAFETY_POLL_MS;
        check("low SOC cuts inherited charging during the startup audit",
              !smb_charge_control_apply(&chip) && stopped() && afp_off());
        jiffies = chip.safety_start_after - 1;
        check("low SOC notifications cannot shorten the startup audit",
              !smb_charge_control_apply(&chip) && stopped() && !io.pets);
        jiffies++;
        unsigned int expected = source == 2 ? 900000 : 500000;
        check("both GNOME policies admit a valid low SOC source after the audit",
              !smb_charge_control_apply(&chip) &&
              io.regs[CHARGING_ENABLE_CMD] == CHARGING_ENABLE_CMD_BIT &&
              !(io.regs[USBIN_CMD_IL] & USBIN_SUSPEND_BIT) &&
              !chip.charge_control_inhibited && afp_on() &&
              chip.input_programmed_ua == expected &&
              io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
              io.regs[FLOAT_VOLTAGE_CFG] == 80);
        if (source == 0) budget_value = -1;
        if (source == 1) io.regs[APSD_STATUS] = 0;
        if (source == 2) supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 0;
        check("low SOC cannot bypass a missing or invalid source budget",
              smb_charge_control_apply(&chip) < 0 && stopped() && afp_off());
        if (source == 0) budget_value = 500000;
        if (source == 1) io.regs[APSD_STATUS] = APSD_DTC_STATUS_DONE_BIT;
        if (source == 2) supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
        check("low SOC recovers from a transient source error without a policy toggle",
              !smb_charge_control_apply(&chip) && !stopped() && afp_on() &&
              chip.input_programmed_ua == expected && !chip.safety_fault_latch);
        io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = chip.safety_voltage_max;
        check("low SOC never overrides the independent overvoltage cutoff",
              smb_charge_control_apply(&chip) == -EOVERFLOW && stopped() && afp_off());
        io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 3550000;
        check("low SOC cannot clear a latched safety fault merely by reading lower voltage",
              smb_charge_control_apply(&chip) == -EOVERFLOW && stopped());
      }
    }
  }
  printf("Low SOC startup and source recovery: %d checks, %d failures\n",
         checks - before, failures);
}

static void boottime_deadline_cases(void)
{
  int before = checks;
  enable_afp = true;
  hold_balance = false;
  test_clock_offset = 0;
  source_setup();
  running();
  int pets = io.pets;
  unsigned long ticks = jiffies;
  test_clock_offset += SMB_SAFETY_WATCHDOG_DEADLINE_MS - 1;
  check("armed watchdog remains valid just before the boottime deadline",
        !smb_safety_watchdog_check(&chip) && jiffies == ticks);
  test_clock_offset++;
  check("armed watchdog expires when only time asleep advances",
        smb_safety_watchdog_check(&chip) == -ETIMEDOUT &&
        timeout_latched() && jiffies == ticks);
  check("elapsed sleep cannot be erased by a fresh watchdog feed",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && stopped() &&
        afp_off() && io.pets == pets);

  test_clock_offset = 0;
  source_setup();
  running();
  struct device dev = {.data = &chip};
  check("intentional suspend disarms the watchdog after verified cutoff",
        !smb_suspend(&dev) && stopped() && afp_off());
  ticks = jiffies;
  test_clock_offset += 3600000;
  smb_resume(&dev);
  check("a disarmed watchdog permits fresh admission after long sleep",
        !smb_charge_control_apply(&chip) && !stopped() && afp_on() &&
        !chip.safety_fault_latch && jiffies == ticks);

  test_clock_offset = 0;
  source_setup();
  running();
  pets = io.pets;
  io.write_error = USBIN_CMD_IL;
  check("failed suspend cutoff retains hardware watchdog protection",
        smb_suspend(&dev) < 0 && !chip.safety_stopped && afp_on());
  io.write_error = -1;
  test_clock_offset += SMB_SAFETY_WATCHDOG_DEADLINE_MS;
  check("time asleep still expires a watchdog retained after cutoff failure",
        smb_charge_control_apply(&chip) == -ETIMEDOUT && timeout_latched() &&
        stopped() && afp_off() && io.pets == pets);

  test_clock_offset = 0;
  enable_afp = false;
  source_setup();
  running();
  test_clock_offset += 3600000;
  check("watchdog opt-out retains existing elapsed-time behavior",
        !smb_charge_control_apply(&chip) && !chip.safety_fault_latch);
  test_clock_offset = 0;
  printf("Suspend-aware watchdog: %d checks, %d failures\n",
         checks - before, failures);
}

static void detached_temperature_cases(void)
{
  int before = checks;
  const unsigned int thermal[] = {SMB5_DIE_TEMP_STATUS, SMB5_CONNECTOR_TEMP_STATUS};

  enable_afp = true;
  hold_balance = true;
  for (size_t i = 0; i < ARRAY_SIZE(thermal); ++i) {
    for (int source = 0; source < 2; ++source) {
      source_setup();
      chip.source_control = source;
      io.regs[INT_RT_STS] = 0;
      io.regs[thermal[i]] = 3;
      check("unpowered thermal flags do not create a charging fault",
            !smb_charge_control_apply(&chip) && stopped() &&
            !chip.safety_error && !chip.safety_afp_armed);
      io.read_error = thermal[i];
      check("unpowered thermal status is not read",
            !smb_charge_control_apply(&chip) && stopped() && !chip.safety_error);
      io.read_error = -1;
      io.regs[INT_RT_STS] = USBIN_PLUGIN_RT_STS_BIT;
      check("reconnection requires the powered thermal audit",
            smb_charge_control_apply(&chip) == -EHWPOISON && stopped());
    }
    for (unsigned int bit = 1; bit <= 3; ++bit) {
      source_setup();
      io.regs[thermal[i]] = BIT(bit);
      check("powered upper, reset and shutdown indications all stop charging",
            smb_charge_control_apply(&chip) == -EHWPOISON && stopped());
    }
  }
  source_setup();
  io.regs[INT_RT_STS] = 0;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = chip.safety_voltage_max;
  check("detached state still checks battery overvoltage",
        smb_charge_control_apply(&chip) == -EOVERFLOW && stopped());

  source_setup();
  supplier.change_prop = POWER_SUPPLY_PROP_CURRENT_MAX;
  supplier.change_count = 3;
  supplier.change_value = 0;
  check("late source changes stop input without an optional USB provider",
        smb_charge_control_apply(&chip) < 0 && stopped());
  printf("Source-aware thermal admission: %d checks, %d failures\n",
         checks - before, failures);
}

/* Keep the accounted 900 mA path in the same mode as the 500 mA path. */

static const struct smb_match_data active_fcc_match = {.fcc_step_ua = 50000};

static void active_fcc_setup(void)
{
  enable_afp = true;
  hold_balance = true;
  source_setup();
  chip.match_data = &active_fcc_match;
  chip.usb_hold_enabled = true;
  chip.active_fcc_ua = 1000000;
  chip.legacy_fcc_ua = chip.fcc_audit_limit_ua = 500000;
  chip.safety_current_max = 1000000;
  chip.input_programmed_ua = 900000;
  io.regs[USBIN_CURRENT_LIMIT_CFG] = 18;
}

static void active_fcc_cases(void)
{
  int before = checks;

  active_fcc_setup();
  check("higher FCC starts behind verified main and input cutoffs",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.charge_control_inhibited);
  check("adequate fixed5V source prepares1A FCC without raising input",
        io.regs[FAST_CHARGE_CURRENT_CFG] == 20 &&
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 900000);
  check("FCC transition never feeds or arms the watchdog for input release",
        io.pets == 0 && !chip.safety_afp_armed);
  if (failures) {
    printf("Enhanced preparation failed; dependent cases skipped\n");
    return;
  }
  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 750000;
  if (smb_charge_control_apply(&chip) || stopped() ||
      io.regs[FAST_CHARGE_CURRENT_CFG] != 20)
    abort();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  jiffies += SMB_HOLD_SAMPLE_MS;
  check("entering hold restores500mA FCC before reopening input",
        !smb_charge_control_apply(&chip) && stopped() &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
        chip.safety_fcc_sel == 10);
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip))
    abort();
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip))
    abort();
  jiffies += SMB_HOLD_SAMPLE_MS;
  check("old active average is never charged to the holding ledger",
        !smb_charge_control_apply(&chip) && stopped() &&
        !chip.hold_balance.fault &&
        chip.hold_balance.charge_uams == 0);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  if (smb_charge_control_apply(&chip))
    abort();
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip) || !usb_held())
    abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 600000;
  jiffies += SMB_HOLD_SAMPLE_MS;
  check("settled holding retains its independent500mA current cutoff",
        smb_charge_control_apply(&chip) == -EFBIG && stopped());
  active_fcc_setup();
  io.props[POWER_SUPPLY_PROP_TEMP] = 150;
  check("outside the normal temperature region retains legacy charging",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
        chip.safety_fcc_sel == 10);
  active_fcc_setup();
  io.props[POWER_SUPPLY_PROP_TEMP] = 170;
  check("enhanced current waits for two-degree normal-region entry margin",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10);
  active_fcc_setup();
  hold_balance = false;
  chip.safety_afp_enabled = false;
  check("without AFP higher-current mode stays at legacy500mA",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10);
  active_fcc_setup();
  if (smb_charge_control_apply(&chip) || !stopped())
    abort();
  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 750000;
  if (smb_charge_control_apply(&chip) || stopped())
    abort();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  io.props[POWER_SUPPLY_PROP_TEMP] = 150;
  check("thermal rate change preserves an ongoing75-80percent charge cycle",
        !smb_charge_control_apply(&chip) && stopped() &&
        !chip.charge_control_inhibited &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10);
  jiffies += 2000;
  check("FCC averaging wait keeps the ongoing cycle and both cutoffs",
        !smb_charge_control_apply(&chip) && stopped() &&
        !chip.charge_control_inhibited);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  jiffies += SMB_SAFETY_POLL_MS - 2000;
  check("fresh lower-rate audit resumes the same mid-band cycle",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.regs[CHARGING_ENABLE_CMD] == 1 &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
        !chip.charge_control_inhibited);
  active_fcc_setup();
  if (smb_charge_control_apply(&chip) || !stopped())
    abort();
  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -100000;
  check("battery discharge during cutoff does not prevent active readmission",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.regs[CHARGING_ENABLE_CMD] == 1 &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 20);
  hold_open();
  chip.active_fcc_ua = chip.safety_current_max = 1000000;
  chip.legacy_fcc_ua = chip.fcc_audit_limit_ua = 500000;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 600000;
  jiffies += SMB_HOLD_SAMPLE_MS;
  bool allow = true;
  check("held accounting rejects current above500mA despite the active1A ceiling",
        smb_usb_hold_check(&chip, 900000, 80, &allow) == -ENODATA &&
        !allow && chip.hold_balance.fault);
  hold_open();
  chip.active_fcc_ua = chip.safety_current_max = 1000000;
  chip.legacy_fcc_ua = chip.fcc_audit_limit_ua = 500000;
  chip.hold_balance.charge_uams = 123;
  jiffies = chip.hold_balance.last_ms + 1000;
  check("held cutoff tail remains bounded at500mA and preserves existing debt",
        !smb_hold_pause_input(&chip) && stopped() &&
        chip.hold_balance.paused && !chip.hold_balance.fault &&
        chip.hold_balance.charge_uams == 500000000 + 123);
  hold_open();
  chip.active_fcc_ua = chip.safety_current_max = 1000000;
  chip.legacy_fcc_ua = 500000;
  chip.fcc_audit_limit_ua = 1000000;
  chip.hold_balance.charge_uams = 456;
  jiffies = chip.hold_balance.last_ms + 1000;
  check("an unobserved active-current tail cannot be booked as500mA holding",
        !smb_hold_pause_input(&chip) && stopped() &&
        chip.hold_balance.fault && chip.hold_balance.charge_uams == 456);
  active_fcc_setup();
  io.props[POWER_SUPPLY_PROP_TEMP] = 150;
  check("active-rate eligibility and threshold policy share one capacity sample",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.prop_reads[POWER_SUPPLY_PROP_CAPACITY] == 1);
  hold_open();
  chip.active_fcc_ua = chip.safety_current_max = 1000000;
  chip.legacy_fcc_ua = chip.fcc_audit_limit_ua = 500000;
  io.prop_reads[POWER_SUPPLY_PROP_CAPACITY] = 0;
  chip.match_data = &active_fcc_match;
  check("holding admission shares the same single capacity sample",
        !smb_charge_control_apply(&chip) && usb_held() &&
        io.prop_reads[POWER_SUPPLY_PROP_CAPACITY] == 1);
  hold_open();
  chip.match_data = &active_fcc_match;
  chip.active_fcc_ua = chip.safety_current_max = 1000000;
  chip.legacy_fcc_ua = chip.fcc_audit_limit_ua = 500000;
  chip.hold_balance.charge_uams = 123;
  jiffies = chip.hold_balance.last_ms + 1000;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 74;
  check("a rate-change cutoff preserves debt and accounts for the held tail",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.hold_balance.paused && !chip.hold_balance.fault &&
        chip.hold_balance.charge_uams == 500000000 + 123);
  jiffies += SMB_SAFETY_POLL_MS;
  check("only a fully admitted active cycle clears the old holding account",
        !smb_charge_control_apply(&chip) && !stopped() &&
        !chip.hold_balance.initialized && !chip.hold_balance.charge_uams);
  for (int failure = 0; failure < 3; failure++) {
    active_fcc_setup();
    if (failure == 0) io.write_error = FAST_CHARGE_CURRENT_CFG;
    if (failure == 1) io.ignored_write = FAST_CHARGE_CURRENT_CFG;
    if (failure == 2) io.read_error_after_write = FAST_CHARGE_CURRENT_CFG;
    check("FCC programming failure retains both cutoffs and never feeds input",
          smb_charge_control_apply(&chip) < 0 && stopped() && !io.pets);
    io.read_error = io.write_error = io.ignored_write = -1;
    io.read_error_after_write = -1;
    check("ambiguous FCC is repaired to verified500mA with both paths off",
          !smb_charge_control_apply(&chip) && stopped() &&
          io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
          chip.safety_fcc_sel == 10 && !io.pets);
  }
  active_fcc_setup();
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  if (smb_charge_control_apply(&chip) || stopped()) abort();
  chip.safety_user_suspend = true;
  if (smb_charge_control_apply(&chip) || !stopped()) abort();
  chip.safety_user_suspend = false;
  io.props[POWER_SUPPLY_PROP_TEMP] = 170;
  check("intentional cutoff resets enhanced-temperature entry hysteresis",
        !smb_charge_control_apply(&chip) && stopped() &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10);
  const int controls[] = {USBIN_CMD_IL, CHARGING_ENABLE_CMD};
  for (size_t i = 0; i < ARRAY_SIZE(controls); i++) {
    for (int failure = 0; failure < 3; failure++) {
      active_fcc_setup();
      if (smb_charge_control_apply(&chip)) abort();
      jiffies += SMB_SAFETY_POLL_MS;
      io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
      if (smb_charge_control_apply(&chip) || stopped()) abort();
      io.props[POWER_SUPPLY_PROP_TEMP] = 150;
      if (failure == 0) io.read_error = controls[i];
      if (failure == 1) io.write_error = controls[i];
      if (failure == 2) io.ignored_write = controls[i];
      int pets = io.pets;
      check("failed independent cutoff cannot reprogram FCC or remove AFP",
            smb_charge_control_apply(&chip) < 0 &&
            io.regs[FAST_CHARGE_CURRENT_CFG] == 20 &&
            chip.safety_fcc_sel == 20 && io.pets == pets &&
            chip.safety_afp_armed);
    }
  }
  const int temperatures[] = {50, 150, 159, 160, 179, 180, 429, 430, 449, 450};
  for (size_t i = 0; i < ARRAY_SIZE(temperatures); i++) {
    active_fcc_setup();
    io.props[POWER_SUPPLY_PROP_TEMP] = temperatures[i];
    int rc = smb_charge_control_apply(&chip);
    bool hard_cutoff = temperatures[i] <= 50 || temperatures[i] >= 450;
    bool enhanced = temperatures[i] >= 180 && temperatures[i] < 430;
    check("normal-region boundaries retain entry margins and independent hard cutoffs",
          hard_cutoff ? rc == -ERANGE && stopped() :
          !rc && (enhanced ? stopped() && io.regs[FAST_CHARGE_CURRENT_CFG] == 20 :
                  !stopped() && io.regs[FAST_CHARGE_CURRENT_CFG] == 10));
  }
  const unsigned int source_limits[] = {100000, 500000, 900000};
  for (size_t i = 0; i < ARRAY_SIZE(source_limits); i++) {
    active_fcc_setup();
    chip.input_requested_ua = source_limits[i];
    check("higher FCC is unavailable on lower source budgets",
          !smb_charge_control_apply(&chip) &&
          chip.input_programmed_ua == source_limits[i] &&
          io.regs[FAST_CHARGE_CURRENT_CFG] == (source_limits[i] == 900000 ? 20 : 10));
  }
  for (int fault = 0; fault < 3; fault++) {
    active_fcc_setup();
    if (smb_charge_control_apply(&chip)) abort();
    jiffies += SMB_SAFETY_POLL_MS;
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    if (fault == 0) io.write_error = BARK_BITE_WDOG_PET;
    if (fault == 1) io.write_error = WD_CFG;
    if (fault == 2) {
      memset(supplier.counts, 0, sizeof(supplier.counts));
      supplier.change_prop = POWER_SUPPLY_PROP_CURRENT_MAX;
      supplier.change_count = 3;
      supplier.change_value = 0;
    }
    check("pending higher FCC cannot bypass watchdog or final source admission",
          smb_charge_control_apply(&chip) < 0 && stopped());
  }
  active_fcc_setup();
  if (smb_charge_control_apply(&chip)) abort();
  struct device dev = {.data = &chip};
  check("suspend cancels a pending active-cycle resumption and keeps both paths off",
        !smb_force_suspend(&dev) && stopped() && chip.charge_control_inhibited &&
        !chip.fcc_resume_active && !chip.active_fcc_temperature_ready);
  if (smb_resume(&dev)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("resume cannot resurrect a canceled mid-band charging cycle",
        !smb_charge_control_apply(&chip) && stopped() && chip.charge_control_inhibited &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10);
  active_fcc_setup();
  if (smb_charge_control_apply(&chip)) abort();
  jiffies = chip.fcc_ready_after - 1000;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  delay_prop = POWER_SUPPLY_PROP_CAPACITY;
  io_delay = 2000;
  check("late audit I/O cannot freshen a current sample taken before gauge drain",
        !smb_charge_control_apply(&chip) && stopped() && !io.pets);
  io_delay = 0;
  check("a new audit after gauge drain can admit the pending active rate",
        !smb_charge_control_apply(&chip) && !stopped() &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 20);
  printf("Guarded active FCC: %d checks, %d failures\n",
         checks - before, failures);
}


static void higher_source_cases(void)
{
  unsigned int limit;
  source_setup(); chip.higher_input_ua = 1800000; chip.higher_fcc_ua = 2000000;
  chip.input_requested_ua = 1800000;
  check("explicit PD higher budget can reach1.8A", !smb_source_get_limit(&chip, &limit) && limit == 1800000);
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
  check("1.5A source retains its supported intermediate budget", !smb_source_get_limit(&chip, &limit) && limit == 1500000);
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1800000;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  check("explicit TypeC higher budget can reach1.8A", !smb_source_get_limit(&chip, &limit) && limit == 1800000);
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 0;
  io.regs[APSD_RESULT_STATUS] = DCP_CHARGER_BIT;
  check("DCP fallback remains capped900mA", !smb_source_get_limit(&chip, &limit) && limit == 900000);
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
  chip.input_requested_ua = 1500000;
  check("smaller user request caps a3A source at1.5A", !smb_source_get_limit(&chip, &limit) && limit == 1500000);
  chip.safety_stopped = true;
  union power_supply_propval request = {.intval = 1800000};
  check("runtime1.8A request accepted only for opted-in board",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
        chip.input_requested_ua == 1800000 && stopped());
  chip.higher_input_ua = 0;
  check("runtime1.8A request rejected for ordinary board",
        smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) == -EINVAL);
  chip.higher_input_ua = 0; chip.input_requested_ua = 1800000;
  check("opt-out cannot gain higher source admission", !smb_source_get_limit(&chip, &limit) && limit == 900000);
}

int main(void)
{
  setvbuf(stdout, NULL, _IONBF, 0);
  int prior = usb_current_baseline_main();
  if (prior) return prior;
  int before = checks;
  enable_afp = true;
  hold_balance = true;
  source_setup();
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  check("900 mA Type-C admission uses HC mode at the same ceiling",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.input_max_ua == 900000 && chip.input_requested_ua == 900000 &&
        chip.input_programmed_ua == 900000 &&
        io.regs[USBIN_CURRENT_LIMIT_CFG] == 18 &&
        (io.regs[USBIN_ICL_OPTIONS] & 7) == USBIN_MODE_CHG_BIT &&
        !(io.regs[CMD_ICL_OVERRIDE] & ICL_OVERRIDE_BIT) &&
        (io.regs[USBIN_LOAD_CFG] & ICL_OVERRIDE_AFTER_APSD_BIT));
  check("mode change preserves battery voltage, current, thresholds and AFP",
        io.regs[FLOAT_VOLTAGE_CFG] == 80 &&
        io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
        chip.charge_control_start == 75 && chip.charge_control_end == 80 &&
        chip.safety_afp_armed);

  hold_balance = false;
  source_setup();
  check("opt-out retains the previous discrete 900 mA mode",
        !smb_charge_control_apply(&chip) && chip.input_programmed_ua == 900000 &&
        (io.regs[USBIN_ICL_OPTIONS] & 7) ==
          (CFG_USB3P0_SEL_BIT | USB51_MODE_BIT) &&
        (io.regs[CMD_ICL_OVERRIDE] & ICL_OVERRIDE_BIT) &&
        !(io.regs[USBIN_LOAD_CFG] & ICL_OVERRIDE_AFTER_APSD_BIT));

  const unsigned int currents[] = {100000, 150000, 500000};
  const unsigned int modes[] = {0, CFG_USB3P0_SEL_BIT, USBIN_MODE_CHG_BIT};
  hold_balance = true;
  for (size_t i = 0; i < ARRAY_SIZE(currents); ++i) {
    source_setup();
    check("lower current modes and limits remain unchanged",
          !smb5_set_current_limit_locked(&chip, currents[i]) &&
          chip.input_programmed_ua == currents[i] &&
          (io.regs[USBIN_ICL_OPTIONS] & 7) == modes[i]);
  }

  const int addresses[] = {USBIN_CURRENT_LIMIT_CFG, USBIN_ICL_OPTIONS,
                          CMD_ICL_OVERRIDE, USBIN_LOAD_CFG};
  for (int failure = 0; failure < 3; ++failure) {
    for (size_t i = 0; i < ARRAY_SIZE(addresses); ++i) {
      hold_balance = false;
      source_setup();
      chip.input_requested_ua = 500000;
      running();
      hold_balance = true;
      if (failure == 0) io.read_error = addresses[i];
      if (failure == 1) io.write_error = addresses[i];
      if (failure == 2) io.ignored_write = addresses[i];
      check("900 mA mode I/O failure cuts input and latches fault",
            smb5_set_current_limit_locked(&chip, 900000) < 0 &&
            stopped() && chip.safety_fault_latch == -ECOMM &&
            chip.input_programmed_ua == 500000);
      check("failed mode change never changes battery limits",
            io.regs[FLOAT_VOLTAGE_CFG] == 80 &&
            io.regs[FAST_CHARGE_CURRENT_CFG] == 10);
    }
  }

  const int permissions[] = {0, 2000, 100000, 500000};
  for (size_t i = 0; i < ARRAY_SIZE(permissions); ++i) {
    current_setup();
    budget_value = permissions[i];
    union power_supply_propval request = {.intval = 900000};
    check("900 mA request still respects the configured USB allowance",
          !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
          (permissions[i] < 100000 ? stopped() :
           chip.input_programmed_ua == (unsigned int)permissions[i]));
  }

  source_setup();
  io.props[POWER_SUPPLY_PROP_TEMP] = chip.safety_temp_max;
  check("new mode cannot bypass temperature cutoff",
        smb_charge_control_apply(&chip) < 0 && stopped());
  printf("900 mA mode comparison: %d additional checks, %d failures\n",
         checks - before, failures);
  low_soc_cases();
  boottime_deadline_cases();
  detached_temperature_cases();
  active_fcc_cases();
  active_fcc_sleep_cases();
  int config_before = checks;
  active_fcc_config_cases();
  higher_config_cases();
  boot_input_config_cases();
  higher_source_cases();
  higher_rate_cases();
  printf("Guarded active FCC configuration: %d checks, %d failures\n",
         checks - config_before, failures);
  return failures ? 1 : 0;
}
