/* Fatal fixture diagnostics include the real driver's last admission state. */
static void taper_fixture_abort(const char *where, int line)
{
  fprintf(stderr, "taper fixture abort %s:%d error=%d fault=%d capacity=%d current=%d fcc=%u input=%u inhibited=%d terminated=%d\n",
          where, line, chip.safety_error, chip.safety_fault_latch,
          io.props[POWER_SUPPLY_PROP_CAPACITY], io.props[POWER_SUPPLY_PROP_CURRENT_NOW],
          chip.safety_fcc_sel, chip.input_programmed_ua, chip.charge_control_inhibited,
          chip.taper_terminated);
  exit(2);
}
#define abort() taper_fixture_abort(__func__, __LINE__)
/* Actual serialized driver behavior; no model of the proposed algorithm. */
static void taper_initial_cases(void)
{
  higher_setup();
  chip.higher_input_ua = chip.input_requested_ua = 3000000;
  chip.taper_voltage_uv = 4250000;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4000000;
  check("unknown source starts at exact conservative pair",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000 &&
        chip.input_requested_ua == 3000000);
}

static void taper_lower_running(int voltage)
{
  higher_setup();
  chip.higher_input_ua = chip.input_requested_ua = 3000000;
  chip.taper_voltage_uv = 4250000;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = voltage;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  if (smb_charge_control_apply(&chip) || stopped() ||
      chip.safety_fcc_sel != 20 || chip.input_programmed_ua != 1500000) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 991000;
  io.regs[BATTERY_CHARGER_STATUS_1] = 3;
}

/* Compare both targets on an active cycle. The gauge still showed
 * positive current at the first observed PMIC termination at 73%.
 */
static void taper_target_cases(void)
{
  static const struct {
    int percent, voltage_uv, current_ua, temp_dc, status;
    bool terminated;
    const char *name;
  } samples[] = {
    { 73, 4331000, 969000, 310, 0x03, false, "both targets allow charging at 73 percent" },
    { 73, 4331000, 969000, 310, 0x45, true,  "changing only PMIC status stops both at 73 percent" },
    { 73, 4358000, 580000, 312, 0x45, true,  "both respect the observed hardware stop at 73 percent" },
    { 80, 4331000, 969000, 310, 0x03, false, "only the 80 percent target stops charging at 80 percent" },
  };

  for (int end = 80; end <= 100; end += 20) {
    for (size_t i = 0; i < ARRAY_SIZE(samples); i++) {
      bool stop = samples[i].terminated || samples[i].percent >= end;
      bool enabled;
      int rc;

      taper_lower_running(4331000);
      chip.charge_control_start = end == 80 ? 75 : 0;
      chip.charge_control_end = end;
      io.props[POWER_SUPPLY_PROP_CAPACITY] = samples[i].percent;
      io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = samples[i].voltage_uv;
      io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = samples[i].current_ua;
      io.props[POWER_SUPPLY_PROP_TEMP] = samples[i].temp_dc;
      io.regs[BATTERY_CHARGER_STATUS_1] = samples[i].status;
      jiffies += SMB_SAFETY_POLL_MS;
      rc = smb_charge_control_apply(&chip);
      enabled = io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT;
      check(samples[i].name, !rc && enabled == !stop &&
            chip.taper_terminated == samples[i].terminated &&
            chip.charge_control_inhibited == stop &&
            (stop || (chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000)));
    }
  }
}

static void taper_priming_cases(void)
{
  taper_lower_running(4150000);
  jiffies += 5000;
  check("one steady lower sample cannot earn bulk",
        !smb_charge_control_apply(&chip) && chip.safety_fcc_sel == 20);
  for (int n = 0; n < 5; n++)
    if (smb_charge_control_apply(&chip)) abort();
  check("rapid duplicates cannot earn bulk", chip.safety_fcc_sel == 20);
  jiffies += 5000;
  check("two distinct loaded samples at entry boundary earn bulk transaction",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.safety_fcc_sel == 40 && chip.input_programmed_ua == 3000000);
  jiffies += 5000;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("earned bulk releases only after the existing drain",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.safety_fcc_sel == 40 && chip.input_requested_ua == 3000000);

  taper_lower_running(4150001);
  for (int n = 0; n < 3; n++) {
    jiffies += 5000;
    if (smb_charge_control_apply(&chip)) abort();
  }
  check("one uV above entry stays conservative", chip.safety_fcc_sel == 20);

  taper_lower_running(4000000);
  jiffies += 5000; if (smb_charge_control_apply(&chip)) abort();
  jiffies += 15001;
  check("an expired priming gap starts a new interval",
        !smb_charge_control_apply(&chip) && chip.safety_fcc_sel == 20);
  jiffies += 5000;
  check("a new complete interval after expiry can earn bulk",
        !smb_charge_control_apply(&chip) && chip.safety_fcc_sel == 40);
}

static void taper_bulk_running(void)
{
  taper_lower_running(4000000);
  for (int n = 0; n < 3; n++) {
    jiffies += 5000;
    if (n == 2) io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    if (smb_charge_control_apply(&chip)) abort();
  }
  if (chip.safety_fcc_sel != 40 || stopped()) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1500000;
}
static void taper_latch_cases(void)
{
  taper_target_cases();
  taper_bulk_running();
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4249999;
  check("one uV below taper retains earned bulk",
        !smb_charge_control_apply(&chip) && chip.safety_fcc_sel == 40);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 76;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4250000;
  check("taper boundary selects exact lower pair behind cutoffs",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000 &&
        !chip.charge_control_inhibited && chip.input_requested_ua == 3000000);
  jiffies += 5000;io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("taper preserves an owned76percent cycle through drain",
        !smb_charge_control_apply(&chip) && !stopped() && chip.safety_fcc_sel == 20);
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4000000;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 991000;
  for (int n = 0; n < 4; n++) {
    jiffies += 5000;if (smb_charge_control_apply(&chip)) abort();
  }
  check("relaxed voltage cannot promote a tapered session",
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000);
  union power_supply_propval stop={.intval=0},start={.intval=1};
  if (smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&stop)) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  if (smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&start)) abort();
  jiffies += 5000;if (smb_charge_control_apply(&chip)) abort();
  check("manual stop does not clear tapered session",chip.safety_fcc_sel == 20);

  taper_bulk_running();
  if (smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&stop)) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("an interrupted untapered session must re-prime",
        !smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&start) &&
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000);

  taper_bulk_running();
  io.regs[INT_RT_STS] = 0;smb_handle_usb_plugin(0,&chip);
  io.regs[INT_RT_STS] = USBIN_PLUGIN_RT_STS_BIT;smb_handle_usb_plugin(0,&chip);
  jiffies += 5000;io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  check("verified removal discards old bulk eligibility",
        !smb_charge_control_apply(&chip) && chip.safety_fcc_sel == 20 &&
        chip.input_requested_ua == 3000000);
}

/* At the first 0x45 reading the external gauge still reported +714 mA.
 * Replay that sample with the preceding taper status as a control.
 * 0x44 is synthetic and isolates the effect of status bit 6. */
static void taper_positive_current_stop_cases(void)
{
  static const int status[] = { 0x04, 0x44, 0x45 };

  for (size_t i = 0; i < ARRAY_SIZE(status); i++) {
    bool terminate = status[i] == 0x45;

    taper_lower_running(4300000);
    chip.charge_control_start = 0;
    chip.charge_control_end = 100;
    io.props[POWER_SUPPLY_PROP_CAPACITY] = 84;
    io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4359000;
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 714000;
    io.props[POWER_SUPPLY_PROP_TEMP] = 322;
    skin_value = 33823;
    io.regs[BATTERY_CHARGER_STATUS_1] = status[i];
    jiffies += SMB_SAFETY_POLL_MS;
    check("only termination inhibits the active 84 percent cycle at +714 mA",
          !smb_charge_control_apply(&chip) && !chip.safety_fault_latch &&
          chip.taper_terminated == terminate && chip.charge_control_inhibited == terminate &&
          (!terminate || !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT)));

    /* Allow any pending rate change to settle before comparing enable. */
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4242000;
    io.props[POWER_SUPPLY_PROP_TEMP] = 321;
    io.regs[BATTERY_CHARGER_STATUS_1] = 0x47;
    jiffies += SMB_SAFETY_POLL_MS;
    check("only the terminated cycle stays inhibited when current reaches zero",
          !smb_charge_control_apply(&chip) && !uncut_rate_changes &&
          chip.taper_terminated == terminate && chip.charge_control_inhibited == terminate &&
          !!(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT) == !terminate);
  }
}

static void taper_maximum_charge_cases(void)
{
  /* External gauge samples from a 0/100 session on the lower PD pair.
   * The PMIC state is injected independently of the reported percentage. */
  static const struct {
    int percent, voltage_uv, current_ua, temp_dc;
  } running[] = {
    { 79, 4300000, 991000, 291 },
    { 80, 4301000, 991000, 290 },
    { 84, 4346000, 974000, 289 },
  };
  taper_positive_current_stop_cases();
  taper_lower_running(running[0].voltage_uv);
  chip.charge_control_start = 0;
  chip.charge_control_end = 100;
  for (size_t n = 0; n < ARRAY_SIZE(running); n++) {
    jiffies += SMB_SAFETY_POLL_MS;
    io.props[POWER_SUPPLY_PROP_CAPACITY] = running[n].percent;
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = running[n].current_ua;
    io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = running[n].voltage_uv;
    io.props[POWER_SUPPLY_PROP_TEMP] = running[n].temp_dc;
    io.regs[BATTERY_CHARGER_STATUS_1] = 0x03;
    check("maximum charge passes 80 percent without dropping the taper cap",
          !smb_charge_control_apply(&chip) && !stopped() && chip.taper_latched &&
          !chip.taper_terminated && chip.safety_fcc_sel == 20 &&
          chip.input_programmed_ua == 1500000);
  }

  jiffies += SMB_SAFETY_POLL_MS;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4279000;
  /* Keep the upper status bit seen in the hardware trace. */
  io.regs[BATTERY_CHARGER_STATUS_1] = 0x45;
  check("maximum charge respects full status byte 0x45 at 84 percent",
        !smb_charge_control_apply(&chip) && chip.taper_terminated &&
        chip.charge_control_inhibited &&
        !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  io.regs[BATTERY_CHARGER_STATUS_1] = 0x47;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4243000;
  io.props[POWER_SUPPLY_PROP_TEMP] = 277;
  for (int i = 0; i < 15; i++) {
    jiffies += SMB_HOLD_SAMPLE_MS;
    if (smb_charge_control_apply(&chip)) abort();
    check("relaxation below taper voltage preserves the 84 percent stop",
          chip.taper_terminated && chip.charge_control_end == 100 &&
          !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  }
}

static void taper_gauge_jump_cases(void)
{
  /* Skip the end threshold, then correct downward into the hysteresis
   * band. The first low reading still needs a fresh guarded admission. */
  static const int held[] = {100, 86, 80, 79, 76};

  taper_lower_running(4210000);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  jiffies += SMB_SAFETY_POLL_MS;
  check("charging below the target before a gauge jump",
        !smb_charge_control_apply(&chip) &&
        (io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  for (size_t i = 0; i < ARRAY_SIZE(held); i++) {
    if (i) {
      io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
      io.regs[BATTERY_CHARGER_STATUS_1] = 0x47;
    }
    io.props[POWER_SUPPLY_PROP_CAPACITY] = held[i];
    jiffies += chip.hold_balance_monitoring ? SMB_HOLD_SAMPLE_MS : SMB_SAFETY_POLL_MS;
    check("jump over 80 and correction within the band keep main charging off",
          !smb_charge_control_apply(&chip) && chip.charge_control_inhibited &&
          !chip.taper_terminated &&
          !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  }
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  jiffies += SMB_HOLD_SAMPLE_MS;
  check("75 requests a new guarded charge cycle after a gauge jump",
        !smb_charge_control_apply(&chip) && stopped() && chip.fcc_transition);
  jiffies += SMB_SAFETY_POLL_MS;
  check("same source resumes at 75 after current settles",
        !smb_charge_control_apply(&chip) && !chip.charge_control_inhibited &&
        (io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT) &&
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000);
}

static void taper_termination_cases(void)
{
  taper_gauge_jump_cases();
  taper_maximum_charge_cases();

  taper_bulk_running();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4000000;
  io.regs[BATTERY_CHARGER_STATUS_1] = 5;
  check("unexpected early hardware termination contains main charging",
        !smb_charge_control_apply(&chip) &&
        !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT) &&
        chip.charge_control_inhibited);
  io.regs[BATTERY_CHARGER_STATUS_1] = 7;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  /* The existing held-current account needs its actual one-second cadence. */
  for (int n = 0; n < 15; n++) {
    jiffies += SMB_HOLD_SAMPLE_MS;
    if (smb_charge_control_apply(&chip)) abort();
    check("a terminated session never periodically restarts",
          !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  }
  chip.charge_control_start = 95;chip.charge_control_end = 100;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 70;
  check("SOC and settings cannot clear termination hold",
        !smb_charge_control_apply(&chip) &&
        !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  union power_supply_propval stop={.intval=0},start={.intval=1};
  if (smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&stop)) abort();
  if (smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&start)) abort();
  jiffies += 5000;
  check("manual start cannot clear termination hold",
        !smb_charge_control_apply(&chip) &&
        !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
  io.regs[INT_RT_STS] = 0;smb_handle_usb_plugin(0,&chip);
  io.regs[INT_RT_STS] = USBIN_PLUGIN_RT_STS_BIT;smb_handle_usb_plugin(0,&chip);
  jiffies += 5000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += 5000;
  check("verified removal allows a new conservative session",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000);
  taper_bulk_running();
  io.regs[BATTERY_CHARGER_STATUS_1] = 5;
  if (smb_charge_control_apply(&chip)) abort();
  io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = chip.safety_voltage_max;
  check("termination hold does not mask overvoltage protection",
        smb_charge_control_apply(&chip) == -EOVERFLOW && stopped());
}

static void taper_cross_after_skin(void)
{
  if (skin_reads == 2)
    io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4250000;
}
static int taper_tail_kind, taper_late_reads;
static void taper_tail_io(int prop, int read_count)
{
  if (prop != POWER_SUPPLY_PROP_VOLTAGE_NOW || read_count != 4) return;
  taper_late_reads++;
  if (taper_tail_kind == 0) delay_prop = prop;
  if (taper_tail_kind == 1) delay_write_addr = CHARGING_ENABLE_CMD;
  if (taper_tail_kind == 2) delay_read_addr = CHARGING_ENABLE_CMD;
  if (taper_tail_kind == 3) delay_write_addr = USBIN_CMD_IL;
  if (taper_tail_kind == 4) delay_read_addr = USBIN_CMD_IL;
}
static void taper_final_cases(void)
{
  taper_bulk_running();
  skin_reads = 0;skin_hook = taper_cross_after_skin;
  check("voltage crossing during final skin I/O cannot release bulk",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.taper_latched && chip.safety_fcc_sel == 20 &&
        chip.input_programmed_ua == 1500000);
  skin_hook = NULL;
  for (int kind = 0; kind < 5; kind++) {
    for (int delay = 999; delay <= 1000; delay++) {
      taper_bulk_running();
      /* A retained logical cycle is about to release physically held input. */
      chip.safety_input_held = chip.fcc_resume_active = true;
      io.regs[USBIN_CMD_IL] |= USBIN_SUSPEND_BIT;
      io.regs[CHARGING_ENABLE_CMD] &= ~CHARGING_ENABLE_CMD_BIT;
      io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
      io.prop_reads[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 0;
      taper_tail_kind = kind;taper_late_reads = 0;io_delay = delay;
      gauge_hook = taper_tail_io;
      int rc = smb_charge_control_apply(&chip);
      gauge_hook = NULL;
      check(delay == 999 ? "999ms late acquisition/tail still admits" :
                          "1000ms getter/write/readback tail retains cutoffs",
            taper_late_reads == 1 && (delay == 999 ? !rc && !stopped() :
              stopped() && !chip.taper_bulk_ready));
      delay_prop = delay_read_addr = delay_write_addr = -1;io_delay = 0;
    }
  }
}

static void taper_interruption_cases(void)
{
  taper_lower_running(4000000);
  jiffies += 5000;
  delay_prop = POWER_SUPPLY_PROP_CURRENT_NOW;io_delay = 1000;
  check("a stale current snapshot cannot prime bulk",
        smb_charge_control_apply(&chip) < 0 && stopped() && !chip.taper_prime_count);
  delay_prop = -1;io_delay = 0;
  taper_lower_running(4000000);jiffies += 5000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += 4001;delay_prop = POWER_SUPPLY_PROP_VOLTAGE_NOW;io_delay = 999;
  check("getter latency cannot turn a short sample interval into five seconds",
        !smb_charge_control_apply(&chip) && !chip.taper_bulk_ready);
  delay_prop = -1;io_delay = 0;
  for (int current_ua = 799999; current_ua <= 1000001; current_ua += 200002) {
    taper_lower_running(4000000);
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = current_ua;jiffies += 5000;
    int rc = smb_charge_control_apply(&chip);
    check("current outside the loaded entry interval cannot prime",
          !chip.taper_prime_count && (current_ua <= 1000000 ? !rc : rc < 0 && stopped()));
  }
  taper_lower_running(4000000);io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 800000;
  jiffies += 5000;if (smb_charge_control_apply(&chip)) abort();
  jiffies += 15000;io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 1000000;
  check("inclusive current and15second interval boundaries admit bulk",
        !smb_charge_control_apply(&chip) && chip.taper_bulk_ready);

  taper_lower_running(4000000);
  jiffies += 5000;if (smb_charge_control_apply(&chip)) abort();
  chip.sleep_prepared = true;
  check("PM prepare discards incomplete priming",
        !smb_charge_control_apply_locked(&chip) && !chip.taper_prime_count);
  chip.sleep_prepared = false;
  taper_bulk_running();chip.sleep_prepared = true;
  check("PM prepare discards earned bulk eligibility",
        !smb_charge_control_apply_locked(&chip) && !chip.taper_bulk_ready);
  chip.sleep_prepared = false;

  taper_bulk_running();io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4250000;
  if (smb_charge_control_apply(&chip)) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  chip.sleep_prepared = true;
  if (smb_charge_control_apply_locked(&chip)) abort();
  chip.sleep_prepared = false;
  smb_external_power_changed(&psy);
  check("sleep and supplier notifications preserve tapered session",chip.taper_latched);
  io.read_error = INT_RT_STS;smb_handle_usb_plugin(0,&chip);
  check("failed physical presence read cannot clear taper",chip.taper_latched);
  io.read_error = -1;

  /* Same software path used before root unlock; no root service dependency. */
  taper_lower_running(3600000);io.props[POWER_SUPPLY_PROP_CAPACITY] = 3;
  chip.input_requested_ua = 1800000;
  for (int n = 0; n < 3; n++) {
    jiffies += 5000;
    if (n == 2) io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    if (smb_charge_control_apply(&chip)) abort();
  }
  check("low-SOC priming reaches unchanged1.8A boot power requirement",
        !stopped() && chip.input_programmed_ua >= 1800000 &&
        chip.safety_fcc_sel == 40 && chip.input_requested_ua == 1800000);
}

static void taper_acquisition_window_cases(void)
{
  const struct { int first_delay, second_delay, start_gap;bool bulk; } cases[] = {
    {999,0,5000,false}, {999,0,5998,false}, {999,0,5999,true},
    {0,999,4001,false}, {0,999,5000,true}, {0,0,15000,true},
    {0,999,15000,false}, {999,0,15999,false}, {0,999,14001,true},
  };
  for (unsigned int n = 0; n < ARRAY_SIZE(cases); n++) {
    taper_lower_running(4000000);jiffies += 5000;
    unsigned long first_start = jiffies;
    delay_prop = POWER_SUPPLY_PROP_PRESENT;io_delay = cases[n].first_delay;
    if (smb_charge_control_apply(&chip)) abort();
    jiffies = first_start + cases[n].start_gap;
    delay_prop = POWER_SUPPLY_PROP_PRESENT;io_delay = cases[n].second_delay;
    check("loaded acquisition windows obey both5second and15second boundaries",
          !smb_charge_control_apply(&chip) && chip.taper_bulk_ready == cases[n].bulk);
    delay_prop = -1;io_delay = 0;
  }
}

static int taper_fail_kind;
static void taper_tail_fail(int prop, int read_count)
{
  if (prop != POWER_SUPPLY_PROP_VOLTAGE_NOW || read_count != 4) return;
  switch (taper_fail_kind) {
  case 0: io.prop_error = prop;break;
  case 1: io.write_error = CHARGING_ENABLE_CMD;break;
  case 2: io.read_error = CHARGING_ENABLE_CMD;break;
  case 3: io.write_error = USBIN_CMD_IL;break;
  case 4: io.read_error = USBIN_CMD_IL;break;
  }
}
/* Retain the independent reviewer's supplemental actual-C coverage. */
static void taper_review_cases(void)
{
  for (int kind = 0; kind < 5; kind++) {
    taper_bulk_running();chip.safety_input_held = chip.fcc_resume_active = true;
    io.regs[USBIN_CMD_IL] |= USBIN_SUSPEND_BIT;
    io.regs[CHARGING_ENABLE_CMD] &= ~CHARGING_ENABLE_CMD_BIT;
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    io.prop_reads[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 0;
    taper_fail_kind = kind;gauge_hook = taper_tail_fail;
    int rc = smb_charge_control_apply(&chip);gauge_hook = NULL;
    check("late voltage/getter/enable/input failure keeps both cutoffs",
          rc < 0 && stopped() && !chip.taper_bulk_ready);
    io.prop_error = io.write_error = io.read_error = -1;
  }
  taper_bulk_running();io.props[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 4250000;
  if (smb_charge_control_apply(&chip)) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;jiffies += 5000;
  if (smb_charge_control_apply(&chip)) abort();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("software80percent stop remains distinct from hardware termination",
        !smb_charge_control_apply(&chip) && stopped() && chip.taper_latched && !chip.taper_terminated);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;io.regs[BATTERY_CHARGER_STATUS_1] = 7;
  for (int n = 0; n < 4; n++) {
    jiffies += 5000;if (smb_charge_control_apply(&chip)) abort();
  }
  check("same-source75percent resume retains exact tapered pair and original request",
        !stopped() && chip.safety_fcc_sel == 20 && chip.input_programmed_ua == 1500000 &&
        chip.input_requested_ua == 3000000);
  taper_lower_running(4000000);jiffies += 5000;
  if (smb_charge_control_apply(&chip)) abort();
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;jiffies += 5000;
  check("source change discards incomplete prime",
        !smb_charge_control_apply(&chip) && !chip.taper_bulk_ready && !chip.taper_prime_count);
  taper_bulk_running();io.regs[BATTERY_CHARGER_STATUS_1] = 5;
  if (smb_charge_control_apply(&chip)) abort();
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;io.regs[BATTERY_CHARGER_STATUS_1] = 7;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;jiffies += 1000;
  check("source change preserves unexpected termination hold",
        !smb_charge_control_apply(&chip) && chip.taper_terminated &&
        !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));
}

#undef abort
