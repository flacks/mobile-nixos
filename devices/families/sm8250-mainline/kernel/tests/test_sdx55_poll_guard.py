#!/usr/bin/env python3
import unittest

from sdx55_poll_guard import extract_poll_worker, poll_is_pm_guarded


PREFIX = """static void mhi_pci_poll_worker(struct work_struct *work)
{
	read_lock_bh(&mhi_cntrl->pm_lock);
"""
SUFFIX = """
	read_unlock_bh(&mhi_cntrl->pm_lock);
}
"""


class PollGuardTest(unittest.TestCase):
    def test_accepts_valid_non_error_guard(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
""" + SUFFIX
        self.assertTrue(poll_is_pm_guarded(worker))

    def test_rejects_inverted_error_guard(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
""" + SUFFIX
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_poll_outside_guard(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
	}
	mhi_poll_event_rings(mhi_cntrl);
""" + SUFFIX
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_additional_unguarded_poll(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
	mhi_poll_event_rings(mhi_cntrl);
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_parenthesized_additional_poll(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
	(mhi_poll_event_rings)(mhi_cntrl);
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_line_spliced_additional_poll(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
	mhi_poll_event_\\
rings(mhi_cntrl);
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_parenthesized_additional_lock(self):
        worker = """static void mhi_pci_poll_worker(struct work_struct *work)
{
	(read_lock_bh)(&mhi_cntrl->pm_lock);
	read_lock_bh(&mhi_cntrl->pm_lock);
	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_unlock_inside_guard(self):
        worker = PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
		read_unlock_bh(&mhi_cntrl->pm_lock);
	}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_guard_only_in_comment(self):
        worker = """static void mhi_pci_poll_worker(struct work_struct *work)
{
/*
	read_lock_bh(&mhi_cntrl->pm_lock);
	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
*/
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_guard_only_in_disabled_preprocessor_branch(self):
        worker = """static void mhi_pci_poll_worker(struct work_struct *work)
{
#if 0
	read_lock_bh(&mhi_cntrl->pm_lock);
	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
#endif
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_worker_inside_preprocessor_condition(self):
        source = """#if 0
""" + PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
""" + SUFFIX + "#endif\n"
        with self.assertRaisesRegex(ValueError, "conditionally compiled"):
            extract_poll_worker(source)

    def test_rejects_worker_inside_line_spliced_if_zero(self):
        source = "#i" + chr(92) + "\n" + "f 0\n" + PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
""" + SUFFIX + "#endif\n"
        with self.assertRaisesRegex(ValueError, "conditionally compiled"):
            extract_poll_worker(source)

    def test_rejects_worker_inside_trigraph_spliced_if_zero(self):
        source = "#i??/\nf 0\n" + PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
""" + SUFFIX + "#endif\n"
        with self.assertRaisesRegex(ValueError, "conditionally compiled"):
            extract_poll_worker(source)

    def test_rejects_worker_inside_line_spliced_define(self):
        source = "#define HIDDEN " + chr(92) + "\n" + PREFIX + """	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
""" + SUFFIX
        with self.assertRaisesRegex(ValueError, "preprocessor directive"):
            extract_poll_worker(source)

    def test_rejects_prototype_followed_by_decoy_function(self):
        source = """static void mhi_pci_poll_worker(struct work_struct *work);
static void decoy(void)
{
	read_lock_bh(&mhi_cntrl->pm_lock);
	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
}
"""
        with self.assertRaisesRegex(ValueError, "does not immediately"):
            extract_poll_worker(source)

    def test_rejects_line_spliced_comment_lookalike(self):
        worker = """static void mhi_pci_poll_worker(struct work_struct *work)
{
	// hidden guard follows \\
	read_lock_bh(&mhi_cntrl->pm_lock); \\
	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) && \\
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) { \\
		mhi_poll_event_rings(mhi_cntrl); \\
	} \\
	read_unlock_bh(&mhi_cntrl->pm_lock);
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))

    def test_rejects_digraph_disabled_lookalike(self):
        worker = """static void mhi_pci_poll_worker(struct work_struct *work)
{
%:if 0
	read_lock_bh(&mhi_cntrl->pm_lock);
	if (MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state) &&
	    !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		mhi_poll_event_rings(mhi_cntrl);
	}
	read_unlock_bh(&mhi_cntrl->pm_lock);
%:endif
}
"""
        self.assertFalse(poll_is_pm_guarded(worker))


if __name__ == "__main__":
    unittest.main()
