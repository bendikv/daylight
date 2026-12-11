// The Bluetooth app against the desktop build's scripted neighbourhood: the
// same screens and requests as the CoreS3, without a radio.
void bluetooth_workflow(const std::filesystem::path &directory)
{
    char note[96];
    expect(ble_selftest(note,sizeof(note)),note);

    from_home(73);wait_label("Bluetooth off");wait_label("Turn Bluetooth on");
    save_png(directory/"bluetooth-menu.png");
    tap_label("Find devices");wait_label("Nearby devices");wait_label("Desk lamp");
    expect_text("Apple device");expect_text("Rescan");
    save_png(directory/"bluetooth-nearby.png");
    // A beacon explains itself instead of failing to connect.
    tap_label("Apple device");wait_label("This device only broadcasts.");

    tap_label("Desk lamp");wait_label("Battery");
    expect_text("Generic Access");expect_text("Environment");expect_text("Pair");
    save_png(directory/"bluetooth-device.png");
    tap_label("Pair");wait_label("Yes, pair");expect_text("482 913");expect_text("Pair with Desk lamp");
    save_png(directory/"bluetooth-pairing.png");
    tap_label("Yes, pair");wait_label("Paired");

    tap_label("Battery");wait_label("Battery Level");
    tap_label("Battery Level");wait_label("87%");expect_text("Read");expect_text("Live: off");
    save_png(directory/"bluetooth-value.png");
    tap_label("Live: off");wait_label("Live: on");wait_label("86%");
    {
        // A finger resting on Back while a live value arrives still goes back:
        // the page is brought up to date around it instead of being rebuilt.
        auto *back=wait_label("Back");
        while(!lv_obj_has_flag(back,LV_OBJ_FLAG_CLICKABLE))back=lv_obj_get_parent(back);
        lv_area_t at;lv_obj_get_coords(back,&at);
        static dl_ble_view_t before,after;
        dl_ble_snapshot(&before);
        dl_ble_request_t again={};again.action=DL_BT_READ;again.handle=before.value_handle;again.link_id=before.link_id;
        expect(dl_ble_submit(&again),"The value can be read again");
        bool arrived=false;
        for(int i=0;i<400 && !arrived;++i){std::this_thread::sleep_for(std::chrono::milliseconds(2));dl_ble_snapshot(&after);arrived=after.revision!=before.revision;}
        expect(arrived,"A new reading arrived");
        // The page has not caught up yet. Press now, and let it catch up under the finger.
        uint32_t rebuilds=kit_last().serial;
        touch((at.x1+at.x2)/2,(at.y1+at.y2)/2,true);step(20);
        for(int i=0;i<12 && kit_last().serial==rebuilds;++i)step(30);
        expect(kit_last().serial!=rebuilds,"The page caught up while Back was held");
        {auto did=kit_last();std::snprintf(note,sizeof(note),"A new reading repaints only the lines that changed (reused %u made %u removed %u repainted %u)",did.reused,did.made,did.removed,did.repainted);
        expect(did.reused>3 && did.made==0 && did.repainted<=6,note);}
        auto *still=wait_label("Back");
        while(!lv_obj_has_flag(still,LV_OBJ_FLAG_CLICKABLE))still=lv_obj_get_parent(still);
        expect(still==back && lv_obj_has_state(back,LV_STATE_PRESSED),"The held button stayed in place and pressed");
        touch((at.x1+at.x2)/2,(at.y1+at.y2)/2,false);for(int i=0;i<8;++i)step(40);
        expect(!has_text(lv_screen_active(),"Live: on"),"Releasing Back left the value page");
    }
    wait_label("Battery Level");tap_label("Back");wait_label("Generic Access");

    tap_label("Generic Access");tap_label("Device Name");wait_label("Write");
    tap_label("Write");wait_label("New value");fill_text("0x4");tap_label("Write");
    wait_label("Use text, or 0x and hex pairs");
    fill_text("Shelf lamp");tap_label("Write");wait_label("Shelf lamp");
    tap_label("Write");fill_text("0x4f 4b");tap_label("Write");wait_label("OK");
    tap_label("Back");tap_label("Back");wait_label("Disconnect");
    tap_label("Disconnect");wait_label("Find devices");expect_text("Ready");

    tap_label("Paired devices / 1");wait_label("Paired devices");
    tap_label("Desk lamp");wait_label("Connect");tap_label("Forget");wait_label("Forget pairing?");
    tap_label("Keep");wait_label("Connect");tap_label("Forget");tap_label("Forget");
    wait_label("Nothing paired yet. Connect, then choose Pair.");
    tap_label("Back");wait_label("Paired devices / 0");

    tap_label("Let a phone connect");wait_label("Phone link");wait_label("Daylight-AB12");
    expect_text("Stop being visible");
    save_png(directory/"bluetooth-phone.png");
    expect(dl_ble_sim_phone(), "A phone can connect while Daylight is visible");
    tap_label("Send message");
    wait_label("Message to phone");
    fill_text("First link");
    tap_label("Send");
    wait_label("Send message");
    static dl_ble_view_t link;
    dl_ble_snapshot(&link);
    expect(link.echo_notifies == 1, "The connected phone can receive a message");
    tap_label("Send message");
    wait_label("Message to phone");
    fill_text("Only for the first phone");
    dl_ble_request_t drop = {};
    drop.action = DL_BT_DISCONNECT;
    drop.link_id = link.link_id;
    expect(dl_ble_submit(&drop) && dl_ble_sim_phone(), "Another phone can connect after the first leaves");
    dl_ble_request_t stale = drop;
    stale.action = DL_BT_SEND;
    stale.length = 1;
    stale.value[0] = 'A';
    expect(!dl_ble_submit(&stale), "A queued send must still belong to the current phone");
    wait_label("Send message");
    expect(!keyboard_is_open(), "Changing phones closes the old draft");
    dl_ble_snapshot(&link);
    expect(link.echo_notifies == 0 && link.value_len == 0, "A new phone starts with a clean session");
    tap_label("Send message");
    wait_label("Message to phone");
    expect_typed("", "A new phone gets an empty editor");
    tap_label("Cancel");
    wait_label("Disconnect");
    tap_label("Disconnect");
    wait_label("Stop being visible");
    tap_label("Back");wait_label("Phone link / visible");
    // Leaving the app keeps the radio as it was; coming back shows it.
    leave_program(73);
    from_home(73);wait_label("Visible to phones");
    tap_label("Phone link / visible");tap_label("Stop being visible");wait_label("Become visible");
    tap_label("Back");tap_label("Turn Bluetooth off");wait_label("Bluetooth off");
    // With no existing bond, opting in must leave Wi-Fi as the sole owner.
    expect(dl_radio_claim(DL_RADIO_WIFI), "Wi-Fi claims its station");
    dl_radio_station_joined(dl_radio_station_epoch());
    events_post(EVENT_WIFI);
    tap_label("Use paired BLE");wait_label("Pair a device with Wi-Fi off first");
    expect(dl_radio_owner()==DL_RADIO_WIFI, "No saved bond means no concurrent link");
    dl_radio_release(DL_RADIO_WIFI);
    events_post(EVENT_WIFI);

    // Pair one peer before connecting Wi-Fi. The mode never starts on implicit
    // power-on or lets a traffic-heavy action through the worker.
    tap_label("Find devices");tap_label("Desk lamp");tap_label("Pair");
    tap_label("Yes, pair");wait_label("Paired");
    tap_label("Disconnect");tap_label("Turn Bluetooth off");wait_label("Bluetooth off");
    expect(dl_radio_claim(DL_RADIO_WIFI), "Wi-Fi claims its station");
    dl_radio_station_joined(dl_radio_station_epoch());
    events_post(EVENT_WIFI);
    wait_label("Use paired BLE");
    save_png(directory/"bluetooth-wifi-entry.png");
    expect(!has_text(lv_screen_active(),"Find devices"), "While Wi-Fi is on, discovery remains exclusive");
    tap_label("Use paired BLE");wait_label("Paired devices");wait_label("Desk lamp");
    save_png(directory/"bluetooth-wifi-paired.png");
    tap_label("Desk lamp");
    expect(!has_text(lv_screen_active(),"Forget"), "A shared link cannot forget a bond");
    tap_label("Connect");wait_label("Encrypted / read-only");wait_label("Battery");
    expect(dl_radio_owner()==DL_RADIO_SHARED, "The Wi-Fi station and BLE reader share ownership");
    tap_label("Battery");tap_label("Battery Level");wait_label("87%");expect_text("Read");
    expect(!has_text(lv_screen_active(),"Live: off"), "A shared link shows manual reads only");
    save_png(directory/"bluetooth-wifi-value.png");
    dl_ble_snapshot(&link);
    dl_ble_request_t denied={};
    denied.action=DL_BT_WRITE;denied.link_id=link.link_id;denied.handle=link.value_handle;
    denied.length=1;denied.value[0]=0x01;
    expect(dl_ble_submit(&denied), "A stale or console request reaches the guard");
    wait_label("Paired BLE is read-only");wait_label("87%");
    dl_radio_station_lost();
    dl_radio_station_joined(dl_radio_station_epoch());
    events_post(EVENT_WIFI);
    wait_label("Wi-Fi changed / Bluetooth ended");wait_label("Use paired BLE");
    expect(dl_radio_owner()==DL_RADIO_WIFI, "Rejoin invalidates the BLE link and keeps Wi-Fi");
    tap_label("Use paired BLE");tap_label("Desk lamp");tap_label("Connect");
    wait_label("Encrypted / read-only");wait_label("Battery");
    denied.action=DL_BT_READ;
    expect(!dl_ble_submit(&denied), "A request from the old pairing session cannot read on its replacement");
    tap_label("Disconnect");wait_label("Use paired BLE");
    expect(dl_radio_owner()==DL_RADIO_WIFI, "Explicit BLE disconnect keeps Wi-Fi");
    dl_radio_release(DL_RADIO_WIFI);
    events_post(EVENT_WIFI);
    leave_program(73);
    std::puts("Bluetooth scan, connect, pairing, values, live updates, paired devices, phone link and paired Wi-Fi workflows passed.");
}
