// Settings > Cat > Appearance. Keep all interaction on the same touch
    // path as the device and check the actual settings record on each save.
    {
        auto appearance=[] { tap(150,178); };
        auto done=[] { tap(275,20); };
        auto choose=[&](int row,int col,int y) {
            tap(218,105+52*row);
            tap(168+59*col,y);
            done();
        };
        auto original=cat_look_current();
        auto invalid=original;
        invalid.eyes=255;
        expect(!cat_look_valid(&invalid) && !cat_look_commit(&invalid), "Reject a bad appearance before saving");
        appearance();
        tap(278,61);
        tap(209,105);
        tap(285,66);
        save_png(directory / "cat-outfits.png");
        save_round_preview(directory / "round-cat-outfits.png");
        done();
        tap(52,156);
        tap(215,158);
        touch(275,18,true);
        touch(132,18,true);
        touch(132,18,false);
        step(40);
        tap(38,18);
        auto after=cat_look_current();
        expect(!std::memcmp(&original,&after,sizeof(after)), "Cancel leaves the entire cat unchanged");
        appearance();
        choose(0,0,164); // peach
        choose(1,1,72);  // tabby
        choose(2,2,110); // cocoa
        save_png(directory / "cat-fur.png");
        tap(119,60);
        choose(0,1,200); // gem
        choose(1,1,73);  // coral
        choose(2,1,90);  // blush
        save_png(directory / "cat-face.png");
        tap(193,60);
        choose(0,1,72);  // crown
        choose(1,2,90);  // bow tie
        choose(2,2,210); // royal
        save_png(directory / "cat-studio.png");
        save_round_preview(directory / "round-cat-studio.png");
        done();
        cat_look_t stored{};
        expect(settings_read("dl_cat","look_v1",&stored,sizeof(stored)) && stored.fur==6 &&
               stored.pattern==1 && stored.ink==5 && stored.eyes==7 && stored.ears==9 &&
               stored.item==1 && stored.bib==2 && stored.trim==11, "All nine style choices saved as one record");
        expect(cat_field("look")=="060105070902010b", "Style record matches device status");
        for (int i=0;i<CAT_POSES;++i) {
            cat_sprite_t sprite{};
            cat_look_sprite(&sprite,static_cast<cat_pose_t>(i),&stored);
            for(auto &row:sprite.cells) for(auto v:row)
                if (v>=18) throw std::runtime_error("Cat sprite exceeds palette");
        }
        appearance();
        tap(210,104);
        tap(169,66);
        expect(cat_look_back(), "Back cancels just the open picker");
        done();
        after=cat_look_current();
        expect(!std::memcmp(&after,&stored,sizeof(after)), "Back preserved the saved coat");
        auto gear=[&] { appearance(); tap(193,60); };
        auto expect_saved=[&](cat_look_t wanted,const char *why) {
            cat_look_t disk{}, live=cat_look_current();
            expect(settings_read("dl_cat","look_v1",&disk,sizeof(disk)) &&
                   !std::memcmp(&wanted,&disk,sizeof(disk)) && !std::memcmp(&wanted,&live,sizeof(live)),why);
        };
        gear();
        tap(70,216);
        save_png(directory / "cat-no-gear.png");
        save_round_preview(directory / "round-cat-no-gear.png");
        tap(38,18);
        expect_saved(stored,"Cancel after Clear gear keeps both accessories");
        gear();
        tap(218,105);
        tap(168,72);
        save_png(directory / "cat-hat-none.png");
        done();
        done();
        auto stripped=stored;
        stripped.item=0;
        expect_saved(stripped,"Hat > None leaves the bow tie and colors intact");
        gear();
        choose(0,1,72);  // restore crown
        choose(1,0,90);  // remove only the collar
        done();
        stripped=stored;
        stripped.bib=0;
        expect_saved(stripped,"Collar > None leaves the crown intact");
        gear();
        choose(1,2,90);  // restore bow tie
        tap(70,216);
        done();
        stripped.item=0;
        expect_saved(stripped,"Clear gear removes both pieces without resetting face, fur or accent");
        gear();
        tap(70,216);     // already empty
        choose(2,1,164); // rose
        done();
        stripped.trim=7;
        expect_saved(stripped,"Changing an unused accent never adds a bell");
        appearance();
        tap(277,60);
        tap(204,210);
        tap(41,59);
        choose(0,1,66);
        done();
        after=cat_look_current();
        original.fur=CAT_GINGER;
        expect(cat_coat()==CAT_GINGER && has_text(lv_screen_active(),"Ginger") &&
               !std::memcmp(&original,&after,sizeof(after)), "Reset cleared all accessories, save ginger");
    }
