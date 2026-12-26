/* Actual serialized charger C with injected sensor/register ownership. */
static void higher_setup(void)
{
  active_fcc_setup();
  chip.higher_input_ua = 1800000; chip.higher_fcc_ua = 2000000;
  chip.safety_current_max = 2000000;
  chip.charging_skin_chan = &skin_value;
  /* The fixture declares900mA already programmed; model its verified mode. */
  io.regs[USBIN_ICL_OPTIONS]=USBIN_MODE_CHG_BIT;
  io.regs[CMD_ICL_OVERRIDE]=0;
  io.regs[USBIN_LOAD_CFG]=ICL_OVERRIDE_AFTER_APSD_BIT;
  skin_value = 25000; skin_error = skin_reads = 0; skin_delay = 0; skin_hook = NULL;
  watch_rate_changes = true; uncut_rate_changes = 0;
}
static void higher_running(void)
{
  higher_setup(); chip.input_requested_ua = 1800000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip) || stopped() || chip.safety_fcc_sel != 40) abort();
}
static void higher_lifecycle_cases(void)
{
  higher_running();
  check("manual lifecycle cutoff clears higher admission",
        !smb_hold_pause_input(&chip) && !chip.higher_temperature_ready);
  higher_running(); io.props[POWER_SUPPLY_PROP_CAPACITY] = 76;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  check("changed contract ends old cycle inside threshold band",
        !smb_charge_control_apply(&chip) && stopped() && chip.charge_control_inhibited &&
        !chip.higher_temperature_ready && chip.safety_fcc_sel == 10);
}
static void change_source_after_final_skin(void)
{ if (skin_reads == 2) supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000; }
static void change_cell_after_first_skin(void)
{ if (skin_reads == 1) io.props[POWER_SUPPLY_PROP_TEMP] = 500; }
static void higher_final_cases(void)
{
  higher_running(); skin_reads = 0; skin_hook = change_source_after_final_skin;
  check("source changed during final skin read prevents release",
        smb_charge_control_apply(&chip) < 0 && stopped());
  higher_running(); skin_reads = 0; skin_hook = change_cell_after_first_skin;
  check("cell hard limit changed before final enable prevents release",
        smb_charge_control_apply(&chip) < 0 && stopped());
}

static void higher_thermal_cases(void)
{
  const int skin[] = {-1, 0, 35999, 36000, 38000, 60001};
  for (size_t i=0; i<ARRAY_SIZE(skin); i++) {
    higher_setup(); chip.input_requested_ua = 1800000; skin_value = skin[i];
    check("fresh skin entry uses exact0..36C bounds",
          !smb_charge_control_apply(&chip) && stopped() &&
          chip.safety_fcc_sel == (skin[i]>=0 && skin[i]<36000 ? 40U : 20U));
  }
  const int cells[] = {159, 160, 179, 180, 429, 430, 449};
  for (size_t i=0; i<ARRAY_SIZE(cells); i++) {
    higher_setup(); chip.input_requested_ua = 1800000;
    io.props[POWER_SUPPLY_PROP_TEMP] = cells[i];
    check("fresh cell entry uses18..43C bounds",
          !smb_charge_control_apply(&chip) &&
          chip.safety_fcc_sel == (cells[i]>=180 && cells[i]<430 ? 40U : 10U));
  }
  const int retained_skin[] = {35999, 36000, 37999, 38000};
  for (size_t i=0; i<ARRAY_SIZE(retained_skin); i++) {
    higher_running(); skin_value = retained_skin[i];
    check("admitted skin uses independent38C retention boundary",
          !smb_charge_control_apply(&chip) &&
          chip.safety_fcc_sel == (retained_skin[i]<38000 ? 40U : 20U));
  }
  const int retained_cell[] = {159, 160, 179, 430, 449};
  for (size_t i=0; i<ARRAY_SIZE(retained_cell); i++) {
    higher_running(); io.props[POWER_SUPPLY_PROP_TEMP] = retained_cell[i];
    check("admitted cell uses16..45C retention boundary",
          !smb_charge_control_apply(&chip) &&
          chip.safety_fcc_sel == (retained_cell[i]>=160 ? 40U : 10U));
  }
  for (int fault=0; fault<3; fault++) {
    higher_setup(); chip.input_requested_ua=1800000;
    if (fault==0) skin_error=-EIO;
    if (fault==1) chip.charging_skin_chan=NULL;
    if (fault==2) skin_delay=SMB_SAFETY_POLL_MS;
    check("missing failed or stale skin selects independently qualified lower rate",
          !smb_charge_control_apply(&chip) && chip.safety_fcc_sel==20 &&
          chip.input_programmed_ua==900000 && !chip.higher_temperature_ready && stopped());
  }
}
static void higher_transition_cases(void)
{
  higher_running(); io.props[POWER_SUPPLY_PROP_CAPACITY]=76; skin_value=38000;
  check("thermal derating preserves active cycle at76percent",
        !smb_charge_control_apply(&chip) && stopped() && chip.fcc_resume_active &&
        !chip.charge_control_inhibited && chip.safety_fcc_sel==20 && chip.input_programmed_ua==900000);
  jiffies+=SMB_SAFETY_POLL_MS; io.props[POWER_SUPPLY_PROP_CURRENT_NOW]=750000;
  check("lower rate resumes at76percent after fresh drain",
        !smb_charge_control_apply(&chip) && !stopped() && !chip.charge_control_inhibited);
  skin_value=37000;
  check("cooled skin must pass entry threshold again",
        !smb_charge_control_apply(&chip) && chip.safety_fcc_sel==20);
  skin_value=35999;
  check("skin below36C can prepare higher rate again",
        !smb_charge_control_apply(&chip) && stopped() && chip.safety_fcc_sel==40);
  higher_running(); io.props[POWER_SUPPLY_PROP_CAPACITY]=76;
  union power_supply_propval request={.intval=900000};
  check("lower user request preserves cycle and verifies lower input",
        !smb_set_property(&psy,POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,&request) &&
        stopped() && !chip.charge_control_inhibited && chip.fcc_resume_active &&
        chip.safety_fcc_sel==20 && chip.input_programmed_ua==900000 && !chip.higher_temperature_ready);
  higher_running(); io.props[POWER_SUPPLY_PROP_CAPACITY]=80;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW]=1500000;
  check("holding restores legacyFCC and900mA input behind cutoffs",
        !smb_charge_control_apply(&chip) && stopped() && chip.charge_control_inhibited &&
        chip.safety_fcc_sel==10 && chip.input_programmed_ua==900000 && !chip.higher_temperature_ready);
  jiffies+=SMB_SAFETY_POLL_MS;
  check("old2A average cannot become held debt or permission",
        !smb_charge_control_apply(&chip) && stopped() && !chip.hold_balance.initialized &&
        !chip.hold_balance.charge_uams && !chip.hold_balance.fault && chip.fcc_transition);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW]=0;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies+=SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip)) abort();
  check("settled hold preserves independent500mA accounting ceiling",
        smb_hold_current_limit(&chip)==500000 && !uncut_rate_changes &&
        chip.hold_balance.charge_uams==0);
  higher_running(); chip.sleep_prepared=true;
  check("sleep preparation removes higher admission before sleep",
        !smb_charge_control_apply_locked(&chip) && stopped() && !chip.higher_temperature_ready &&
        chip.safety_fcc_sel==20 && chip.input_programmed_ua==900000);
  higher_running(); union power_supply_propval stop={.intval=0};
  check("numericSTATUS0 verifies containment and clears higher admission",
        !smb_set_property(&psy,POWER_SUPPLY_PROP_STATUS,&stop) && stopped() &&
        chip.safety_user_suspend && !chip.higher_temperature_ready);
}
static void higher_failure_cases(void)
{
  const int regs[]={FAST_CHARGE_CURRENT_CFG,USBIN_CURRENT_LIMIT_CFG,
    USBIN_ICL_OPTIONS,CMD_ICL_OVERRIDE,USBIN_LOAD_CFG};
  for (int fault=0; fault<3; fault++) for (size_t i=0;i<ARRAY_SIZE(regs);i++) {
    higher_setup(); chip.input_requested_ua=1800000;
    /* Opposite mode bits ensure even an ignored mode write is observable. */
    io.regs[USBIN_ICL_OPTIONS]=0; io.regs[CMD_ICL_OVERRIDE]=1; io.regs[USBIN_LOAD_CFG]=0;
    if(fault==0) io.write_error=regs[i];
    if(fault==1) io.read_error_after_write=regs[i];
    if(fault==2) io.ignored_write=regs[i];
    check("uncertainFCC orICL/mode leaves both cutoffs and invalid pair",
          smb_charge_control_apply(&chip)<0 && stopped() && chip.fcc_config_invalid &&
          chip.safety_fcc_sel==10 && !uncut_rate_changes);
  }
  const int cutoffs[]={USBIN_CMD_IL,CHARGING_ENABLE_CMD};
  for(int fault=0;fault<3;fault++) for(size_t i=0;i<ARRAY_SIZE(cutoffs);i++) {
    higher_setup(); chip.input_requested_ua=1800000;
    if(fault==0) io.write_error=cutoffs[i];
    if(fault==1) io.read_error=cutoffs[i];
    if(fault==2) { io.ignored_write=cutoffs[i];
      if(cutoffs[i]==USBIN_CMD_IL) io.regs[USBIN_CMD_IL]=0;
      else io.regs[CHARGING_ENABLE_CMD]=1;
    }
    check("failed cutoff cannot program higher selectors",
          smb_charge_control_apply(&chip)<0 && chip.safety_fcc_sel==10 &&
          chip.input_programmed_ua==900000 && !uncut_rate_changes);
  }
  higher_running(); skin_delay=SMB_SAFETY_WATCHDOG_DEADLINE_MS+1;
  check("slow sensor cannot extend watchdog into another admission",
        !smb_charge_control_apply(&chip) && stopped() && chip.safety_fault_latch &&
        !chip.higher_temperature_ready);
}

static void higher_review_regressions(void)
{
  probe_setup(); probe_properties.active=true;
  probe_properties.higher_input_present=probe_properties.higher_fcc_present=true;
  probe_properties.safety=false;
  check("incomplete opt-in without safety flag cuts inherited charging",
        actual_probe_config(&probe_chip,&probe_match)<0 && probe_cut_off());
  higher_setup();chip.input_requested_ua=1800000;skin_value=35000;
  if(smb_charge_control_apply(&chip))abort();
  jiffies+=SMB_SAFETY_POLL_MS;skin_value=37000;
  check("first physical higher admission still requires skin below36C",
        !smb_charge_control_apply(&chip) && stopped() && chip.safety_fcc_sel==20 &&
        chip.input_programmed_ua==900000 && !chip.higher_temperature_ready);
  test_clock_offset=0;higher_running();sleep_enable();
  io.props[POWER_SUPPLY_PROP_CAPACITY]=76;
  for(int cycle=0;cycle<3;cycle++) {
    if(smb_sleep_prepare(&sleep_device))abort();
    fire_sleep_alarm(chip.sleep_alarm.deadline-ktime_to_ms(ktime_get_boottime()));
    smb_sleep_complete(&sleep_device);
    check("repeated monitor wake actually restores qualified lower charging",
          chip.safety_fcc_sel==20 && chip.input_programmed_ua==900000 &&
          !stopped() && !chip.charge_control_inhibited && !chip.fcc_transition &&
          !chip.higher_temperature_ready && !chip.safety_fault_latch);
    jiffies+=100;
  }
  jiffies+=SMB_SAFETY_POLL_MS;
  check("real awake interval may prepare higher rate with fresh evidence",
        !smb_charge_control_apply(&chip) && stopped() && chip.safety_fcc_sel==40);
  jiffies+=SMB_SAFETY_POLL_MS;
  check("awake settled higher rate is admitted again",
        !smb_charge_control_apply(&chip) && !stopped() && chip.higher_temperature_ready);
  test_clock_offset=0;
  higher_setup();chip.input_requested_ua=1800000;
  io.props[POWER_SUPPLY_PROP_TEMP]=180;
  if(smb_charge_control_apply(&chip))abort();
  jiffies+=SMB_SAFETY_POLL_MS;io.props[POWER_SUPPLY_PROP_TEMP]=160;
  check("first physical higher admission still needs cell entry envelope",
        !smb_charge_control_apply(&chip) && stopped() && chip.safety_fcc_sel!=40 &&
        !chip.higher_temperature_ready);
  for(int pair=0;pair<3;pair++) {
    probe_setup();probe_properties.safety=false;
    probe_properties.higher_input_present=pair!=1;
    probe_properties.higher_fcc_present=pair!=0;
    check("single or paired higher property without prerequisites cuts off",
          actual_probe_config(&probe_chip,&probe_match)<0 && probe_cut_off());
    for(int fault=0;fault<3;fault++) {
      probe_setup();probe_properties.safety=false;
      probe_properties.higher_input_present=pair!=1;
      probe_properties.higher_fcc_present=pair!=0;
      if(fault==0)probe_io.write_error=USBIN_CMD_IL;
      if(fault==1)probe_io.read_error=CHARGING_ENABLE_CMD;
      if(fault==2)probe_io.ignored_write=CHARGING_ENABLE_CMD;
      check("incomplete opt-in cutoff error cannot pass validation",
            actual_probe_config(&probe_chip,&probe_match)==-EIO &&
            probe_io.input_writes && probe_io.charge_writes);
    }
  }
}

static void higher_final_mode_cases(void)
{
  const int regs[]={USBIN_CURRENT_LIMIT_CFG,USBIN_ICL_OPTIONS,CMD_ICL_OVERRIDE,USBIN_LOAD_CFG};
  const int changes[]={1,USBIN_MODE_CHG_BIT,ICL_OVERRIDE_BIT,ICL_OVERRIDE_AFTER_APSD_BIT};
  for(int fault=0;fault<2;fault++)for(size_t i=0;i<ARRAY_SIZE(regs);i++) {
    higher_setup();chip.input_requested_ua=1800000;
    if(smb_charge_control_apply(&chip))abort();
    jiffies+=SMB_SAFETY_POLL_MS;
    if(fault==0)io.regs[regs[i]]^=changes[i];
    if(fault==1)io.read_error=regs[i];
    check("final input mode drift or read failure cannot use cached admission",
          smb_charge_control_apply(&chip)<0 && stopped() && !chip.higher_temperature_ready);
    io.read_error=-1;
    check("uncertain input mode must reprogram both selectors behind cutoffs",
          !smb_charge_control_apply(&chip) && stopped() && !chip.higher_icl_invalid &&
          chip.fcc_transition);
    jiffies+=SMB_SAFETY_POLL_MS;
    check("repaired input mode can admit only after fresh drain",
          !smb_charge_control_apply(&chip) && !stopped() && chip.higher_temperature_ready);
  }
}
static void higher_boot_request_cases(void)
{
  higher_setup();
  chip.sleep_enabled = true;
  probe_properties.boot_present = true;
  probe_properties.boot_input = 1800000;
  probe_properties.boot_error = 0;
  unsigned int writes = io.input_writes + io.charge_writes;
  check("boot intent parser never programs charging registers",
        !smb_apply_boot_input_request(&chip) &&
        chip.input_requested_ua == 1800000 &&
        writes == io.input_writes + io.charge_writes);
  check("startup higher intent still prepares behind cutoffs",
        !smb_charge_control_apply(&chip) && stopped());
  unsigned long drain_after = chip.fcc_ready_after;
  union power_supply_propval request = {.intval = 1800000};
  check("same stage2 request cannot skip or restart fresh drain",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
        stopped() && chip.fcc_ready_after == drain_after);
  jiffies += SMB_SAFETY_POLL_MS;
  check("startup intent releases only after the existing audit",
        !smb_charge_control_apply(&chip) && !stopped());
  check("same stage2 request preserves admitted higher charging",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
        !stopped() && chip.input_programmed_ua == 1800000 && chip.safety_fcc_sel == 40);
  for (int fault = 0; fault < 3; fault++) {
    higher_setup(); chip.sleep_enabled = true;
    if (smb_apply_boot_input_request(&chip)) abort();
    if (fault == 0) supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 500000;
    if (fault == 1) skin_value = 38000;
    if (fault == 2) supplier.error = POWER_SUPPLY_PROP_ONLINE;
    int rc = smb_charge_control_apply(&chip);
    check("boot intent retains weak warm and missing-source protections",
          stopped() && (rc < 0 ||
          (chip.input_programmed_ua <= 900000 && chip.safety_fcc_sel <= 20)));
  }
  probe_properties.boot_present = false;
}

/* A 1.5 A contract must reach the intermediate rate owner, including its
 * physical-admission hysteresis, rather than only changing budget rounding.
 */
static void intermediate_running(void)
{
  higher_setup(); chip.input_requested_ua = 1800000;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip)) abort();
}
static void adaptive_source_cases(void)
{
  const int types[] = {POWER_SUPPLY_USB_TYPE_C, POWER_SUPPLY_USB_TYPE_PD};
  const struct { int available, input, fcc; } budgets[] = {
    {1499999, 900000, 20}, {1500000, 1500000, 20},
    {1799999, 1500000, 20}, {1800000, 1800000, 40}, {3000000, 1800000, 40},
  };
  for (size_t t = 0; t < ARRAY_SIZE(types); t++)
    for (size_t i = 0; i < ARRAY_SIZE(budgets); i++) {
      higher_setup(); chip.input_requested_ua = 1800000;
      supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = types[t];
      supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = budgets[i].available;
      check("explicit 5V source prepares the greatest supported current below its budget",
            !smb_charge_control_apply(&chip) && stopped() &&
            chip.input_programmed_ua == budgets[i].input &&
            chip.safety_fcc_sel == (unsigned int)budgets[i].fcc &&
            !chip.higher_temperature_ready && !uncut_rate_changes);
      jiffies += SMB_SAFETY_POLL_MS;
      check("explicit source rate releases only after a complete fresh audit",
            !smb_charge_control_apply(&chip) && !stopped() &&
            chip.input_programmed_ua == budgets[i].input &&
            chip.higher_temperature_ready == (budgets[i].input > 900000));
    }
  higher_running(); io.props[POWER_SUPPLY_PROP_CAPACITY] = 76;
  union power_supply_propval request = {.intval = 1500000};
  check("intermediate user request preserves charge cycle inside threshold band",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
        stopped() && !chip.charge_control_inhibited && chip.fcc_resume_active &&
        chip.input_programmed_ua == 1500000 && chip.safety_fcc_sel == 20);
  jiffies += SMB_SAFETY_POLL_MS; io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 750000;
  check("intermediate request becomes physically admitted after old-current drain",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.input_programmed_ua == 1500000 && chip.higher_temperature_ready);
  request.intval = 1499999;
  check("request below intermediate step cannot be rounded upward",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
        stopped() && chip.input_programmed_ua == 900000 && !chip.higher_temperature_ready);
  higher_setup(); chip.higher_input_ua = chip.higher_fcc_ua = 0;
  chip.input_requested_ua = 1800000;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
  unsigned int limit;
  check("unopted board retains its900mA source ceiling",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
  higher_setup(); chip.input_requested_ua = 1800000;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 0;
  io.regs[APSD_RESULT_STATUS] = DCP_CHARGER_BIT;
  check("legacy default-current source retains its900mA ceiling",
        !smb_source_get_limit(&chip, &limit) && limit == 900000);
}
static void adaptive_lifecycle_cases(void)
{
  intermediate_running(); skin_value = 37999;
  check("physically admitted intermediate input owns skin retention hysteresis",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.input_programmed_ua == 1500000 && chip.higher_temperature_ready);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 76; skin_value = 38000;
  check("intermediate thermal derating preserves charge cycle behind cutoffs",
        !smb_charge_control_apply(&chip) && stopped() && !chip.charge_control_inhibited &&
        chip.input_programmed_ua == 900000 && !chip.higher_temperature_ready);
  jiffies += SMB_SAFETY_POLL_MS; skin_value = 37000;
  check("derated intermediate rate must meet entry temperature again",
        !smb_charge_control_apply(&chip) && !stopped() && chip.input_programmed_ua == 900000);
  intermediate_running(); chip.sleep_prepared = true;
  check("sleep preparation derates intermediate input before sleep",
        !smb_charge_control_apply_locked(&chip) && stopped() &&
        chip.input_programmed_ua == 900000 && !chip.higher_temperature_ready);
  intermediate_running(); io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 750000;
  check("intermediate input cannot bypass upper threshold holding",
        !smb_charge_control_apply(&chip) && stopped() && chip.charge_control_inhibited &&
        chip.safety_fcc_sel == 10 && chip.input_programmed_ua == 900000);
  intermediate_running(); io.props[POWER_SUPPLY_PROP_CAPACITY] = 76;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1800000;
  check("physical source replacement ends intermediate cycle inside threshold band",
        !smb_charge_control_apply(&chip) && stopped() && chip.charge_control_inhibited &&
        !chip.higher_temperature_ready && chip.safety_fcc_sel == 10);
  for (int fault = 0; fault < 3; fault++) {
    higher_setup(); chip.input_requested_ua = 1800000;
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
    if (fault == 0) skin_error = -EIO;
    if (fault == 1) chip.charging_skin_chan = NULL;
    if (fault == 2) skin_delay = SMB_SAFETY_POLL_MS;
    check("intermediate input requires a fresh readable skin sensor",
          !smb_charge_control_apply(&chip) && stopped() &&
          chip.input_programmed_ua == 900000 && !chip.higher_temperature_ready);
  }
  higher_setup(); chip.input_requested_ua = 1800000;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS; skin_value = 37000;
  check("preparing intermediate input cannot grant retained temperature limits",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.input_programmed_ua == 900000 && !chip.higher_temperature_ready);
  higher_setup(); chip.input_requested_ua = 1500000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip)) abort();
  skin_value = 37000;
  union power_supply_propval request = {.intval = 1800000};
  check("intermediate admission cannot lend retained warmth to a higher step",
        !smb_set_property(&psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &request) &&
        stopped() && chip.input_programmed_ua == 900000 && !chip.higher_temperature_ready);
}
static void adaptive_failure_cases(void)
{
  const int regs[] = {FAST_CHARGE_CURRENT_CFG, USBIN_CURRENT_LIMIT_CFG,
    USBIN_ICL_OPTIONS, CMD_ICL_OVERRIDE, USBIN_LOAD_CFG};
  for (int fault = 0; fault < 3; fault++) for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
    higher_setup(); chip.input_requested_ua = 1800000;
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
    io.regs[USBIN_ICL_OPTIONS] = 0; io.regs[CMD_ICL_OVERRIDE] = 1;
    io.regs[USBIN_LOAD_CFG] = 0;
    if (fault == 0) io.write_error = regs[i];
    if (fault == 1) io.read_error_after_write = regs[i];
    if (fault == 2) io.ignored_write = regs[i];
    check("intermediate selector or mode uncertainty leaves both cutoffs held",
          smb_charge_control_apply(&chip) < 0 && stopped() && chip.fcc_config_invalid &&
          !chip.higher_temperature_ready && !uncut_rate_changes);
  }
  const int cutoffs[] = {USBIN_CMD_IL, CHARGING_ENABLE_CMD};
  for (size_t i = 0; i < ARRAY_SIZE(cutoffs); i++) {
    higher_setup(); chip.input_requested_ua = 1800000;
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 1500000;
    io.write_error = cutoffs[i];
    check("failed cutoff cannot program intermediate input",
          smb_charge_control_apply(&chip) < 0 && chip.input_programmed_ua == 900000 &&
          chip.safety_fcc_sel == 10 && !uncut_rate_changes);
  }
}

static void pd_input_profile_cases(void)
{
  probe_setup(); probe_properties.active = true;
  probe_properties.higher_input_present = probe_properties.higher_fcc_present = true;
  probe_properties.higher_input = 3000000;
  check("explicit3A capability parses without increasing battery FCC or boot intent",
        !actual_probe_config(&probe_chip, &probe_match) && probe_cut_off() &&
        probe_chip.higher_input_ua == 3000000 && probe_chip.higher_fcc_ua == 2000000 &&
        probe_chip.input_requested_ua == 900000);
  higher_setup(); chip.higher_input_ua = 3000000; chip.sleep_enabled = true;
  probe_properties.boot_present = true; probe_properties.boot_input = 1800000;
  check("3A capability still accepts only existing1.8A early intent",
        !smb_apply_boot_input_request(&chip) && chip.input_requested_ua == 1800000);
  probe_properties.boot_input = 3000000;
  check("3A runtime capability cannot raise early-boot intent",
        smb_apply_boot_input_request(&chip) == -EINVAL && chip.input_requested_ua == 1800000);
  probe_properties.boot_present = false;
  const struct { int advertised, requested, input, fcc; } budgets[] = {
    {1500000, 3000000, 1500000, 20}, {1800000, 3000000, 1800000, 40},
    {1999999, 3000000, 1800000, 40}, {2000000, 3000000, 2000000, 40},
    {2999999, 3000000, 2000000, 40}, {3000000, 3000000, 3000000, 40},
    {3000000, 1800000, 1800000, 40}, {3000000, 2000000, 2000000, 40},
    {3000000, 2500000, 2000000, 40},
  };
  for (size_t i = 0; i < ARRAY_SIZE(budgets); i++) {
    higher_setup(); chip.higher_input_ua = 3000000;
    chip.input_requested_ua = budgets[i].requested;
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = budgets[i].advertised;
    check("3A profile prepares a budgeted input with independent2A battery ceiling",
          !smb_charge_control_apply(&chip) && stopped() &&
          chip.input_programmed_ua == (unsigned int)budgets[i].input &&
          chip.safety_fcc_sel == (unsigned int)budgets[i].fcc && !uncut_rate_changes);
    jiffies += SMB_SAFETY_POLL_MS;
    check("3A profile admits selected input only after drain and final audit",
          !smb_charge_control_apply(&chip) && !stopped() && chip.higher_temperature_ready &&
          chip.input_programmed_ua == (unsigned int)budgets[i].input &&
          chip.safety_fcc_sel == (unsigned int)budgets[i].fcc);
  }
  higher_setup(); chip.higher_input_ua = chip.input_requested_ua = 3000000;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  check("explicit TypeC3A advertisement can prepare the same guarded profile",
        !smb_charge_control_apply(&chip) && stopped() && chip.input_programmed_ua == 3000000);
  higher_setup(); chip.higher_input_ua = chip.input_requested_ua = 3000000;
  skin_value = 36000;
  check("3A capability still requires the existing cool entry boundary",
        !smb_charge_control_apply(&chip) && stopped() && chip.input_programmed_ua == 900000);
  higher_setup(); chip.higher_input_ua = chip.input_requested_ua = 3000000;
  supplier.values[POWER_SUPPLY_PROP_VOLTAGE_MIN] = 9000000;
  supplier.values[POWER_SUPPLY_PROP_VOLTAGE_MAX] = 9000000;
  supplier.values[POWER_SUPPLY_PROP_VOLTAGE_NOW] = 9000000;
  check("3A profile still rejects a9V contract behind cutoffs",
        smb_charge_control_apply(&chip) < 0 && stopped() && chip.input_programmed_ua == 900000);
  higher_setup(); chip.higher_input_ua = chip.input_requested_ua = 3000000;
  if (smb_charge_control_apply(&chip)) abort();
  jiffies += SMB_SAFETY_POLL_MS;
  if (smb_charge_control_apply(&chip)) abort();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("3A profile restores lower holding without increasing battery limit",
        !smb_charge_control_apply(&chip) && stopped() && chip.charge_control_inhibited &&
        chip.input_programmed_ua == 900000 && chip.safety_fcc_sel == 10);
  higher_setup(); chip.higher_input_ua = chip.input_requested_ua = 3000000;
  io.ignored_write = USBIN_CURRENT_LIMIT_CFG;
  check("ignored3A selector write cannot admit input",
        smb_charge_control_apply(&chip) < 0 && stopped() && !chip.higher_temperature_ready);
}

/* A single non-PD adapter has returned both results across reattachments.
 * Neither the DCP label nor the higher requested ceiling identifies it.
 */
static void legacy_reclassification_cases(void)
{
  const struct { int result, limit; } port[] = {
    {OCP_CHARGER_BIT, 500000}, {DCP_CHARGER_BIT, 900000},
  };

  for (unsigned int i = 0; i < ARRAY_SIZE(port); i++) {
    unsigned int next = (i + 1) % ARRAY_SIZE(port);

    higher_setup();
    chip.higher_input_ua = chip.input_requested_ua = 3000000;
    supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
    supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 0;
    io.regs[APSD_RESULT_STATUS] = port[i].result;
    check("default current prepares the detected legacy limit behind cutoffs",
          !smb_charge_control_apply(&chip) && stopped() &&
          chip.input_programmed_ua == port[i].limit && !skin_reads);
    jiffies += SMB_SAFETY_POLL_MS;
    check("legacy source remains limited on the 3 A input profile",
          !smb_charge_control_apply(&chip) && !stopped() &&
          chip.input_programmed_ua == port[i].limit && !chip.higher_temperature_ready);

    apsd_reads = 0;
    /* Two reads each at admission, after settling and before release. */
    apsd_change_after = 6;
    apsd_new_value = port[next].result;
    check("legacy classification changes during final audit cut both paths",
          smb_charge_control_apply(&chip) == -EAGAIN && stopped() &&
          apsd_reads == 6 && !uncut_rate_changes);
    apsd_change_after = 0;

    io.regs[APSD_RESULT_STATUS] = port[next].result;
    check("changed default-current limit must settle before recovery",
          !smb_charge_control_apply(&chip) && stopped() &&
          chip.input_programmed_ua == port[next].limit && !uncut_rate_changes);
    jiffies += SMB_SAFETY_POLL_MS;
    check("recovery uses the new legacy ceiling without enabling higher current",
          !smb_charge_control_apply(&chip) && !stopped() &&
          chip.input_programmed_ua == port[next].limit && !chip.higher_temperature_ready);
  }
}

/* A fixed 5 V PD source also returned raw OCP. Only a live explicit
 * contract can supply its higher budget. Never carry it into a fallback.
 */
static void pd_legacy_fallback_cases(void)
{
  higher_setup();
  chip.higher_input_ua = chip.input_requested_ua = 3000000;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_PD_PPS;
  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 3000000;
  io.regs[APSD_RESULT_STATUS] = OCP_CHARGER_BIT;
  io.read_error = APSD_RESULT_STATUS;
  check("fixed PD contract prepares its own budget despite raw OCP",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.input_programmed_ua == 3000000);
  jiffies += SMB_SAFETY_POLL_MS;
  check("fixed PD with raw OCP passes the existing guarded admission",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.higher_temperature_ready);

  supplier.values[POWER_SUPPLY_PROP_CURRENT_MAX] = 0;
  check("zero PD offer stops charging without falling through to OCP",
        smb_charge_control_apply(&chip) == -ERANGE && stopped());
  io.read_error = -1;
  supplier.values[POWER_SUPPLY_PROP_USB_TYPE] = POWER_SUPPLY_USB_TYPE_C;
  check("default Type-C after a lost PD offer programs only the OCP budget",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.input_programmed_ua == 500000 && !uncut_rate_changes);
  jiffies += SMB_SAFETY_POLL_MS;
  check("settled OCP cannot reuse previous PD admission",
        !smb_charge_control_apply(&chip) && !stopped() &&
        chip.input_programmed_ua == 500000 && !chip.higher_temperature_ready);
}

static void higher_rate_cases(void)
{
  int before = checks;
  higher_setup();
  check("higher image boots at qualified900mA without skin polling",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.input_programmed_ua == 900000 && chip.safety_fcc_sel == 20 && !skin_reads);
  higher_setup(); chip.input_requested_ua = 1800000;
  check("higher request prepares2A and1.8A behind both cutoffs",
        !smb_charge_control_apply(&chip) && stopped() &&
        chip.safety_fcc_sel == 40 && chip.input_programmed_ua == 1800000 && skin_reads);
  jiffies += SMB_SAFETY_POLL_MS;
  check("settled higher rate opens only after fresh audit",
        !smb_charge_control_apply(&chip) && !stopped() &&
        !chip.charge_control_inhibited && chip.safety_afp_armed &&
        chip.safety_fcc_sel == 40 && chip.input_programmed_ua == 1800000);
  higher_lifecycle_cases();
  higher_final_cases();
  higher_thermal_cases();
  higher_transition_cases();
  higher_failure_cases();
  higher_review_regressions();
  higher_final_mode_cases();
  higher_boot_request_cases();
  adaptive_source_cases();
  adaptive_lifecycle_cases();
  adaptive_failure_cases();
  pd_input_profile_cases();
  legacy_reclassification_cases();
  pd_legacy_fallback_cases();
  printf("Higher current: %d checks, %d failures\n", checks-before, failures);
}
