// The simulator makes a fresh private Internal volume for each run.
void test_everyday_files_media()
{
    from_home(21);
    lv_area_t storage_detail;lv_obj_get_coords(wait_label("Device storage"),&storage_detail);
    tap(storage_detail.x1+8,(storage_detail.y1+storage_detail.y2)/2);tap_label("Find");fill_text("field");
    tap_label("Find");wait_label("field.txt");tap_label("Clear");wait_label("Find");leave_program(21);
    from_home(22);tap_label("Eject");wait_label("Wait for Safe to remove before taking out the card.");
    tap_label("Cancel");tap_label("SD Trash");wait_label("SD / Trash");leave_program(22);

    from_home(24);tap_label("Quick note");fill_text("Meeting at ten");
    tap_label("Save note");wait_label("Saved to Internal/Note-0001.txt");
    tap_label("Back");leave_program(24);
    from_home(24);tap_label("Quick note");fill_text("Second note");
    tap_label("Save note");wait_label("Saved to Internal/Note-0002.txt");leave_program(24);
    from_home(24);tap_label("Open file");tap_label("Internal");tap_label("Find");fill_text("Note-0001");
    tap_label("Find");tap_label("Note-0001.txt");wait_label("Meeting at ten");
    expect(lv_obj_get_width(lv_obj_get_parent(wait_label("Edit")))>=300,"A saved note has a full-width Edit action");
    leave_program(24);
    from_home(27);tap_label("Open file");tap_label("Internal");tap_label("Find");fill_text("field.txt");
    tap_label("Find");tap_label("field.txt");wait_label("Mismatch");
    wait_label("File SHA-256");wait_label("Expected SHA-256");
    expect(lv_color_eq(lv_obj_get_style_bg_color(lv_obj_get_parent(wait_label("Verify again")), LV_PART_MAIN),
                       lv_color_hex(KIT_ROYAL)), "Recheck is the primary action when an expected hash exists");
    leave_program(27);
    from_home(30);tap_label("Continue");wait_label("2 / 2");tap_label("2 / 2");
    fill_text("1");tap_label("Go");wait_label("1 / 2");
    tap_label("Mark page");wait_label("Unmark page");tap_label("More");tap_label("Bookmarks");
    lv_area_t bookmark;lv_obj_get_coords(lv_obj_get_parent(wait_label("Page 1")),&bookmark);
    tap(260,(bookmark.y1+bookmark.y2)/2);wait_label("Bookmarks");tap_label("Back");wait_label("Mark page");
    leave_program(30);

    from_home(31);tap_label("Completed");tap_label("Active");tap_label("New");tap_label("Tomorrow");tap_label("Today");
    tap_label("No date");wait_label("Due YYYY-MM-DD: -");tap_label("Cancel");
    tap_label("Find task");fill_text("unmatched");tap_label("Find");wait_label("No matching records");
    tap_label("Clear filter");wait_label("Find task");leave_program(31);
    from_home(32);tap_label("To pack");tap_label("Pack");wait_label("Everything packed");
    tap_label("All items");wait_label("Microphone");tap_label("Undo");wait_label("Pack");
    // Fill more than a screen and check that saving and packing keep the last row in view.
    for (int i=0;i<6;++i) {
        tap_label("New");form_field("Item: Tap to enter",("Cable "+std::to_string(i)).c_str());
        form_field("Kit: Tap to enter","Travel");tap_label("Save");wait_label("New");
    }
    auto packing_offset=[](){auto *list=find_rows(lv_screen_active());return list?lv_obj_get_scroll_y(list):0;};
    expect(packing_offset()>0,"Appending an item scrolls the packing list to it");
    tap_label("Cable 5");tap_label("Pack item");wait_label("New");
    expect(packing_offset()>0,"Packing an item keeps the list at the same end");
    tap_label("Choose kit");tap_label("Travel");tap_label("To pack");
    expect(seek_label("Cable 5")==nullptr,"Packed item leaves the filtered list");
    tap_label("Cable 4");tap_label("Pack item");wait_label("All items");tap_label("Clear filter");wait_label("Choose kit");
    leave_program(32);
    from_home(33);tap_label("Tea");tap_label("Repeat purchase");wait_label("Purchase: Tea");
    tap_label("Choose");tap(26,20);wait_label("Purchase: Tea");
    tap_label("Choose");tap_label("Meals");wait_label("Category: Meals");
    form_field("Amount: 3.25","2.00");tap_label("Save");tap_label("Category");tap_label("Meals");
    tap_label("Totals");wait_label("Totals / Meals\n\nUSD  10.00\n");tap_label("Back");
    tap_label("Clear filter");tap_label("Totals");wait_label("Totals / All categories\n\nUSD  10.00\n");
    leave_program(33);

    from_home(52);wait_label("sample.wav");wait_label("0:00 / 0:01");leave_program(52);
    from_home(53);
    expect(lv_obj_get_width(lv_obj_get_parent(wait_label("Tap tempo")))>=148,"Tap tempo has a wide repeat target");
    tap_label("Step 5");tap_label("+1 BPM");wait_label("121 BPM");tap_label("-1 BPM");
    tap_label("Step 1");wait_label("+5 BPM");leave_program(53);

    const char *root=nullptr;
    expect(files_access_begin(0,0,&root),"Internal media fixture access");
    const auto volume=std::filesystem::path(root);files_access_end(0);
    std::filesystem::path bitmap;
    for(const auto &entry:std::filesystem::directory_iterator(volume))
        if(entry.path().extension()==".BMP"){bitmap=entry.path();break;}
    expect(!bitmap.empty(),"Missing exported simulator bitmap");
    for(const char *name:{"frame-1.bmp","frame-2.bmp"})std::filesystem::copy_file(bitmap,volume/"Studio"/name);
    from_home(58);tap_label("Browse");tap_label("Internal");tap_label("[+] Studio");tap_label("frame-1.bmp");
    wait_label("frame-1.bmp   16x16");tap_label("Zoom");wait_label("frame-1.bmp   16x16");tap_label("Fit");
    wait_label("1x / 0 deg / fit");tap_label("Next file");wait_label("frame-2.bmp   16x16");
    tap_label("Previous");wait_label("frame-1.bmp   16x16");leave_program(58);
    from_home(59);
    lv_area_t export_key,paint_status;
    lv_obj_get_coords(lv_obj_get_parent(wait_label("Export BMP")),&export_key);
    lv_obj_get_coords(wait_label("Draw or tap a color / draft saved locally"),&paint_status);
    expect(paint_status.y1>export_key.y2,"Paint status has its own row below the tools");
    // Start two new strokes on empty cells in the top row of the earlier art fixture.
    tap(25,54);tap(33,54);tap_label("Undo");tap_label("Undo");
    tap_label("Redo");wait_label("Stroke restored");tap_label("Redo");leave_program(59);
    std::puts("Storage search, quick notes, automatic digest, page jumps, organizer shortcuts, media resume, sibling browsing and paint history passed.");
}
