// RGB565 pictures sent by the companion (album art, screen previews).
#pragma once
#include <memory>

#include "apps.h"
#include "src/misc/cache/instance/lv_image_cache.h"

namespace pos {

struct RemoteImage {
    std::vector<uint8_t> px;
    lv_image_dsc_t dsc{};
    ~RemoteImage() { lv_image_cache_drop(&dsc); }
};

// Asks `method` for an image and waits for its binary transfer. `done` runs once,
// unless the link drops, in which case the screen is rebuilt anyway.
inline void remote_image(const std::string &method, Json params, std::function<void(std::shared_ptr<RemoteImage>, const std::string &)> done) {
    link::request(method, std::move(params), [done](const Reply &r) {
        if (!r.ok) { done(nullptr, r.msg); return; }
        int w = (int)r.data["w"].num(), h = (int)r.data["h"].num();
        size_t size = (size_t)r.data["size"].num();
        if (w < 1 || h < 1 || w > 320 || h > 320 || size != (size_t)w * h * 2 || r.data["fmt"].str() != "rgb565le") {
            done(nullptr, "The computer sent an unusable picture.");
            return;
        }
        link::on_transfer((uint32_t)r.data["xfer"].num(), size, [=](std::vector<uint8_t> px) {
            if (px.size() != size) { done(nullptr, "The picture did not arrive completely."); return; }
            auto i = std::make_shared<RemoteImage>();
            i->px = std::move(px);
            i->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            i->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
            i->dsc.header.w = w;
            i->dsc.header.h = h;
            i->dsc.header.stride = w * 2;
            i->dsc.data_size = (uint32_t)i->px.size();
            i->dsc.data = i->px.data();
            done(i, "");
        });
    });
}

}  // namespace pos
