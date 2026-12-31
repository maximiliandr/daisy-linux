// SPDX-License-Identifier: GPL-2.0-only
// Included inside UI. No user preference here can turn on a lamp on launch.
    camera_light::Client lamp;
    camera_light::Shot litPhoto;
    bool lightMenu = false, shotLight = false;
    SDL_Rect lightButton{}, lightOff{}, lightOnce{}, lightAlways{};
    std::string lightText(const char *en, const char *ru) const {
        const char *lang = std::getenv("LANGUAGE");
        if (!lang) lang = std::getenv("LANG");
        return lang && std::strncmp(lang, "ru", 2) == 0 ? ru : en;
    }
    void lightToast(const char *en, const char *ru) {
        toast = lightText(en, ru);
        toastUntil = ns() + 1800000000ULL;
        chromeKey.clear();
    }
    void dropLight() {
        lightMenu = false;
        litPhoto.clear();
        lamp.release();
    }
    void serviceLight() {
        using camera_light::Light;
        lamp.drain([&](Light s, char reply) {
            chromeKey.clear();
            if (paused || front || viewer > 0 || quit) return;
            if ((reply == '+' && !camera_light::lit(s)) || (reply == '-' && camera_light::lit(s)) ||
                (reply == '!' && lightMenu))
                lightToast("Light unavailable", "Свет недоступен");
            else if (reply == '+' && !litPhoto.pending())
                lightToast("Torch on", "Фонарик включён");
            else if (reply == '-' && s == Light::Off)
                lightToast("Light off", "Свет выключен");
        });
        if (!litPhoto.pending()) return;
        if (paused || front || !engine || !fatal.empty() || videoMode || quit) {
            dropLight();
            return;
        }
        auto action = litPhoto.advance(ns(), lamp.state(), !lamp.pending(), engine->frameCount.load(),
                                      engine->ready, engine->busy, [&](int rotation, bool full) {
            return engine->request(true, rotation, full);
        }, isp());
        if (action != camera_light::Shot::Wait) {
            lamp.release();
            if (action == camera_light::Shot::Cancel)
                lightToast("Photo cancelled · check light", "Нет света · снимок отменён");
        }
    }
    void openLight() {
        if (front || paused || viewer > 0 || settings || !engine || !fatal.empty() || quit) return;
        if (litPhoto.pending() || lamp.pending() || engine->busy || recordPending) return;
        if (lamp.state() == camera_light::Light::Unavailable) {
            lightToast("Light unavailable", "Свет недоступен");
            return;
        }
        lightMenu = !lightMenu;
        chromeKey.clear();
    }
    void chooseLight(SDL_Point p) {
        lightMenu = false;
        chromeKey.clear();
        if (front || paused || viewer > 0 || !engine || lamp.pending() || litPhoto.pending()) return;
        if (SDL_PointInRect(&p, &lightOff)) {
            shotLight = false;
            if (camera_light::lit(lamp.state())) lamp.sendOp('-');
        } else if (!videoMode && SDL_PointInRect(&p, &lightOnce)) {
            shotLight = true;
            lamp.release();
            if (lamp.state() == camera_light::Light::Other)
                lightToast("Torch already on", "Фонарик уже включён в шторке");
            else
                lightToast("Light for still photos", "Подсветка при съёмке");
        } else if (SDL_PointInRect(&p, &lightAlways)) {
            shotLight = false;
            lamp.sendOp('+');
        }
    }
    // Vector bolt drawn with scan lines, independent of the emoji/font package.
    void bolt(float x, float y, SDL_Color inkColor, bool crossed) {
        auto fill = [&](float ax, float ay, float bx, float cx, float cy) {
            int a = px(y + ay), c = px(y + cy);
            colour(inkColor);
            for (int t = 0; t <= std::abs(c - a); ++t) {
                float f = float(t) / std::max(1, std::abs(c - a));
                int yy = a + (a < c ? t : -t);
                SDL_RenderDrawLine(renderer, px(x + ax * (1 - f) + cx * f), yy,
                                  px(x + bx * (1 - f) + cx * f), yy);
            }
        };
        fill(-7.4f, 1.5f, 2.0f, 3.5f, -11.5f);
        fill(-2.f, -1.5f, 7.4f, -3.5f, 11.5f);
        if (crossed) {
            stroke(px(x - 8), px(y - 9), px(x + 8), px(y + 9), panel, px(4.5));
            stroke(px(x - 8), px(y - 9), px(x + 8), px(y + 9), inkColor, px(1.9));
        }
    }
    void drawLightButton(bool wide, float w, float h, camera_light::Light which) {
        lightButton = {};
        if (front) return;
        bool active = camera_light::lit(which);
        bool armed = !videoMode && shotLight;
        bool present = which != camera_light::Light::Unavailable;
        float x = wide ? w - 134 : w / 2 + 132, y = wide ? 34 : h - 162;
        lightButton = {px(x - 26), px(y - 26), px(52), px(52)};
        if (armed && !active)
            circle(px(x), px(y), px(23), warm);
        circle(px(x), px(y), px(21.5f), active ? warm : panel);
        bolt(x, y, active ? bg : !present ? muted : armed ? warm : ink, !active && !armed);
        if (lamp.pending() || litPhoto.waiting())
            circle(px(x + 16), px(y - 15), px(4), accent);
    }
    void drawLightMenu(bool wide, float w, float h, camera_light::Light which) {
        lightOff = lightOnce = lightAlways = {};
        if (!lightMenu || front || settings) return;
        const float width = 252, height = videoMode ? 171 : 226;
        const float x = wide ? w - width - 126 : (w - width) / 2;
        const float y = wide ? 69 : std::max(62.f, h - 196 - height);
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        rect({0, 0, W, H}, {0, 0, 0, 114});
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
        roundRect({px(x), px(y), px(width), px(height)}, px(21), panel);
        text(lightText("Rear light", "Свет"), x + 20, y + 13, 17, ink);
        cross(px(x + width - 25), px(y + 24), px(5), muted);
        bool active = camera_light::lit(which);
        bool armed = !videoMode && shotLight;
        auto row = [&](SDL_Rect &r, float at, const std::string &label, bool selected) {
            r = {px(x + 12), px(y + at), px(width - 24), px(49)};
            roundRect(r, px(13), selected ? warm : bg);
            text(label, x + 27, y + at + 14, 15, selected ? bg : ink);
            circle(px(x + width - 35), px(y + at + 24), px(7), selected ? bg : line);
            circle(px(x + width - 35), px(y + at + 24), px(4), selected ? warm : bg);
        };
        row(lightOff, 52, lightText("Off", "Выкл."), !active && !armed);
        if (!videoMode)
            row(lightOnce, 107, lightText("During photo", "На снимок"), armed && !active);
        row(lightAlways, videoMode ? 107 : 162, lightText("Torch", "Фонарик"), active);
    }
