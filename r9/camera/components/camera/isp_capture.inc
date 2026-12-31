// SPDX-License-Identifier: GPL-2.0-only
// Included in CameraEngine. Only convert a still to RGB when taking a JPEG.
// Preview & video never pass through the software demosaic in this mode.
    daisy_isp::Link *ispLink = nullptr;
    std::thread ispThread;
    unsigned settleUntil = 0;
    daisy_isp::StillFocus stillFocus;
    void ispFrame(const daisy_isp::Frame &f) {
        const auto &m=ispLink->mode;
        int w=m.width(), h=m.height();
        const bool pressed=action.exchange(0)==2;
        uint64_t now=ns();
        lastFrameAt=now;
        if (previousSequence && f.seq>previousSequence+1)
            gaps+=f.seq-previousSequence-1;
        if (lastTimestamp && f.stamp>=lastTimestamp)
            maxGap=std::max(maxGap.load(),f.stamp-lastTimestamp);
        previousSequence=f.seq;
        lastTimestamp=f.stamp;
        ++frameCount;
        ++previewFrames;
        focusValue=m.fixed()?0:f.pos;
        focusGood=m.fixed() || (f.flags & daisy_isp::StillFocus::Locked);
        if (!m.fixed() && (f.flags & daisy_isp::StillFocus::Decided)) ++afCount;
        bool take=false;
        if (m.fixed()) {
            if (pressed) settleUntil=f.seq+3;
            take=settleUntil && f.seq>=settleUntil;
        } else {
            take=stillFocus.frame(f.seq,f.flags,now,pressed);
            ispFocus=stillFocus.state;
        }
        if (f.seq>=6) ready=true;
        if (video.active) video.offerIsp(f.p, w, h, f.stamp, f.seq);
        if (now >= nextPreviewCopy) {
            auto frame=std::make_shared<std::vector<uint8_t>>(f.p,f.p+size_t(w)*h*3/2);
            {
                std::lock_guard lock(viewMutex);
                view=std::move(frame);
                viewReady=true;
            }
            nextPreviewCopy=now+previewInterval.load()*9/10;
        }
        if (take) {
            std::vector<uint8_t> rgb(size_t(w)*h*3);
            check(SDL_ConvertPixels(w,h,SDL_PIXELFORMAT_NV12,f.p,w,
                                    SDL_PIXELFORMAT_RGB24,rgb.data(),w*3)==0,"ISP photo conversion");
            check(writer.submit(std::move(rgb),requestedAngle.load(),w,h,front),"ISP photo writer");
            if (!m.fixed()) {
                ispPhotoFlags=f.flags;
                ispPhotoWaitMs=unsigned((now-stillFocus.start)/1000000ULL);
                ispPhotoFrame=f.seq;
            }
            ++fullShots;
            settleUntil=0;
            busy=false;
        }
    }
    void startIsp(daisy_isp::Link &link) {
        ispLink=&link;
        front=link.mode.front();
        hdPreview=false;
        fastVideo=link.mode.fast();
        lastFrameAt=ns();
        link.start();
        ispThread=std::thread([this] {
            try {
                while(!stopping.load())
                    ispLink->next([this](const auto &f) {ispFrame(f);});
            } catch (const std::exception &ex) {
                std::lock_guard lock(errorMutex);
                error=ex.what();
                failed=true;
                busy=false;
            }
        });
    }
