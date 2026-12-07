// Pointer-level regression for the four routes out of an edited Home tile.
void launcher_workflows(const std::filesystem::path &directory)
{
    auto stroke=[](int x0,int y0,int x1,int y1) {
        move_finger(x0,y0,3);
        for(int i=1;i<=8;i++)move_finger(x0+(x1-x0)*i/8,y0+(y1-y0)*i/8,2);
        lift_finger(x1,y1);step(60);
    };
    auto settle=[]{for(int i=0;i<24;i++)step(15);};
    auto shows=[](const char *text){return has_text(lv_screen_active(),text);};
    // Editing starts on the page after the last page of tiles.
    auto edit_home=[&]{
        for(int i=0;i<13 && !shows("Edit Home");i++){stroke(216,67,43,66);settle();}
        tap_label("Edit Home");
    };
    expect(!shows("<") && !shows("Edit"),"Home's bottom line carries only the page dots");
    // A touch on a dimmed display only wakes it: no page turns and nothing opens.
    unsigned wakes=ui_touch_wakes();
    ui_touch_set_asleep(true);
    stroke(216,67,43,66);settle();
    expect(shows("LOCAL TIME") && !shows("Open tasks") && ui_touch_wakes()==wakes+1,"A swipe on a dimmed display only wakes it");
    ui_touch_set_asleep(true);
    tap(60,20);
    expect(!shows("Switch app") && ui_touch_wakes()==wakes+2,"A tap on a dimmed display only wakes it");
    tap(60,20);expect_text("Switch app");
    expect(ui_touch_wakes()==wakes+2,"The next tap acts as usual");
    tap(27,20);expect_text("LOCAL TIME");
    // The page follows a held finger. Reveal the next page without letting go.
    expect_text("LOCAL TIME");move_finger(230,100,2);
    for(int x=220;x>=150;x-=10)move_finger(x,100);
    expect(shows("LOCAL TIME") && shows("Open tasks"),"Both pages are on screen during a held swipe");
    save_png(directory/"home-swipe-follow.png");
    // Reverse past the starting point: the last page appears from the other side.
    for(int x=160;x<=270;x+=10)move_finger(x,100);
    expect(shows("LOCAL TIME") && shows("Edit Home") && !shows("Open tasks"),"Reversing reveals the previous page");
    save_png(directory/"home-swipe-reverse.png");
    // Come back near the start and release: Home stays where it was.
    for(int x=262;x>=238;x-=8)move_finger(x,100,3);
    move_finger(238,100,14);lift_finger(238,100);settle();
    expect(shows("LOCAL TIME") && !shows("Edit Home") && !shows("Set time"),"A returned stroke leaves the page and opens nothing");
    // A slow drag past the commit distance finishes on release.
    move_finger(230,100,2);
    for(int x=222;x>=150;x-=8)move_finger(x,100,4);
    move_finger(150,100,14);lift_finger(150,100);settle();
    expect(shows("Open tasks") && !shows("LOCAL TIME"),"Releasing past the commit distance finishes the turn");
    // A short quick flick turns the page as well, and a tile tap still opens its app.
    move_finger(120,100,1);move_finger(134,100,1);move_finger(150,100,1);move_finger(166,100,1);
    lift_finger(166,100);settle();
    expect(shows("LOCAL TIME") && !shows("Open tasks"),"A flick turns the page");
    // The line of dots is not a button, and a touch during a glide takes hold of the page.
    tap(190,227);tap(34,227);tap(268,227);settle();
    expect(shows("LOCAL TIME") && !shows("Open tasks") && !shows("Edit page 1 / 3"),"Touching the dots does nothing");
    move_finger(200,100,1);move_finger(184,100,1);move_finger(168,100,1);move_finger(152,100,1);
    touch(152,100,false);step(15);move_finger(40,100,1);move_finger(60,100,1);
    expect(shows("Open tasks") && shows("LOCAL TIME"),"A touch during the glide holds both pages");
    for(int x=80;x<=300;x+=20)move_finger(x,100,2);
    move_finger(300,100,14);lift_finger(300,100);settle();
    expect(shows("LOCAL TIME") && !shows("Open tasks"),"A held glide can be dragged back");
    stroke(210,90,44,89);
    expect_text("Open tasks");expect_text("Packing");
    expect(!has_text(lv_screen_active(),"Set time"),"Swipe must not open the clock underneath");
    settle();save_png(directory/"home-widgets.png");
    stroke(216,67,43,66);expect_text("Battery");expect_text("Speaker volume");
    settle();save_png(directory/"home-device-widgets.png");
    stroke(43,66,216,67);expect_text("Open tasks");
    stroke(42,64,232,68);expect_text("LOCAL TIME");
    // One stroke to the right of the first page is the last page: Edit Home and Settings.
    stroke(42,64,232,68);settle();expect_text("Edit Home");expect_text("Settings");
    expect(!shows("LOCAL TIME"),"The last page has no tiles");
    save_png(directory/"home-last-page.png");
    tap_label("Edit Home");expect_text("Edit page 1 / 3");tap_label("Cancel");expect_text("LOCAL TIME");
    stroke(42,64,232,68);settle();tap_label("Settings");expect_text("Auto-dim display");
    press_system_key();press_system_key();expect_text("LOCAL TIME");
    // Coming from the other side, the editor opens the page of tiles seen last.
    stroke(140,85,54,88);edit_home();expect_text("Edit page 3 / 3");tap_label("<");expect_text("Edit page 2 / 3");
    stroke(70,94,228,95);tap_label("Save");
    lv_obj_t *packing=wait_label("Packing");lv_area_t bounds;lv_obj_get_coords(packing,&bounds);
    expect(bounds.x1<150,"Dragged widget is in the left column");
    edit_home();tap_label("<");tap_label("Packing");tap_label("Hide");tap_label("Cancel");
    expect_text("Speaker volume");stroke(43,66,216,67);settle();expect_text("Packing");
    edit_home();tap_label("<");save_png(directory/"home-editor.png");
    tap(75,168);tap_label("Add app");tap_label("Calculators");tap_label("Calculator");tap_label("Save");
    expect_text("Calculator");
    expect(icons_drawn_true(lv_screen_active())>=4,"Home shows widget icons and the double-size app icon");
    tap_label("Calculator");expect_text("History");
    press_system_key();press_system_key();expect_text("LOCAL TIME");
    stroke(210,90,44,89);edit_home();tap_label("<");tap_label("Calculator");tap_label("Hide");
    stroke(70,94,228,95);tap_label("Save");
    expect(!has_text(lv_screen_active(),"Calculator"),"Saved hide removes the shortcut");
    stroke(42,64,232,68);expect_text("LOCAL TIME");
    char summary[128];
    move_finger(315,214,3);
    expect(!home_launcher_check(summary,sizeof(summary)),"Home check yields to a finger already on screen");
    lift_finger(315,214);expect_text("LOCAL TIME");
    expect(home_launcher_check(summary,sizeof(summary)),summary);
    step(80);expect_text("LOCAL TIME");expect_text("Focus timer");
    std::puts("Home swipes in both directions, drag reorder, tile launch, save/cancel and ten widget layouts passed.");
}
