#include <mruby.h>
#include <lvgl/lvgl.h>
#include <hal.h>

static mrb_value set_display_enabled(mrb_state *mrb, mrb_value self)
{
    mrb_bool enabled;
    (void)self;
    mrb_get_args(mrb, "b", &enabled);
    return mrb_fixnum_value(hal_set_display_enabled(enabled));
}

static mrb_value set_wake_keys_only(mrb_state *mrb, mrb_value self)
{
    mrb_bool enabled;
    (void)self;
    mrb_get_args(mrb, "b", &enabled);
    return mrb_fixnum_value(hal_set_wake_keys_only(enabled));
}

static mrb_value wake_key_activity(mrb_state *mrb, mrb_value self)
{
    (void)mrb;
    (void)self;
    return mrb_fixnum_value(hal_wake_key_activity());
}

void mrb_lvgui_display_power_init(mrb_state *mrb, struct RClass *native)
{
    mrb_define_module_function(mrb, native, "hal_set_display_enabled",
                              set_display_enabled, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, native, "hal_set_wake_keys_only",
                              set_wake_keys_only, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, native, "hal_wake_key_activity",
                              wake_key_activity, MRB_ARGS_NONE());
}
