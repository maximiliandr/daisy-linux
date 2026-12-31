// SPDX-License-Identifier: GPL-2.0-only
// A mode changes only by closing the previous unprivileged viewfinder.
    bool ispMenu=false, experiments=false, modeHelp=false;
    SDL_Rect helpButton{}, helpCard{}, helpBack{}, helpClose{};
    int nextMode=0;
    SDL_Rect retryButton{}, retryClose{};
    void drawRecovery(float w,float h) {
        colour(bg);
        SDL_RenderClear(renderer);
        float y=h/2-94;
        text(lightText("Camera stopped","Камера остановилась"),w/2,y,20,ink,true);
        text(lightText("No new frames arrived.","Кадры перестали поступать."),w/2,y+39,15,muted,true);
        retryButton={px(w/2-124),px(y+82),px(248),px(50)};
        retryClose={px(w/2-124),px(y+142),px(248),px(50)};
        roundRect(retryButton,px(22),accent);
        roundRect(retryClose,px(22),panel);
        text(lightText("Try again","Повторить"),w/2,y+96,16,bg,true);
        text(lightText("Close camera","Закрыть камеру"),w/2,y+156,16,ink,true);
        SDL_RenderPresent(renderer);
        ++renderedFrames;
    }
    void waitForCurtain() {
        // A missing or interrupted desktop launcher must never block teardown.
        const std::string flag=stateDir+"/switch-ready-"+std::to_string(getpid());
        if (::access((stateDir+"/desktop").c_str(),F_OK)) return;
        const auto limit=ns()+650000000ULL;
        while (!interrupted && ns()<limit && ::access(flag.c_str(),F_OK)) SDL_Delay(8);
        ::unlink(flag.c_str());
    }
    SDL_Rect ispButton{}, labButton{};
    std::array<SDL_Rect,8> ispRows{};
    bool isp() const { return ispBus.mode.on(); }
    bool second() const { return isp() && ispBus.mode.secondary(); }
    bool canChangePipeline() const {
        return !paused && !quit && !litPhoto.pending() && !lamp.pending() &&
               !video.busy && !recordPending && !writer.busy &&
               !(engine && engine->busy) && viewer<=0;
    }
    void selectPipeline(int id) {
        ispMenu=false;
        experiments=false;
        if (!daisy_isp::allowed(id) || !canChangePipeline()) return;
        if ((isp() && id==ispBus.mode.id) || (!isp() && id==(front?41:40))) return;
        nextMode=id+(videoMode?64:0);
        dropLight();
        quit=true;
    }
    void drawPipeline(float w) {
        ispButton={px(w-101),px(11),px(89),px(45)};
        roundRect({px(w-99),px(15),px(85),px(37)},px(18),isp()?accent:panel);
        std::string label;
        if (second()) label=lightText("Rear 2","Задняя 2");
        else if (isp()) label=ispBus.mode.fast()?"ISP 60":ispBus.mode.width()==1920?"ISP FHD":"ISP HD";
        else label=lightText("Mode","Режим");
        text(label,w-62,25,12,isp()?bg:ink,true);
        SDL_Color c=isp()?bg:accent;
        stroke(px(w-33),px(32),px(w-29),px(36),c,px(1.5));
        stroke(px(w-29),px(36),px(w-25),px(32),c,px(1.5));
    }
    void drawModeHelp(float w, float h) {
        const float sw=std::min(392.f,w-18.f);
        const float sx=(w-sw)/2;
        struct Note { std::string title, body; };
        const Note notes[]={
            {lightText("Standard  ·  photos","Обычная  ·  для фото"),
             lightText("Software processes the image. Use this mode for full-size photos.",
                       "Кадр обрабатывает программа. Здесь доступны фото в полном разрешении.")},
            {lightText("ISP  ·  hardware processing","ISP  ·  обработка на чипе"),
             lightText("The image signal processor turns raw sensor data into colour frames, freeing up the CPU.",
                       "Отдельный блок в чипе делает из данных сенсора цветной кадр и разгружает процессор.")},
            {lightText("Which video mode?","Какое видео выбрать?"),
             lightText("HD 30 for everyday use. Full HD 30 for detail. HD 60 for smoother motion in good light.",
                       "HD 30 на каждый день. Full HD 30 для деталей. HD 60 для плавного движения при хорошем свете.")},
            {lightText("Why the wait?","Почему нужно подождать?"),
             lightText("The cameras share hardware. Switching stops one stream before the next can start.",
                       "Камеры используют общий блок. Перед запуском нового потока телефон останавливает прежний.")}
        };
        struct Row { std::string s; float size, y; SDL_Color color; };
        std::vector<Row> rows;
        float body=15.f, y=0;
        auto fits=[&](const std::string &s,float size) {
            int width=0;
            return TTF_SizeUTF8(font(std::max(12,px(size))),s.c_str(),&width,nullptr)==0 &&
                   width<=px(sw-40);
        };
        for (;;) {
            y=54; rows.clear();
            for(const auto &n:notes) {
                rows.push_back({n.title,body+1,y,accent}); y+=body+7;
                std::string row;
                for (size_t p=0;p<n.body.size();) {
                    size_t end=n.body.find(' ',p);
                    auto word=n.body.substr(p,end-p);
                    if (!row.empty() && !fits(row+" "+word,body)) {
                        rows.push_back({row,body,y,ink}); y+=body+4;
                        row.clear();
                    }
                    if(!row.empty()) row+=" ";
                    row+=word;
                    if(end==std::string::npos) break;
                    p=end+1;
                }
                rows.push_back({row,body,y,ink}); y+=body+15;
            }
            if(y+61<=h-12 || body<=11.5f) break;
            body-=.5f;
        }
        const float sh=y+61, sy=(h-sh)/2;
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        rect({0,0,W,H},{0,0,0,190});
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_NONE);
        helpCard={px(sx),px(sy),px(sw),px(sh)};
        roundRect(helpCard,px(22),panel);
        text(lightText("Camera modes","Режимы камеры"),sx+20,sy+14,19,ink);
        helpClose={px(sx+sw-52),px(sy+2),px(48),px(46)};
        cross(px(sx+sw-28),px(sy+25),px(6),muted);
        for(const auto &r:rows) text(r.s,sx+20,sy+r.y,r.size,r.color);
        helpBack={px(sx+15),px(sy+y+2),px(sw-30),px(45)};
        roundRect(helpBack,px(15),accent);
        text(lightText("Back to modes","К выбору режима"),w/2,sy+y+14,15,bg,true);
    }
    void drawPipelineMenu(float w, float h) {
        if (!ispMenu) return;
        if (modeHelp) { drawModeHelp(w,h); return; }
        std::vector<int> choices;
        // Keep the secondary lens out of normal front/back switching.
        if (experiments && !front && daisy_isp::allowed(47)) choices={47,-1};
        else {
            for(int id : {front?41:40,front?43:42,44,45}) {
                if ((front && id>=44) || !daisy_isp::allowed(id)) continue;
                choices.push_back(id);
            }
            if(!front && daisy_isp::allowed(47)) choices.push_back(-1);
        }
        float step=std::min(70.f,(h-122)/float(choices.size()));
        float sw=std::min(338.f,w-22), sh=104+choices.size()*step;
        float sx=(w-sw)/2, sy=std::max(8.f,(h-sh)/2);
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        rect({0,0,W,H},{0,0,0,177});
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_NONE);
        roundRect({px(sx),px(sy),px(sw),px(sh)},px(22),panel);
        text(experiments?lightText("Experiments","Эксперименты"):lightText("Camera mode","Режим камеры"),sx+19,sy+15,18,ink);
        cross(px(sx+sw-27),px(sy+25),px(6),muted);
        ispRows={}; labButton={};
        float y=sy+51;
        for(int id : choices) {
            const bool chosen=id<0?(!experiments && second()):isp()?id==ispBus.mode.id:id<42;
            auto &r=id<0?labButton:ispRows.at(id-40);
            r={px(sx+12),px(y),px(sw-24),px(step-6)};
            roundRect(r,px(13),chosen?accent:bg);
            std::string label=id<0?(experiments?lightText("Back to modes","Назад к режимам"):lightText("Experiments","Эксперименты")):
                              id<42?lightText("Standard","Обычная камера"):
                              id==47?lightText("Second rear · ISP","Вторая задняя · ISP"):
                              id==44?"ISP  ·  Full HD":id==45?"ISP  ·  HD 60":"ISP  ·  HD";
            std::string sub=id<0?(experiments?lightText("Main camera","Основная камера"):
                              lightText("Second rear lens","Вторая задняя камера")):
                            id<42?(front?lightText("Photo up to 5 MP","Фото до 5 Мп"):
                                       lightText("Photo up to 12 MP","Фото до 12 Мп")):
                            id==44?"1920 × 1440   /   1080p · 30":
                            id==45?"1280 × 960   /   720p · 60":
                            id==47?lightText("Fixed focus  /  720p · 30","Фикс. фокус  /  720p · 30"):
                            "1280 × 960   /   720p · 30";
            float mid=y+(step-6)/2;
            text(label,sx+26,mid-21,15,chosen?bg:ink);
            text(sub,sx+26,mid+2,12,chosen?bg:muted);
            if(id<0) {
                stroke(px(sx+sw-39),px(mid-5),px(sx+sw-34),px(mid),chosen?bg:accent,px(2));
                stroke(px(sx+sw-34),px(mid),px(sx+sw-39),px(mid+5),chosen?bg:accent,px(2));
            } else if (chosen) {
                stroke(px(sx+sw-48),px(mid),px(sx+sw-42),px(mid+6),bg,px(2));
                stroke(px(sx+sw-42),px(mid+6),px(sx+sw-31),px(mid-7),bg,px(2));
            }
            y+=step;
        }
        helpButton={px(sx+12),px(sy+sh-52),px(sw-24),px(43)};
        roundRect(helpButton,px(14),line);
        text(lightText("What is ISP?  ·  Choosing a mode","Что такое ISP и какой режим выбрать"),
             w/2,sy+sh-40,13,accent,true);
    }
