// The CoreS3 touchscreen and framebuffer share 320x240 coordinates. Drive
// LVGL in that space, including the boundaries between controls and play.
static void game_frames(int n)
{
    while (n-->0) step(33);
}
static void game_hit(int x,int y)
{
    touch(x,y,true); game_frames(1);
    touch(x,y,false); game_frames(2);
}
static void game_state(arcade_page_t expected,int slot,const char *message)
{
    int which;
    auto state=arcade_inspect(&which,nullptr,nullptr);
    expect(which==slot && state==expected && !arcade_round_frame(),message);
}
static void test_arcade(const std::filesystem::path &directory)
{
    const auto hit=game_hit;
    const auto shot=[&](const std::string &id) { lv_refr_now(nullptr); save_png(directory/("game-"+id+".png")); };
    const auto open=[](int i) { game_hit(34+(i%5)*63,87+(i/5)*84); };
    const auto leave=[] {
        game_hit(35,33);
        expect(arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_OFF && home_launcher_page()==1,
               "Leave returns directly to Games");
    };
    const auto clock_ms=[] { unsigned ms; arcade_inspect(nullptr,&ms,nullptr); return ms; };
    shot("page");
    vs_simulate_peer(true);
    for (int i : {2,0,4,5,6,7,8,9}) {
        open(i);
        hit(160,151);
        game_frames(14);
        game_state(ARCADE_PAIR,i,"Two-player discovery on a rectangular display");
        if (i==2) shot("versus");
        hit(222,206);
        game_frames(18);
        if(i==2) {
            arcade_pause();
            game_frames(100);
            game_state(ARCADE_PAUSE,i,"Interrupted countdown stays paused");
            hit(222,206);
        }
        game_frames(104);
        game_state(ARCADE_PLAY,i,"Two ready players enter play");
        shot("versus-"+std::to_string(i));
        hit(296,20);
        game_state(ARCADE_PAUSE,i,"Pause match");
        hit(222,206);
        game_frames(7);
        game_state(ARCADE_PLAY,i,"Resume match");
        hit(296,20);
        hit(58,206);
        game_state(ARCADE_GUIDE,i,"Leave match releases the radio");
        leave();
    }
    vs_simulate_peer(false);
    for (int i=0;i<ARCADE_COUNT;++i) {
        auto id=std::to_string(i+1);
        open(i);
        game_state(ARCADE_GUIDE,i,"All ten covers open");
        shot("guide-"+id);
        if (i<4) {
            hit(76,205);
            game_frames(3);
            game_state(ARCADE_PLAY,i,"Free play on the square field");
            if (!i) {
                auto before=pixels[149*320+110];
                const auto old_volume=cat_volume();
                cat_set_volume(CAT_QUIET);
                hit(110,149);
                game_frames(7);
                int16_t sound[441]{};
                expect(fidget_pending() && fidget_pcm(sound,441,true,0)>0,"Bubble Pop plays the tactile pop");
                cat_set_volume(old_volume);
                expect(pixels[149*320+110]!=before,"Bubble pops at the physical touch point");
                hit(20,24);
                expect(home_launcher_page()==1,"Side Back goes to Games");
                open(i);
                game_state(ARCADE_PAUSE,i,"Free play is preserved");
                hit(222,206);
            } else {
                touch(i==1?121:160,i==1?100:120,true); game_frames(1);
                touch(76,129,true); game_frames(2);
                shot("held-"+id);
                touch(76,129,false); game_frames(2);
            }
            shot("free-"+id);
            hit(300,24);
            game_state(ARCADE_PAUSE,i,"Pause free play");
            hit(63,205);
            game_state(ARCADE_GUIDE,i,"New game returns to mode choice");
        }
        hit(225,205);
        game_state(ARCADE_PLAY,i,"Scored round");
        game_frames(4);
        if (i==1) {
            touch(124,101,true); game_frames(1);
            touch(79,91,true); game_frames(2);
            touch(79,91,false); game_frames(2);
            unsigned points;
            arcade_inspect(nullptr,nullptr,&points);
            expect(points>0,"Eye drag reaches its star at the mapped coordinates");
        }
        if (i==5 || i==6) { hit(136,135); game_frames(9); }
        if (i==7) hit(282,202);
        if (i==8) drag(91,160,138);
        if (i==9) drag(26,75,113);
        shot("play-"+id);
        if (i==2) hit(50,264); // Back on the physical strip
        else hit(297,21);
        game_state(ARCADE_PAUSE,i,"Pause game");
        unsigned before=clock_ms();
        game_frames(10);
        leave();
        open(i);
        game_state(ARCADE_PAUSE,i,"Reopen paused run");
        expect(before==clock_ms(),"Time stopped during pause");
        hit(222,206);
        game_state(ARCADE_PLAY,i,"Resume");
        expect(clock_ms()>before,"Time advances after resume");
        if (!i) {
            model.view.alarm_ringing=true; ui_render(&model.view);
            game_state(ARCADE_PAUSE,i,"Alarm interrupts play");
            model.view.alarm_ringing=false; ui_render(&model.view);
        } else hit(297,21);
        leave();
    }
    unsigned scores[ARCADE_COUNT]{};
    expect(settings_read("dl_arcade","records_v1",scores,sizeof(scores)) && scores[1]>0,
           "Star Wink high score survives exit");
    open(0); hit(222,206);
    for (int n=0;n<400 && arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_PLAY;++n) step(33);
    game_state(ARCADE_RESULT,0,"End of the bubble challenge");
    game_frames(16);
    hit(222,206);
    game_state(ARCADE_PLAY,0,"Restart challenge");
    hit(297,21); leave();
    std::puts("CoreS3 Games passed: ten covers, eight simulated matches, four free modes and ten challenges.");
}

static void test_fidgets(const std::filesystem::path &directory)
{
    const auto hit=game_hit;
    const auto frames=game_frames;
    const auto move=[](int x,int y) { touch(x,y,true); game_frames(1); };
    const auto end=[](int x,int y) { touch(x,y,false); game_frames(1); };
    unsigned before[ARCADE_COUNT]{},after[ARCADE_COUNT]{};
    settings_read("dl_arcade","records_v1",before,sizeof(before));
    // The desktop suite has no continuous audio callback. Drain the
    // invalidated Bubble Pop session before checking the first new sound.
    int16_t old_audio[441]{};
    expect(!fidget_pcm(old_audio,441,true,0),"Leaving Bubble Pop cancels outstanding sound");
    save_png(directory/"fidget-page.png");
    const auto original=cat_look_current();
    const cat_look_t custom={6,1,5,2,8,1,1,11};
    for (int i=0;i<FIDGET_COUNT;++i) {
        if (i==1) expect(cat_look_commit(&custom),"Save a custom orbit cat");
        if (i==FIDGET_ORIGINAL) {
            drag(260,60,120);
            expect(home_launcher_page()==3,"Swipe to more Anti-stress toys");
            lv_refr_now(nullptr);
            save_png(directory/"fidget-page-2.png");
        }
        const bool first=i<FIDGET_ORIGINAL;
        const int local=first?i:i-FIDGET_ORIGINAL,cols=first?3:4;
        const int tx=first?57+local%cols*103:44+local%cols*77,ty=87+local/cols*81;
        hit(tx,ty);
        game_state(ARCADE_PLAY,ARCADE_COUNT+i,"Start Anti-stress with one touch");
        lv_refr_now(nullptr);
        const auto initial=pixels;
        switch (i) {
        case 0: {
            auto volume=cat_volume();
            cat_set_volume(CAT_QUIET_OFF);
            hit(160,120);
            expect(!fidget_pending(),"Off mutes the strings");
            cat_set_volume(CAT_QUIET);
            for(int x=50;x<250;x+=22) move(x,116);
            expect(fidget_pending(),"Quiet allows plucks");
            cat_set_volume(volume);
            break;
        }
        case 1: {
            auto volume=cat_volume();
            cat_set_volume(CAT_QUIET);
            hit(65,210);
            expect(fidget_pending(),"A jump can start in the corner outside the circular mask");
            cat_set_volume(volume);
            frames(33); hit(160,130); frames(7);
            break;
        }
        case 2: for (int y=72;y<=164;y+=8) move(160,y); break;
        case 3: move(160,120); move(130,99); move(99,78); end(99,78); frames(2); break;
        case 4: hit(75,149); frames(9); hit(177,207); frames(9); hit(177,91); frames(3); break;
        case 5: move(245,120); frames(19); break;
        case 6: hit(160,55); frames(5); break;
        case 7: move(112,154); move(59,142); frames(2); break;
        case 8: hit(160,64); frames(8); break;
        case 9: for (int j=0;j<6;++j) hit(160,120); frames(6); break;
        case 10: hit(170,158); frames(11); hit(170,158); frames(12); break;
        case 11: hit(160,125); hit(102,178);
            frames(18);
            expect(lv_display_get_inactive_time(nullptr)<90,"An active Flip Timer holds off auto-dim");
            break;
        case 12: for (int j=0;j<6;++j) hit(160,118); frames(32); break;
        case 13: move(124,101); move(84,62); frames(3); break;
        }
        lv_refr_now(nullptr);
        expect(pixels!=initial,"Playfield changes in response to touch");
        save_png(directory/("fidget-"+std::to_string(i+1)+".png"));
        if (i==1) {
            check_orbit_frame();
            expect(cat_look_commit(&original),"Restore the simulator cat");
        }
        if (pressed) { move(300,210); end(300,210); }
        game_state(ARCADE_PLAY,ARCADE_COUNT+i,"Drag from play never switches toys");
        if (!i) {
            expect(fidget_pending(),"A strum queued sound before holding the center bezel");
            int16_t samples[441]{};
            expect(fidget_pcm(samples,441,true,0)==441 && fidget_pending(),"Strings have active and queued notes");
            touch(160,264,true); frames(45);
            game_state(ARCADE_PAUSE,ARCADE_COUNT,"Hold to talk suspends Strings");
            // The audio consumer drops cancelled notes on the next block.
            expect(!fidget_pcm(samples,441,false,0) && !fidget_pending(),"Hold to talk silences toy audio");
            // Slide off the center circle to cancel without launching an app.
            move(204,264); end(204,264); frames(6);
            game_state(ARCADE_PAUSE,ARCADE_COUNT,"Cancelled voice hold leaves Strings paused");
            hit(220,206);
            game_state(ARCADE_PLAY,ARCADE_COUNT,"Resume after voice input");
        }
        hit(300,24);
        game_state(ARCADE_PAUSE,ARCADE_COUNT+i,"Help opens and suspends the toy");
        save_png(directory/("fidget-help-"+std::to_string(i+1)+".png"));
        hit(220,206);
        game_state(ARCADE_PLAY,ARCADE_COUNT+i,"Resume the toy");
        move(20,210); move(122,201); end(122,201);
        game_state(ARCADE_PLAY,ARCADE_COUNT+i,"Cancel a side button by sliding off it");
        lv_refr_now(nullptr);
        const int sample=194*320+300;
        const auto idle=pixels[sample];
        move(300,210); lv_refr_now(nullptr);
        expect(pixels[sample]!=idle,"Next arrow shows a pressed state");
        arcade_cancel(); end(300,210); lv_refr_now(nullptr);
        expect(pixels[sample]==idle,"Interrupt clears the pressed state");
        game_state(ARCADE_PLAY,ARCADE_COUNT+i,"Interrupted press cannot change toys");
        hit(20,210);
        game_state(ARCADE_PLAY,ARCADE_COUNT+(i+FIDGET_COUNT-1)%FIDGET_COUNT,"Previous toy");
        hit(300,210);
        game_state(ARCADE_PLAY,ARCADE_COUNT+i,"Next toy");
        if (i==9) {
            frames(28);
            hit(160,27); hit(160,27);
            move(106,106); move(106,61); move(135,81);
            move(160,77); move(183,81); move(209,61); end(209,107); frames(10);
            lv_refr_now(nullptr);
            const auto drawn=pixels[82*320+106];
            expect((drawn&0x07ff)>0x06f0,"The trace follows the fingertip in cyan");
            save_png(directory/"fidget-ink.png");
        }
        hit(20,24);
        expect(arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_OFF && home_launcher_page()==(first?2u:3u),
               "Exit to Anti-stress");
        int16_t block[441];
        expect(!fidget_pcm(block,441,true,0) && !fidget_pending(),"Exit stops queued toy sounds");
    }
    settings_read("dl_arcade","records_v1",after,sizeof(after));
    expect(!std::memcmp(before,after,sizeof(before)),"Toys leave game records unchanged");
    std::puts("CoreS3 Anti-stress passed: fourteen tiles, exit, help, switch and drag ownership.");
}
