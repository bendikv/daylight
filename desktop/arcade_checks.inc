// Exercise the physical circle, through LVGL, with real display and touch scaling.
static void test_arcade(const std::filesystem::path &directory)
{
    const auto page = [] { return arcade_inspect(nullptr,nullptr,nullptr); };
    const auto clock_ms = [] { unsigned ms; arcade_inspect(nullptr,&ms,nullptr); return ms; };
    const auto frames = [](int n) { for (int i=0;i<n;++i) step(40); };
    const auto hit = [&](int x,int y) {
        round_touch(x,y,true); frames(1); round_touch(x,y,false); frames(2);
    };
    const auto shot = [&](const std::string &name) {
        lv_refr_now(nullptr);
        save_round_preview(directory/("game-"+name+".png"));
    };
    const auto open = [&](int i) {
        int x=34+(i%5)*63, y=87+(i/5)*84;
        hit(VIEW_X+x*9/10,VIEW_Y+y*9/10);
        int selected;
        auto state=arcade_inspect(&selected,nullptr,nullptr);
        expect(selected==i && (state==ARCADE_GUIDE || state==ARCADE_PAUSE), "Game tile opens its own game");
    };
    const auto pause_button = [&](bool native) {
        if (native) hit(180,22);
        else hit(299,87);
        expect(page()==ARCADE_PAUSE && !arcade_round_frame(), "Pause restores system controls");
        unsigned before=clock_ms();
        frames(12);
        expect(clock_ms()==before, "Pause freezes the game");
    };
    const auto leave = [&] {
        hit(120,316);
        expect(page()==ARCADE_OFF && home_launcher_page()==1, "Back goes to the game shelf");
    };
    // Export unscaled, masked panel frames in the same order as the Games page.
    constexpr int gap=18, pitch=FACE+gap, width=5*pitch+gap, height=2*pitch+gap;
    std::vector<uint16_t> gallery(width*height,0);
    const auto collect = [&](int i) {
        const auto *frame=panel_pixels();
        const int left=gap+i%5*pitch, top=gap+i/5*pitch;
        for(int y=0;y<FACE;y++)
            std::copy_n(frame+y*FACE,FACE,gallery.data()+(top+y)*width+left);
    };
    shot("00-games");
    vs_simulate_peer(true);
    for(int i : {2,0,4,5,6,7,8,9}) {
        open(i);
        hit(180,209);
        frames(12);
        expect(page()==ARCADE_PAIR, "Open Versus on the Games guide");
        if(i==2)shot("versus");
        if(i==0)shot("versus-long-name");
        if(i==4)shot("versus-unnamed");
        hit(236,257);
        frames(14);
        if(i==2) {
            shot("countdown");
            arcade_pause();  // interrupt before the native round frame starts
            frames(80);
            expect(page()==ARCADE_PAUSE && !arcade_round_frame(), "Interruption holds the countdown start");
            hit(236,257);
        }
        frames(84);
        expect(page()==ARCADE_PLAY && clock_ms()>0, "Two ready players start a round");
        shot("versus-"+std::to_string(i));
        pause_button(i<4);
        hit(236,257);
        frames(4);
        expect(page()==ARCADE_PLAY,"Versus resumes");
        pause_button(i<4);
        hit(86,257);
        expect(page()==ARCADE_GUIDE,"Leave frees just the match");
        leave();
    }
    vs_simulate_peer(false);
    for (int i=0;i<10;++i) {
        std::string num = std::to_string(i+1);
        open(i);
        expect(page()==ARCADE_GUIDE, "Show instructions on first launch");
        shot("guide-"+num);
        if (i<4) {
            hit(99,258);
            expect(arcade_round_frame() && page()==ARCADE_PLAY, "Free play fills the circle");
            frames(3);
            shot("free-"+num);
            if (!i) {
                auto before = arcade_round_frame()[223*360+105];
                const auto old_volume=cat_volume();
                cat_set_volume(CAT_QUIET);
                hit(105,223); frames(6);
                int16_t sound[441]{};
                expect(fidget_pending() && fidget_pcm(sound,441,true,0)>0,"Bubble Pop plays the tactile pop");
                cat_set_volume(old_volume);
                expect(arcade_round_frame()[223*360+105]!=before, "Physical bubble touch pops a bubble");
                hit(189,116);
            } else {
                int x=i==1 ? 122 : 180, y=i==1 ? 150 : 180;
                round_touch(x,y,true); frames(1);
                for (int k=1;k<=8;k++) { round_touch(x-9*k,y+3*k,true); frames(1); }
                frames(3);
                shot("held-"+num);
                if (i==1) collect(i);
                round_touch(x-72,y+24,false); frames(2);
            }
            shot("touch-"+num);
            if (i==0 || i==2) collect(i);
            if (!i) {
                round_touch(5,181,true); frames(2);
                for (int x=15;x<=145;x+=10) { round_touch(x,181,true); frames(1); }
                round_touch(145,181,false); frames(3);
                expect(page()==ARCADE_PLAY,"The entire left edge belongs to the game");
            }
            pause_button(true);
            hit(91,257);
            expect(page()==ARCADE_GUIDE, "New game offers the choice of modes");
        }
        hit(238,257);
        expect(page()==ARCADE_PLAY && (arcade_round_frame()!=nullptr)==(i<4), "Start a scored round");
        frames(4);
        if (i==1) {
            round_touch(126,151,true); frames(1);
            round_touch(58,137,true); frames(2);
            round_touch(58,137,false); frames(2);
            unsigned points;
            arcade_inspect(nullptr,nullptr,&points);
            expect(points>0, "A pulled eye caught the first star");
        }
        if (i==5 || i==6) { tap(136,135); frames(9); }
        if (i==7) { tap(282,202); frames(3); }
        if (i==8) { drag(91,160,138); frames(4); }
        if (i==9) { drag(26,75,113); frames(3); }
        shot("play-"+num);
        if (i>=3) collect(i);
        pause_button(i<4);
        if (i==1) {
            shot("pause");
            unsigned at_pause[ARCADE_COUNT]={};
            expect(settings_read("dl_arcade","records_v1",at_pause,sizeof(at_pause)) && at_pause[1]>0,
                   "Pause queues a new record before Restart is available");
        }
        unsigned before=clock_ms();
        leave();
        open(i);
        expect(page()==ARCADE_PAUSE && before==clock_ms(),"Game resumes on the same tick");
        hit(235,257);
        expect(page()==ARCADE_PLAY && clock_ms()>before, "Resume advances time");
        if (!i) {
            model.view.alarm_ringing=true;
            ui_render(&model.view);
            expect(page()==ARCADE_PAUSE && !arcade_round_frame(), "Alarm interrupts the full-screen circle");
            model.view.alarm_ringing=false;
            ui_render(&model.view);
        } else pause_button(i<4);
        leave();
    }
    write_png(directory/"games.png",gallery.data(),width,height);
    shot("return");
    unsigned scores[ARCADE_COUNT]={};
    expect(settings_read("dl_arcade","records_v1",scores,sizeof(scores)) && scores[1]>0,
           "Star Wink best survives leaving the game");
    open(0);
    hit(235,257);
    for (int i=0;i<300 && page()==ARCADE_PLAY;i++) step(40);
    expect(page()==ARCADE_RESULT && !arcade_round_frame(),"Three missed waves reach results");
    frames(12);
    shot("result");
    hit(235,257);
    expect(page()==ARCADE_PLAY && arcade_round_frame() && clock_ms()<250,"Again starts a fresh challenge");
    pause_button(true);
    leave();
    std::puts("EMO-Dot arcade passed: ten playable games, four round free modes, alarm interruption, pause and resume.");
}
