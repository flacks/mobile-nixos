/* The clock advances in sleep while timer ticks and ordinary workers stop. */
static struct device sleep_device, sleep_provider;
static struct wakeup_source sleep_wake_source;

static void sleep_enable(void)
{
  sleep_device = (struct device) {.data = &chip, .may_wake = true};
  if (chip.usb_current_node) sleep_device.node = &budget_node;
  sleep_provider = (struct device) {.may_wake = true};
  sleep_supply.dev.parent = &sleep_provider;
  sleep_wake_source = (struct wakeup_source) {};
  chip.dev = &sleep_device;
  chip.sleep_ws = &sleep_wake_source;
  chip.sleep_enabled = true;
  sleep_source_count = 1;
  sleep_source_error = sleep_source_refs = 0;
  sleep_source_present = rtc_present = true;
  hard_wakes = alarm_cancels = 0;
  work_pending = false;
  work_delay = -1;
}

static void sleep_setup(void)
{
  test_clock_offset = 0;
  enable_afp = hold_balance = true;
  source_setup();
  running();
  sleep_enable();
}

static void fire_sleep_alarm(unsigned int elapsed_ms)
{
  test_clock_offset += elapsed_ms;
  chip.sleep_alarm.armed = false;
  smb_sleep_alarm(&chip.sleep_alarm, ktime_get_boottime());
}

static void active_fcc_sleep_cases(void)
{
  int before = checks;
  for (int source_edge = 0; source_edge < 2; source_edge++) {
    test_clock_offset = 0;
    active_fcc_setup();
    if (smb_charge_control_apply(&chip)) abort();
    jiffies += SMB_SAFETY_POLL_MS;
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
    if (smb_charge_control_apply(&chip) || stopped()) abort();
    sleep_enable();
    io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
    io.props[POWER_SUPPLY_PROP_TEMP] = 150;
    if (smb_charge_control_apply(&chip) || !stopped()) abort();
    check("monitor sleep preserves the owned pending mid-band cycle behind cutoffs",
          !smb_sleep_prepare(&sleep_device) && stopped() &&
          chip.sleep_input_off && chip.fcc_resume_active &&
          !chip.charge_control_inhibited);
    if (source_edge) smb_handle_usb_plugin(0, &chip);
    fire_sleep_alarm(60000);
    smb_sleep_complete(&sleep_device);
    for (int tick_number = 0; tick_number < 20; tick_number++) {
      jiffies += 1000;
      if (smb_charge_control_apply(&chip)) abort();
    }
    check(source_edge ? "a sleep-time source edge still ends the pending cycle" :
                        "monitor sleep permits the same mid-band cycle to resume",
          io.regs[FAST_CHARGE_CURRENT_CFG] == 10 &&
          !chip.hold_balance.fault &&
          (source_edge ? chip.charge_control_inhibited &&
                         !(io.regs[CHARGING_ENABLE_CMD] & 1) :
                         !chip.charge_control_inhibited && !stopped() &&
                         (io.regs[CHARGING_ENABLE_CMD] & 1)));
  }
  for (int late = 0; late < 2; late++) {
    test_clock_offset = 0;
    active_fcc_setup();
    if (smb_charge_control_apply(&chip)) abort();
    jiffies += SMB_SAFETY_POLL_MS;
    io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 750000;
    if (smb_charge_control_apply(&chip) || stopped()) abort();
    sleep_enable();
    if (smb_sleep_prepare(&sleep_device)) abort();
    fire_sleep_alarm(late ? SMB_SAFETY_WATCHDOG_DEADLINE_MS + 1 : 5000);
    smb_sleep_complete(&sleep_device);
    check(late ? "enhanced active sleep still fails closed on watchdog expiry" :
                 "timely monitored sleep retains verified1A active charging",
          io.regs[FAST_CHARGE_CURRENT_CFG] == 20 &&
          (late ? stopped() && chip.safety_fault_latch == -ETIMEDOUT :
                  !stopped() && !chip.charge_control_inhibited &&
                  chip.fcc_audit_limit_ua == 1000000));
  }
  test_clock_offset = 0;
  printf("Guarded active FCC monitored sleep: %d checks, %d failures\n",
         checks - before, failures);
}

static void source_event_during_cancel(void)
{
  smb_handle_usb_plugin(0, &chip);
}

static void sleep_usb_bind(void)
{
  chip.usb_current_node = &budget_node;
  sleep_device.node = &budget_node;
  budget_device.node = &budget_node;
  budget_supply.dev.parent = &budget_device;
}

static void repeated_sleep_holding_cases(void)
{
  int before = checks;
  for (int budget = 500000; budget <= 900000; budget += 400000) {
    balance_setup(budget);
    sleep_enable();
    for (int cycle = 0; cycle < 5; cycle++) {
      io.props[POWER_SUPPLY_PROP_CAPACITY] = 79 - cycle;
      /* Keep the crossing in the sleep interval, not in preparation. */
      if (cycle == 4) io.props[POWER_SUPPLY_PROP_CAPACITY] = 76;
      /* Seed both an empty account and bounded existing charge debt. */
      chip.hold_balance.charge_uams = cycle % 2 ? 250000000 : 0;
      check("repeated holding prepares only with verified input cutoff",
            !smb_sleep_prepare(&sleep_device) && chip.sleep_input_off &&
            chip.sleep_prepared && stopped() && afp_off());
      s64 debt = chip.hold_balance.charge_uams;
      if (cycle == 4) io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
      io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = -250000;
      fire_sleep_alarm(60000);
      smb_sleep_complete(&sleep_device);
      check("repeated holding releases its alarm and wake ownership",
            !chip.sleep_prepared && !chip.sleep_alarm.armed &&
            !sleep_wake_source.active && !sleep_source_refs);
      if (cycle == 4) {
        check("sleep-time lower crossing starts a fresh permitted charge cycle",
              !stopped() && !chip.charge_control_inhibited && afp_on() &&
              !chip.hold_balance.initialized && !chip.hold_balance.fault);
      } else {
        check("unobserved sleep does not erase accumulated holding debt",
              (debt > 0 ? stopped() : usb_held()) &&
              chip.charge_control_inhibited &&
              chip.hold_balance.charge_uams == debt && !chip.hold_balance.fault);
        for (int tick_number = 0; tick_number < 8; tick_number++)
          check("one-second recovery audits survive repeated sleep",
                !tick(-250000, 1000) && !chip.hold_balance.fault &&
                !chip.safety_fault_latch);
        check("observed awake discharge restores useful threshold holding",
              usb_held() && afp_on() && chip.input_programmed_ua == budget);
      }
    }
  }
  test_clock_offset = 0;
  printf("Repeated sleep holding: %d checks, %d failures\n", checks - before, failures);
}

static void sleep_monitor_cases(void)
{
  int before = checks;
  sleep_setup();
  chip.sleep_enabled = false;
  unsigned int calls = io_ops;
  check("sleep monitoring opt-out leaves prepare inert",
        !smb_sleep_prepare(&sleep_device) && io_ops == calls &&
        !chip.sleep_prepared && !chip.sleep_alarm.armed);
  check("opt-out still cuts input in suspend",
        !smb_suspend(&sleep_device) && stopped() && afp_off());

  sleep_setup();
  u64 started = ktime_to_ms(ktime_get_boottime());
  check("active fixed PD charging arms a five-second audit alarm",
        !smb_sleep_prepare(&sleep_device) && chip.sleep_prepared &&
        chip.sleep_alarm.armed && chip.sleep_alarm.deadline == started + 5000 &&
        !stopped() && afp_on() && sleep_source_refs == 0);
  calls = io_ops;
  int pets = io.pets;
  check("prepared suspend performs no further bus I/O",
        !smb_suspend(&sleep_device) && io_ops == calls && !stopped());
  check("ordinary apply cannot touch suspended suppliers",
        smb_charge_control_apply(&chip) == -EBUSY && io_ops == calls);
  smb_charge_control_work(&chip.charge_control_work.work);
  check("a raced worker performs no I/O and does not requeue",
        io_ops == calls && !work_pending);
  fire_sleep_alarm(5000);
  check("alarm callback wakes and holds the system without feeding or I/O",
        io_ops == calls && io.pets == pets && sleep_wake_source.active &&
        hard_wakes == 1);
  check("resume waits for all suppliers before auditing",
        !smb_resume(&sleep_device) && io_ops == calls && chip.sleep_prepared);
  smb_sleep_complete(&sleep_device);
  check("completion audits before releasing its wake hold",
        !chip.sleep_prepared && !chip.sleep_alarm.armed && !stopped() &&
        afp_on() && io.pets == pets + 1 && !sleep_wake_source.active &&
        work_pending && !chip.safety_fault_latch);

  sleep_setup();
  sleep_usb_bind();
  check("PD sleep records independence from the gadget current allowance",
        !smb_sleep_prepare(&sleep_device) && chip.sleep_usb_independent &&
        !chip.sleep_input_off && !stopped() && afp_on());
  calls = io_ops;
  pets = io.pets;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, &budget_supply);
  check("USB bus suspend notification does not abort independent PD charging",
        !hard_wakes && !sleep_wake_source.active && io_ops == calls &&
        io.pets == pets && chip.sleep_alarm.armed && !work_pending);
  int usb_prior_wakes = hard_wakes;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, chip.battery_psy);
  check("independent source does not suppress battery safety notifications",
        hard_wakes == usb_prior_wakes + 1 && io_ops == calls);
  usb_prior_wakes = hard_wakes;
  smb_external_power_changed(&psy);
  check("independent source does not suppress supplier contract notifications",
        hard_wakes == usb_prior_wakes + 1 && io_ops == calls);
  usb_prior_wakes = hard_wakes;
  smb_handle_usb_plugin(0, &chip);
  check("independent source does not suppress a physical cable IRQ",
        hard_wakes == usb_prior_wakes + 1 && chip.sleep_source_changed && io_ops == calls);
  usb_prior_wakes = hard_wakes;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, &budget_supply);
  check("source invalidation prevents subsequent USB notification suppression",
        hard_wakes == usb_prior_wakes + 1 && io_ops == calls);
  smb_sleep_complete(&sleep_device);
  check("completion clears per-sleep USB independence",
        !chip.sleep_prepared && !chip.sleep_usb_independent && !chip.sleep_alarm.armed);

  sleep_setup();
  sleep_usb_bind();
  chip.sleep_prepared = true;
  calls = io_ops;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, &budget_supply);
  check("USB notifications still wake before independent admission is verified",
        hard_wakes == 1 && !chip.sleep_usb_independent && io_ops == calls);
  smb_sleep_complete(&sleep_device);

  sleep_setup();
  sleep_usb_bind();
  chip.sleep_usb_independent = true;
  rtc_present = false;
  check("failed prepare clears stale independent-source proof",
        smb_sleep_prepare(&sleep_device) == -EBUSY &&
        !chip.sleep_usb_independent && !chip.sleep_prepared && stopped());

  sleep_setup();
  sleep_usb_bind();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("input-off sleep does not claim active source independence",
        !smb_sleep_prepare(&sleep_device) && chip.sleep_input_off &&
        !chip.sleep_usb_independent && stopped());
  calls = io_ops;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, &budget_supply);
  check("verified input-off sleep also defers gadget notifications",
        !hard_wakes && io_ops == calls && chip.sleep_alarm.armed);
  smb_sleep_complete(&sleep_device);

  sleep_setup();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  for (int cycle = 0; cycle < 5; cycle++) {
    check("repeated sleep preserves an already admitted charge cycle",
          !smb_sleep_prepare(&sleep_device) && !stopped() && afp_on());
    fire_sleep_alarm(5000);
    smb_sleep_complete(&sleep_device);
    check("repeated completion preserves thresholds and wake ownership",
          !stopped() && chip.charge_control_start == 75 &&
          chip.charge_control_end == 80 && !sleep_wake_source.active &&
          !chip.sleep_alarm.armed && !sleep_source_refs);
  }

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  pets = io.pets;
  fire_sleep_alarm(16000);
  smb_sleep_complete(&sleep_device);
  check("late resume cuts input without renewing the expired watchdog",
        stopped() && afp_off() && timeout_latched() && io.pets == pets &&
        !sleep_wake_source.active);
  check("verified latched cutoff can use input-off monitoring",
        !smb_sleep_prepare(&sleep_device) && chip.sleep_alarm.armed &&
        chip.sleep_alarm.deadline == ktime_to_ms(ktime_get_boottime()) + 60000 &&
        stopped() && timeout_latched() && io.pets == pets);
  smb_sleep_complete(&sleep_device);

  for (int fault = 0; fault < 7; fault++) {
    sleep_setup();
    switch (fault) {
    case 0: rtc_present = false; break;
    case 1: sleep_device.may_wake = false; break;
    case 2: sleep_provider.may_wake = false; break;
    case 3: sleep_source_count = 2; break;
    case 4: sleep_source_present = false; break;
    case 5: sleep_source_error = -EIO; break;
    case 6: sleep_supply.dev.parent = NULL; break;
    }
    check("missing wake support refuses unmonitored plugged-in sleep",
          smb_sleep_prepare(&sleep_device) == -EBUSY && stopped() && afp_off() &&
          !chip.sleep_prepared && !chip.sleep_alarm.armed && work_pending &&
          !sleep_wake_source.active && !sleep_source_refs);
  }

  sleep_setup();
  io.regs[INT_RT_STS] = 0;
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 0;
  rtc_present = false;
  check("battery-only sleep needs no periodic charging alarm",
        !smb_sleep_prepare(&sleep_device) && stopped() && !chip.sleep_alarm.armed);
  smb_sleep_complete(&sleep_device);
  check("battery-only completion stays cut off", stopped());

  sleep_setup();
  chip.usb_hold_enabled = true;
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("upper threshold enters monitored input-off sleep",
        !smb_sleep_prepare(&sleep_device) && stopped() && afp_off() &&
        chip.sleep_alarm.deadline == ktime_to_ms(ktime_get_boottime()) + 60000);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 75;
  fire_sleep_alarm(60000);
  smb_sleep_complete(&sleep_device);
  check("lower threshold resumes charging without a new cable edge",
        !stopped() && afp_on() && !chip.charge_control_inhibited &&
        !chip.sleep_source_changed && !chip.safety_fault_latch);
  check("active charging can prepare after an input-off interval",
        !smb_sleep_prepare(&sleep_device) && !stopped() && afp_on());
  calls = io_ops;
  int prior_wakes = hard_wakes;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, chip.battery_psy);
  check("previous cutoff cannot suppress active charging notifications",
        hard_wakes == prior_wakes + 1 && sleep_wake_source.active && io_ops == calls);
  smb_sleep_complete(&sleep_device);

  sleep_setup();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
  check("notification regression starts with verified input-off sleep",
        !smb_sleep_prepare(&sleep_device) && stopped() && afp_off());
  calls = io_ops;
  pets = io.pets;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, chip.battery_psy);
  check("battery update cannot abort verified input-off sleep",
        !hard_wakes && !sleep_wake_source.active && io_ops == calls &&
        io.pets == pets && !work_pending && chip.sleep_alarm.armed);
  smb_external_power_changed(&psy);
  check("supplier update is deferred while both power paths are off",
        !hard_wakes && !sleep_wake_source.active && io_ops == calls &&
        io.pets == pets && !work_pending && chip.sleep_alarm.armed);
  prior_wakes = hard_wakes;
  smb_handle_usb_plugin(0, &chip);
  check("real cable IRQ still wakes verified input-off sleep",
        hard_wakes == prior_wakes + 1 && sleep_wake_source.active &&
        chip.sleep_source_changed && io_ops == calls);
  smb_sleep_complete(&sleep_device);
  check("input-off completion drains its alarm and wake ownership",
        !chip.sleep_alarm.armed && !chip.sleep_prepared && !sleep_wake_source.active);

  sleep_setup();
  chip.sleep_prepared = true;
  chip.safety_input_held = true;
  calls = io_ops;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, chip.battery_psy);
  check("cutoff intent alone cannot suppress a notification wake",
        hard_wakes == 1 && sleep_wake_source.active && io_ops == calls);
  smb_sleep_complete(&sleep_device);

  test_clock_offset = 0;
  enable_afp = hold_balance = true;
  hold_open();
  tick(200000, 1000);
  sleep_enable();
  s64 debt = chip.hold_balance.charge_uams;
  check("holding is cut before its sampling interval can be lost",
        debt > 0 && !smb_sleep_prepare(&sleep_device) && stopped() &&
        chip.hold_balance.paused && !chip.hold_balance.fault);
  fire_sleep_alarm(60000);
  io.props[POWER_SUPPLY_PROP_CURRENT_NOW] = 0;
  smb_sleep_complete(&sleep_device);
  check("unobserved sleep does not erase positive holding debt",
        chip.hold_balance.charge_uams >= debt && !chip.hold_balance.fault);

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  pets = io.pets;
  calls = io_ops;
  smb_handle_usb_plugin(0, &chip);
  check("cable event is deferred and wakes without touching buses",
        chip.sleep_source_changed && hard_wakes == 1 && io_ops == calls &&
        sleep_wake_source.active);
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  smb_sleep_complete(&sleep_device);
  check("deferred source transition cuts the old budget before re-audit",
        stopped() && afp_off() && io.pets == pets &&
        chip.safety_start_after == jiffies + 5000 && !chip.sleep_source_changed);
  jiffies += 5000;
  smb_charge_control_apply(&chip);
  check("reconnect above the start threshold cannot restart main charging",
        !(io.regs[CHARGING_ENABLE_CMD] & CHARGING_ENABLE_CMD_BIT));

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  calls = io_ops;
  pets = io.pets;
  smb_external_power_changed(&psy);
  check("supplier notification wakes without suspended I/O",
        io_ops == calls && hard_wakes && sleep_wake_source.active);
  supplier.values[POWER_SUPPLY_PROP_ONLINE] = 0;
  smb_sleep_complete(&sleep_device);
  check("lost source permission cannot receive a fresh feed",
        stopped() && afp_off() && io.pets == pets);

  sleep_setup();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 79;
  pets = io.pets;
  cancel_hook = source_event_during_cancel;
  check("source edge during work drain ends the old cycle before the audit",
        !smb_sleep_prepare(&sleep_device) && stopped() && afp_off() &&
        io.pets == pets && chip.safety_start_after == jiffies + 5000);
  smb_sleep_complete(&sleep_device);

  test_clock_offset = 0;
  enable_afp = hold_balance = true;
  current_setup();
  io.props[POWER_SUPPLY_PROP_CAPACITY] = 74;
  running();
  sleep_enable();
  check("configured SDP current is cut before system sleep",
        !smb_sleep_prepare(&sleep_device) && stopped() && afp_off() &&
        chip.sleep_alarm.deadline == ktime_to_ms(ktime_get_boottime()) + 60000);
  budget_value = 2000;
  fire_sleep_alarm(60000);
  smb_sleep_complete(&sleep_device);
  check("SDP resume cannot exceed a retained bus suspend allowance", stopped());

  const int ports[] = {DCP_CHARGER_BIT, OCP_CHARGER_BIT, CDP_CHARGER_BIT};
  for (unsigned int i = 0; i < ARRAY_SIZE(ports); i++) {
    test_clock_offset = 0;
    enable_afp = hold_balance = true;
    legacy_setup(ports[i], 0);
    io.props[POWER_SUPPLY_PROP_CAPACITY] = 74;
    running();
    sleep_enable();
    check("independent charging port retains admitted input during sleep",
          !smb_sleep_prepare(&sleep_device) && !stopped() && afp_on() &&
          chip.sleep_alarm.deadline == ktime_to_ms(ktime_get_boottime()) + 5000);
    fire_sleep_alarm(5000);
    smb_sleep_complete(&sleep_device);
    check("charging port retains bounded charging after wake",
          !stopped() && afp_on() && !chip.safety_fault_latch);
  }

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  calls = io_ops;
  smb_charge_control_notifier(&chip.psy_nb, PSY_EVENT_PROP_CHANGED, chip.battery_psy);
  check("battery notification wakes without suspended sensor reads",
        io_ops == calls && hard_wakes && sleep_wake_source.active);
  union power_supply_propval request = {.intval = 0};
  check("property request during transition is explicitly rejected",
        smb_set_property(&psy, POWER_SUPPLY_PROP_STATUS, &request) == -EBUSY &&
        !chip.safety_user_suspend && io_ops == calls);
  smb_sleep_complete(&sleep_device);

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  fire_sleep_alarm(5000);
  io.props[POWER_SUPPLY_PROP_TEMP] = 460;
  pets = io.pets;
  smb_sleep_complete(&sleep_device);
  check("hot resume cuts input before another watchdog feed",
        stopped() && afp_off() && io.pets == pets && !sleep_wake_source.active);
  check("verified thermal cutoff retains input-off recovery monitoring",
        !smb_sleep_prepare(&sleep_device) && stopped() &&
        chip.sleep_alarm.deadline == ktime_to_ms(ktime_get_boottime()) + 60000);
  smb_sleep_complete(&sleep_device);

  sleep_setup();
  delay_prop = POWER_SUPPLY_PROP_TEMP;
  io_delay = 6000;
  check("slow preparation cannot postpone the five-second alarm indefinitely",
        smb_sleep_prepare(&sleep_device) == -ETIMEDOUT && stopped() &&
        !chip.sleep_alarm.armed && !chip.sleep_prepared && work_pending);

  for (int failure = 0; failure < 2; failure++) {
    sleep_setup();
    io.props[POWER_SUPPLY_PROP_CAPACITY] = 80;
    io.write_error = failure ? CHARGING_ENABLE_CMD : USBIN_CMD_IL;
    check("unverified sleep cutoff aborts instead of dropping protection",
          smb_sleep_prepare(&sleep_device) < 0 && !chip.sleep_prepared &&
          !chip.sleep_alarm.armed && afp_on());
    io.write_error = -1;
  }

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  check("hibernation freeze cancels monitoring and cuts both paths",
        !smb_freeze(&sleep_device) && !chip.sleep_alarm.armed && stopped() && afp_off());
  smb_resume(&sleep_device);
  check("thaw defers re-admission until completion", stopped());
  smb_sleep_complete(&sleep_device);
  check("completion after freeze restores monitored admission", !stopped() && afp_on());

  sleep_setup();
  smb_sleep_prepare(&sleep_device);
  struct platform_device pdev = {.dev = {.data = &chip}};
  smb_shutdown(&pdev);
  check("shutdown cannot inherit a sleep charging alarm",
        stopped() && afp_off() && !chip.sleep_alarm.armed);
  smb_cleanup_sleep(&chip);
  check("cleanup drains alarm and releases its wake source",
        !chip.sleep_alarm.armed && !sleep_wake_source.active);

  probe_setup();
  sleep_monitor = true;
  watchdog_afp = false;
  check("sleep opt-in without AFP is rejected after inherited cutoff",
        actual_probe_config(&probe_chip, &probe_match) == -EINVAL && probe_cut_off());
  sleep_monitor = false;
  test_clock_offset = 0;
  printf("Sleep monitoring: %d checks, %d failures\n", checks - before, failures);
  repeated_sleep_holding_cases();
}
