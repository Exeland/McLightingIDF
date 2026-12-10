#ifndef ANIMATOR_SPATIAL_H
#define ANIMATOR_SPATIAL_H

#include "led_map.h"
#include "../user_components/led_map/led_map_geometry.h"
#include "../user_components/WS2812FX-idf/spatial_render.h"

// Sole owner: Animator. Its provider is reached only by a spatial handler.
inline bool animator_spatial_frame(uint16_t count, SpatialFrame &frame)
{
    static led_map_t snapshot;
    bool automatic;
    const esp_err_t status = led_map_render_snapshot(count, &snapshot, &automatic);
    if (status == ESP_OK) {
        frame = {&snapshot, [](const SpatialFrame &view, uint16_t index, uint8_t &x, uint8_t &y) {
            const auto &map = *static_cast<const led_map_t *>(view.snapshot);
            if (!(map.valid[index >> 3U] & (1U << (index & 7U)))) return false;
            x = map.position[index].x;
            y = map.position[index].y;
            return true;
        }, count, snapshot.width, snapshot.height, automatic ? SpatialSource::Auto : SpatialSource::User};
        return true;
    }
    if (status != ESP_ERR_NOT_FOUND) return false;

    const uint16_t width = led_map_snake_width(count);
    frame = {nullptr, [](const SpatialFrame &view, uint16_t index, uint8_t &x, uint8_t &y) {
        led_map_snake_xy(index, view.width, &x, &y);
        return true;
    }, count, width, led_map_snake_height(count, width), SpatialSource::Virtual};
    return true;
}

#endif
