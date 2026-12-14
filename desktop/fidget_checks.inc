// Exercise native coordinates, including the narrow strip below the old
// rectangular viewport. Use the same LVGL paths as physical pointer input.
static void test_fidgets(const std::filesystem::path &directory)
{
    const auto frames=[](int n) { while (n-->0) step(30); };
    const auto touch_at=[&](int x,int y,bool down) { round_touch(x,y,down); frames(1); };
    const auto hit=[&](int x,int y) { touch_at(x,y,true); touch_at(x,y,false); };
    const auto playing=[](int slot) {
        int selected=-1;
        return arcade_inspect(&selected,nullptr,nullptr)==ARCADE_PLAY &&
            arcade_round_frame() && selected==ARCADE_COUNT+slot;
    };
    const auto left=[] {
        return arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_OFF && home_launcher_page()==2;
    };
    const auto shot=[&](const std::string &name) {
        lv_refr_now(nullptr);
        save_round_preview(directory/("fidget-"+name+".png"));
    };
    constexpr int gap=16, pitch=FACE+gap, w=3*pitch+gap, h=2*pitch+gap;
    std::vector<uint16_t> gallery(w*h,0);
    unsigned before[ARCADE_COUNT]{},after[ARCADE_COUNT]{};
    settings_read("dl_arcade","records_v1",before,sizeof(before));
    shot("page");
    const auto original=cat_look_current();
    const cat_look_t custom={3,2,0,7,16,2,1,1};
    for (int i=0;i<FIDGET_COUNT;++i) {
        if (i==1) expect(cat_look_commit(&custom),"Save a custom orbit cat");
        hit(VIEW_X+(57+i%3*103)*9/10,VIEW_Y+(87+i/3*81)*9/10);
        expect(playing(i),"Each Anti-stress tile opens the right native frame directly");
        const auto *pixels=arcade_round_frame();
        std::vector<uint16_t> initial(pixels,pixels+FACE*FACE);
        switch (i) {
        case 0: {
            auto volume=cat_volume();
            cat_set_volume(CAT_QUIET_OFF);
            hit(180,180);
            expect(!fidget_pending(),"Sound off suppresses plucks");
            cat_set_volume(CAT_QUIET);
            hit(180,180);
            expect(fidget_pending(),"Quiet allows plucks");
            cat_set_volume(volume);
            touch_at(47,184,true);
            for(int x=78;x<=259;x+=30) touch_at(x,184,true);
            break;
        }
        case 1:
            hit(180,180); frames(37);
            hit(180,180); frames(7);
            break;
        case 2:
            touch_at(180,122,true);
            for(int y=132;y<=232;y+=10) touch_at(180,y,true);
            break;
        case 3:
            touch_at(180,180,true); touch_at(135,148,true);
            touch_at(96,118,true); touch_at(96,118,false); frames(1);
            break;
        case 4:
            hit(93,149); frames(9); hit(160,265); frames(9); hit(227,149); frames(2);
            break;
        case 5:
            touch_at(320,180,true); frames(20);
            break;
        }
        expect(!std::equal(initial.begin(),initial.end(),arcade_round_frame()),"Fidget reacts to input");
        shot(std::to_string(i+1));
        if (i==1) {
            check_orbit_frame();
            expect(cat_look_commit(&original),"Restore the simulator cat");
        }
        const auto *panel=panel_pixels();
        for (int y=0;y<FACE;++y)
            std::copy_n(panel+y*FACE,FACE,gallery.data()+(gap+i/3*pitch+y)*w+gap+i%3*pitch);
        // A gesture from the play area passing over the bar must never exit.
        if (pressed) { touch_at(180,344,true); touch_at(180,344,false); }
        expect(playing(i),"Only a bar gesture can leave the toy");
        arcade_pause();
        expect(!arcade_round_frame() && arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_PAUSE,
               "Interruptions yield the whole screen");
        shot("pause-"+std::to_string(i+1));
        hit(235,257);
        expect(playing(i),"Resume from interruption");
        if (i==0) {
            touch_at(180,344,true); touch_at(180,265,true); touch_at(180,265,false);
            expect(playing(0),"Slide away to cancel");
            touch_at(180,344,true); touch_at(231,337,true); touch_at(231,337,false);
            expect(playing(5),"Previous wraps to last");
            touch_at(180,344,true); touch_at(129,337,true); touch_at(129,337,false);
            expect(playing(0),"Next wraps to first");
        }
        hit(180,345);
        expect(left(),"Tap on bottom bar returns to Anti-stress");
        int16_t block[441];
        expect(fidget_pcm(block,441,true,0)==0 && !fidget_pending(),"Exit cancels queued sound");
    }
    settings_read("dl_arcade","records_v1",after,sizeof(after));
    expect(!std::memcmp(before,after,sizeof(before)),"Fidgets never change arcade records");
    write_png(directory/"fidgets.png",gallery.data(),w,h);
    std::puts("EMO-Dot Anti-stress passed: six toys, native touch, interrupts, switching, exit and records.");
}
