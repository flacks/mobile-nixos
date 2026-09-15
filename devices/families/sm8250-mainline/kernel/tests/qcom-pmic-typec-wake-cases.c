static struct device dev;
static struct pmic_typec tcpm;
static struct pmic_typec_wake_irq entries[16];
static int checks, failures;
static void check(const char *name, bool condition)
{
  checks++;
  if (!condition) { printf("FAIL: %s\n", name); failures++; }
}
static void setup(unsigned int nr)
{
  memset(entries, 0, sizeof(entries));
  memset(depth, 0, sizeof(depth));
  memset(enables, 0, sizeof(enables));
  memset(disables, 0, sizeof(disables));
  fail_enable = fail_disable = -1;
  shared_parent_depth = 3; /* References owned by other SPMI children. */
  underflows = 0;
  tcpm = (struct pmic_typec) { .dev = &dev, .wake_irqs = entries,
                              .max_wake_irqs = 16 };
  dev = (struct device) { .data = &tcpm, .may_wakeup = true };
  for (unsigned int i = 0; i < nr; i++)
    if (qcom_pmic_typec_register_wake_irq(&tcpm, i + 1)) abort();
}
static bool balanced(void)
{
  if (shared_parent_depth != 3 || underflows) return false;
  for (unsigned int i = 0; i < tcpm.nr_wake_irqs; i++)
    if (entries[i].enabled || depth[entries[i].irq]) return false;
  return true;
}
static bool armed(void)
{
  if (shared_parent_depth != 3 + (int)tcpm.nr_wake_irqs || underflows) return false;
  for (unsigned int i = 0; i < tcpm.nr_wake_irqs; i++)
    if (!entries[i].enabled || depth[entries[i].irq] != 1) return false;
  return true;
}
int main(void)
{
  setup(0);
  check("negative IRQ rejected without registration", qcom_pmic_typec_register_wake_irq(&tcpm, -1) == -EINVAL && tcpm.nr_wake_irqs == 0);
  check("register first IRQ", !qcom_pmic_typec_register_wake_irq(&tcpm, 1));
  check("duplicate rejected without taking a wake reference", qcom_pmic_typec_register_wake_irq(&tcpm, 1) == -EEXIST && tcpm.nr_wake_irqs == 1 && balanced());
  setup(16);
  check("registry capacity enforced", qcom_pmic_typec_register_wake_irq(&tcpm, 17) == -ENOSPC && tcpm.nr_wake_irqs == 16);
  for (unsigned int count = 7; count <= 14; count += 7) {
    setup(count);
    dev.may_wakeup = false;
    check("disabled wake policy takes no references", !qcom_pmic_typec_suspend(&dev) && balanced());
    qcom_pmic_typec_complete(&dev);
    check("completion without arming balances", balanced());
    dev.may_wakeup = true;
    for (int cycle = 0; cycle < 3; cycle++) {
      check("all requested port and PD IRQs arm", !qcom_pmic_typec_suspend(&dev) && armed());
      qcom_pmic_typec_complete(&dev);
      check("normal completion releases owned references", balanced());
    }
    check("a second suspend cannot stack wake references", !qcom_pmic_typec_suspend(&dev) && !qcom_pmic_typec_suspend(&dev) && armed());
    dev.may_wakeup = false;
    qcom_pmic_typec_complete(&dev);
    check("policy change while armed does not skip cleanup", balanced());
    setup(count);
    qcom_pmic_typec_suspend(&dev);
    qcom_pmic_typec_cleanup_wake_irqs(&tcpm);
    check("removal cleanup balances requested IRQs", balanced());
    qcom_pmic_typec_cleanup_wake_irqs(&tcpm);
    check("repeated cleanup does not underflow", balanced());
    for (unsigned int broken = 1; broken <= count; broken++) {
      setup(count);
      fail_enable = broken;
      check("failed arming aborts and rolls back every prior IRQ", qcom_pmic_typec_suspend(&dev) == -EIO && balanced());
      check("failed IRQ is never treated as owned", !entries[broken - 1].enabled && disables[broken] == 0);
      qcom_pmic_typec_complete(&dev);
      check("completion after arming error remains balanced", balanced());
      fail_enable = -1;
      check("suspend recovers after arming error", !qcom_pmic_typec_suspend(&dev) && armed());
      qcom_pmic_typec_complete(&dev);
      check("recovery completion balances", balanced());

      setup(count);
      qcom_pmic_typec_suspend(&dev);
      fail_disable = broken;
      qcom_pmic_typec_complete(&dev);
      check("failed cleanup keeps exactly its owned reference", shared_parent_depth == 4 && entries[broken - 1].enabled && depth[broken] == 1);
      check("failed cleanup does not prevent clearing other IRQs", !underflows && disables[1] >= 1 && disables[count] >= 1);
      int before = enables[broken];
      check("new suspend refuses unresolved cleanup without stacking", qcom_pmic_typec_suspend(&dev) == -EIO && shared_parent_depth == 4 && enables[broken] == before);
      dev.may_wakeup = false;
      check("disabled wake policy still refuses unresolved old reference", qcom_pmic_typec_suspend(&dev) == -EIO && shared_parent_depth == 4);
      fail_disable = -1;
      qcom_pmic_typec_complete(&dev);
      check("later completion retries failed cleanup", balanced());
    }
    for (unsigned int broken = 2; broken <= count; broken++) {
      setup(count);
      fail_enable = broken;
      fail_disable = broken - 1;
      check("partial rollback failure preserves ownership", qcom_pmic_typec_suspend(&dev) == -EIO && shared_parent_depth == 4 && entries[broken - 2].enabled && !entries[broken - 1].enabled);
      fail_disable = -1;
      qcom_pmic_typec_complete(&dev);
      check("completion after failed suspend retries partial rollback", balanced());
    }
  }
  printf("PMIC Type-C IRQ wake lifecycle: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
