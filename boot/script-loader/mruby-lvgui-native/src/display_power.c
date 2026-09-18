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

void mrb_lvgui_display_power_init(mrb_state *mrb, struct RClass *native)
{
    mrb_define_module_function(mrb, native, "hal_set_display_enabled",
                              set_display_enabled, MRB_ARGS_REQ(1));
}
