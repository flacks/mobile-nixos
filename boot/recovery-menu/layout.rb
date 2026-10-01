module BootGUI
  module SectionLayout
    def balance_section_spacing()
      @container.get_style(LVGL::PAGE_STYLE::SCRL).tap do |style|
        style.body_padding_top = LVGUI.row_padding
        style.body_padding_bottom = LVGUI.row_padding
        style.body_padding_inner = LVGUI.row_padding
      end
    end

    def align_background_after(label)
      return unless @background

      y = label.get_height + LVGUI.row_padding
      widget = label
      until widget.lv_obj_pointer.to_i == @screen.lv_obj_pointer.to_i
        y += widget.get_y
        widget = widget.get_parent
      end
      height = [LVGUI.pixel_scale(1280), @screen.get_height - y].max
      path = LVGL::Hacks.get_asset_path("app-background.svg")
      @background.set_src("#{path}?height=#{height}")
      @background.set_x((@screen.get_width - @background.get_width) / 2)
      @background.set_y(y)
    end
  end

  class GenerationButton < LVGUI::Button
    def initialize(parent, choice)
      super(parent)
      set_layout(LVGL::LAYOUT::COL_L)

      # Keep the whole row touchable, with equal padding on opposite sides.
      [LVGL::BTN_STYLE::REL, LVGL::BTN_STYLE::PR].each do |state|
        style = get_style(state).dup
        style.body_padding_top = LVGUI.row_padding / 2
        style.body_padding_bottom = LVGUI.row_padding / 2
        style.body_padding_left = LVGUI.col_padding
        style.body_padding_right = LVGUI.col_padding
        style.body_padding_inner = LVGUI.pixel_scale(8)
        style.body_radius = LVGUI.pixel_scale(16)
        style.body_shadow_width = 0
        style.body_main_color = state == LVGL::BTN_STYLE::REL ? LVGUI::Colors::BLUE_LIGHTER : LVGUI::Colors::BLUE_LIGHT
        style.body_grad_color = style.body_main_color
        style.body_border_width = LVGUI.pixel_scale(2)
        style.body_border_color = choice["default"] ? LVGUI::Colors::GREEN : LVGUI::Colors::BLUE_LIGHT
        set_style(state, style)
      end

      title, details = choice["name"].split("\n", 2)
      set_label(title)
      configure_label(@label, LVGUI::Fonts.secondary(), LVGUI::Colors::BLUE_DARKER)

      description = LVGL::LVLabel.new(self)
      role = choice["default"] ? "Default" : "Previous"
      description.set_text([role, details].compact.join(" · "))
      configure_label(description, LVGUI::Fonts.primary(20), LVGUI::Colors::BLUE_DARK2)
    end

    def configure_label(label, font, color)
      label.set_click(false)
      label.set_long_mode(LVGL::LABEL_LONG::BREAK)
      label.set_width(get_width_fit)
      label.set_align(LVGL::LABEL_ALIGN::LEFT)
      style = label.get_style(LVGL::LABEL_STYLE::MAIN).dup
      style.text_font = font
      style.text_color = color
      label.set_style(LVGL::LABEL_STYLE::MAIN, style)
    end
  end
end
