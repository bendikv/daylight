// Run against the same LVGL controls as the CoreS3. These cases use the
// simulator's private storage and never enable its Wi-Fi.
void utility_workflows()
{
    from_home(3);
    if(has_text(lv_screen_active(),"Clear"))tap_label("Clear");
    tap_label("Search apps");fill_text("voice recorder");tap_label("Search");
    wait_label("Voice Notes");tap_label("Clear");
    tap_label("Search apps");fill_text("time");tap_label("Search");
    auto *focus=wait_label("Focus Timer");
    auto *clock=wait_label("Clock");
    expect(lv_obj_get_y(lv_obj_get_parent(lv_obj_get_parent(focus))) <
           lv_obj_get_y(lv_obj_get_parent(lv_obj_get_parent(clock))),
           "An app name precedes a keyword match");
    tap_label("Clear");leave_program(3);

    from_home(5);tap_label("Power history");wait_label("Live");tap_label("Live");leave_program(5);
    from_home(6);tap_label("PSRAM");wait_label("EXTERNAL MEMORY FREE");
    tap_label("Internal RAM");wait_label("INTERNAL MEMORY FREE");leave_program(6);
    from_home(14);tap_label("Splits");wait_label("Totals");tap_label("Totals");leave_program(14);
    from_home(15);tap_label("Edit timer");tap_label("5 min");wait_label("00:05:00");
    tap_label("Cancel");tap_label("Start");wait_label("Counting down");
    uint64_t tea_due=programs_next_countdown();
    expect(tea_due>lv_tick_get(),"Running timer gives standby an absolute deadline");
    tap_label("Oven");tap_label("Start");
    expect(programs_next_countdown()==tea_due,"Standby uses the earlier timer even while viewing another");
    tap_label("Tea");tap_label("Pause");tap_label("Oven");wait_label("Paused");
    expect(programs_next_countdown()>tea_due,"Pausing the earliest timer exposes the next deadline");
    // In Russian, an inactive timer's paused caption and the live Pause
    // button have the same text. Touch the wide action below the readout.
    tap(82,202);tap_label("Reset");tap_label("Tea");tap_label("Reset");
    expect(programs_next_countdown()==0,"Stopped timers release the standby deadline");leave_program(15);

    from_home(41);tap_label("AC");tap_label("6");tap_label("*");tap_label("7");tap_label("=");
    tap_label("History");tap_label("42");tap_label("+");tap_label("1");tap_label("=");
    wait_label("43");tap_label("AC");tap_label("7");tap_label("+");tap_label("=");
    wait_label("Check expression");wait_label("7+");tap_label("2");tap_label("=");wait_label("9");leave_program(41);

    from_home(42);tap(80,61);tap_label("Length");tap(77,197);tap_label("ft");
    wait_label("Feet");tap_label("Length");tap_label("Mass");tap_label("Mass");tap_label("Length");
    wait_label("Feet");leave_program(42);

    from_home(71);tap_label("Add hidden network");tap_label("Enter passphrase");fill_text("testdigits17");
    tap_label("Show");
    auto *pass=find_class(lv_screen_active(),&lv_textarea_class);
    expect(pass && !lv_textarea_get_password_mode(pass),"Show the typed Wi-Fi password");
    tap_label("Hide");expect(lv_textarea_get_password_mode(pass),"Mask the Wi-Fi password");
    leave_program(71);
    from_home(72);tap_label("Link details");wait_label("Local link details");
    tap_label("Back");leave_program(72);
    from_home(76);tap_label("Pick file");wait_label("Internal");tap_label("Cancel");
    wait_label("Start hotspot");leave_program(76);
    from_home(80);tap_label("Presets");wait_label("UTC offset presets");
    tap_label("UTC+05:00");wait_label("Time zone saved");wait_label("UTC+05:00");leave_program(80);

    std::puts("Utility workflows passed for search, monitors, timing, calculations, Wi-Fi, transfer and clock sync.");
}
