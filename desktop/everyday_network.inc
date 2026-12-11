// The simulator supplies service snapshots. Opening these controls never joins
// a real network, starts a hotspot, or writes the hardware clock.
void everyday_network_workflows(const std::filesystem::path &directory)
{
    wf_view_t original_wifi{}, connected{};
    net_result_t original_result{}, result{};
    wf_read(&original_wifi);
    net_read(&original_result);
    connected.state = WF_READY;
    std::strcpy(connected.connected.ssid, "Daylight test network");
    std::strcpy(connected.ip, "192.0.2.42");
    std::strcpy(connected.gateway, "192.0.2.1");
    std::strcpy(connected.notice, "LAN ready / Internet unchecked");
    wf_simulate_view(&connected);

    from_home(71);
    wait_label("Daylight test network");
    tap_label("IP and DNS");
    tap_label("Back");
    wait_label("Daylight test network");
    save_png(directory / "network-connected.png");
    leave_program(71);

    from_home(72);
    std::strcpy(result.dns, "Name resolved");
    std::strcpy(result.https, "No verified HTTPS response");
    net_simulate_result(&result);
    wait_label("No verified HTTPS response");
    expect_text("Name resolved");
    save_png(directory / "network-check-result.png");
    tap_label("Link details");
    wait_label("Local link details");
    tap_label("Back");
    result.busy = true;
    net_simulate_result(&result);
    wait_label("Checking...");
    expect(!has_text(lv_screen_active(), "Name resolved"), "A fresh check hides the prior DNS result");
    result.busy = false;
    net_simulate_result(&result);
    wait_label("No verified HTTPS response");
    tap_label("Wi-Fi");
    wf_view_t disconnected{};
    wf_simulate_view(&disconnected);
    step(100);
    std::strcpy(connected.connected.ssid, "Daylight cafe");
    wf_simulate_view(&connected);
    wait_label("Daylight cafe");
    tap_label("Done");
    wait_label("Not checked");
    expect(!has_text(lv_screen_active(), "Name resolved"), "A new network starts without the previous DNS verdict");
    expect(!has_text(lv_screen_active(), "No verified HTTPS response"), "A new network starts without the previous HTTPS verdict");
    leave_program(72);

    from_home(76);
    wait_label("Disconnect from your network in Wi-Fi first.");
    expect(!has_text(lv_screen_active(), "Start hotspot"), "A joined station offers Wi-Fi setup directly");
    tap_label("Wi-Fi Manager");
    wait_label("Daylight cafe");
    tap_label("Done");
    wait_label("Wi-Fi Manager");
    save_png(directory / "network-transfer-station.png");
    leave_program(76);

    from_home(80);
    result.compared = true;
    result.delta = 15;
    std::snprintf(result.clock, sizeof(result.clock), tr("Offset %+lld s / RTT %lu ms"), 15LL, 24UL);
    net_simulate_result(&result);
    wait_label("Your clock is behind");
    expect_text("Set clock");
    save_png(directory / "network-clock-compared.png");
    result.delta = -15;
    net_simulate_result(&result);
    wait_label("Your clock is ahead");
    result.delta = 0;
    net_simulate_result(&result);
    wait_label("Your clock matches");
    // Going offline and back to the same network starts a new station session.
    tap_label("Wi-Fi");
    wf_simulate_view(&disconnected);
    step(100);
    wf_simulate_view(&connected);
    wait_label("Daylight cafe");
    tap_label("Done");
    wait_label("Compare");
    expect(!has_text(lv_screen_active(), "Set clock"), "An earlier Wi-Fi session cannot set the RTC");

    // Keep the real device's two-minute window, with a nearly expired fixture.
    result.sample_ms = lv_tick_get() - 118000u;
    net_simulate_result(&result);
    wait_label("Set clock");
    step(2500);
    expect(!has_text(lv_screen_active(), "Set clock"), "An expired sample drops its Set clock action while the page stays open");
    expect_text("Compare");
    result.sample_ms = 0;
    result.busy = true;
    net_simulate_result(&result);
    wait_label("Setting clock...");
    expect(!has_text(lv_screen_active(), "Set clock"), "Clock write is offered only after a completed comparison");
    leave_program(80);

    wf_simulate_view(&original_wifi);
    net_simulate_result(&original_result);
    from_home(73);
    tap_label("Turn Bluetooth on");
    wait_label("Paired devices / 0");
    tap_label("Paired devices / 0");
    wait_label("Nothing paired yet. Connect, then choose Pair.");
    save_png(directory / "network-bluetooth-empty.png");
    tap_label("Find devices");
    wait_label("Desk lamp");
    tap_label("Back");
    tap_label("Turn Bluetooth off");
    wait_label("Turn Bluetooth on");
    leave_program(73);
    std::puts("Network workflows passed for Wi-Fi identity, check results, Bluetooth discovery, transfer setup and clock review.");
}
