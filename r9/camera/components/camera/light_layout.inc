// SPDX-License-Identifier: GPL-2.0-only
// The fixture path has no engine, camera, light worker, live frame, or album.
    int checkLayout() {
        using camera_light::Light;
        check(std::getenv("SDL_VIDEODRIVER") && std::string(std::getenv("SDL_VIDEODRIVER")) == "dummy",
              "layout test requires SDL dummy");
        check(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) == 0, SDL_GetError());
        check(TTF_Init() == 0, TTF_GetError());
        window = SDL_CreateWindow("layout", 0, 0, 720, 1520, SDL_WINDOW_HIDDEN);
        check(window, SDL_GetError());

        check(!setenv("DAISY_CAPTURE_LIST","40,41,42,43,44,45,47",1),"fixture profiles");
        int count = 0;
        for (auto [width, height] : std::array<std::pair<int, int>, 5>{{
            {720,1520}, {1520,720}, {360,640}, {800,480}, {1080,2280}}}) {
            auto *canvas = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
            check(canvas, "layout canvas");
            renderer = SDL_CreateSoftwareRenderer(canvas);
            check(renderer, SDL_GetError());
            diagnosticAngle = width > height ? 0 : 90;
            for (int view = 0; view < 11; ++view) {
                videoMode = view == 2 || view == 3;
                front = view == 4 || view==8;
                ispMenu = view>=6;
                experiments = view==7 || view==10;
                ispBus.mode.id = front ? 43 : view==6 ? 44 : view==10 ? 47 : view==9 ? 45 : 40;
                shotLight = view == 0 || view == 5;
                lightMenu = view == 0 || view == 3;
                auto state = view == 1 || view == 2 ? Light::Owned : Light::Off;
                render(state);
                check(width == W && height == H, "dummy output size mismatch");
                check(front == !lightButton.w, "front camera must not offer the rear light");
                if (!front) {
                    for (auto r : {videoButton, latestButton, switchButton, shutterButton,
                                   closeButton, focusButton, settingsButton})
                        check(!SDL_HasIntersection(&r, &lightButton), "light target overlap");
                    check(lightButton.y >= 0 && lightButton.x >= 0 && lightButton.x + lightButton.w <= W &&
                          lightButton.y + lightButton.h <= H, "light button bounds");
                }
                if (lightMenu) {
                    check(!SDL_HasIntersection(&lightOff, &lightAlways), "choice overlap");
                    check(lightOff.x >= 0 && lightOff.y >= 0 && lightAlways.y + lightAlways.h < H &&
                          lightAlways.x + lightAlways.w < W, "light menu bounds");
                    check(videoMode == !lightOnce.w, "photo mode only");
                }
                for(auto v:{switchButton,closeButton,lightButton}) {
                    check(!SDL_HasIntersection(&ispButton,&v),"mode target overlap");
                }
                if (ispMenu) {
                    check(helpButton.w>0 && helpButton.y+helpButton.h<=H,"guide button bounds");
                    check(!SDL_HasIntersection(&helpButton,&labButton),"guide and lab overlap");
                    check(!ispRows[6].w,"unavailable 1080p60");
                    check((labButton.w>0)==!front,"secondary visibility");
                    check((ispRows[7].w>0)==experiments,"secondary row");
                    int rows=0;
                    for (size_t i=0;i<ispRows.size();i++) {
                        auto &r=ispRows[i];
                        if (!r.w) continue;
                        ++rows;
                        check(r.x>=0 && r.y>=0 && r.x+r.w<=W && r.y+r.h<=H,"mode row bounds");
                        check(!SDL_HasIntersection(&r,&labButton),"mode and lab overlap");
                        check(!SDL_HasIntersection(&r,&helpButton),"mode and guide overlap");
                        for (size_t j=i+1;j<ispRows.size();j++)
                            check(!SDL_HasIntersection(&r,&ispRows[j]),"mode row overlap");
                    }
                    check(rows==(front?2:experiments?1:4),"mode count");
                    modeHelp=true;
                    render(state);
                    check(helpCard.x>=0 && helpCard.y>=0 && helpCard.x+helpCard.w<=W &&
                          helpCard.y+helpCard.h<=H && helpBack.y+helpBack.h<=helpCard.y+helpCard.h &&
                          !SDL_HasIntersection(&helpBack,&helpClose),"guide content bounds");
                    modeHelp=false;
                    render(state);
                }
                ++count;
                if ((width == 720 && (view == 0 || view == 1 || view == 4 || view == 6 || view == 7 || view == 8)) ||
                    (width == 1520 && (view == 2 || view == 3 || view == 9 || view == 10))) {
                    // Optional contact sheet source. Use only a newly created, isolated tmpfs directory.
                    std::string path = std::string("layout-") + std::to_string(width) + "-" +
                                       std::to_string(view) + ".bmp";
                    if (std::getenv("DAISY_TEST_LAYOUT")) {
                        check(SDL_SaveBMP(canvas, path.c_str()) == 0, "layout file");
                    }
                }
            }
            fatal="layout";
            render(Light::Off);
            check(retryButton.x>=0 && retryButton.y>=0 && retryButton.x+retryButton.w<=W &&
                  retryClose.y+retryClose.h<=H && !SDL_HasIntersection(&retryButton,&retryClose),
                  "retry controls");
            fatal.clear();
            for (auto &[key, t] : texts) SDL_DestroyTexture(t.texture);
            texts.clear();
            if (chrome) SDL_DestroyTexture(chrome);
            chrome = nullptr;
            SDL_DestroyRenderer(renderer);
            renderer = nullptr;
            SDL_FreeSurface(canvas);
        }
        std::cout << "LIGHT_LAYOUT_PASS cases=" << count << std::endl;
        return 0;
    }
