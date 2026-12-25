#pragma once

#include "pipkin/model.h"

namespace pipkin {
constexpr uint64_t kBootHintMs = 8000;
constexpr uint64_t kBootQrMs = kBootHintMs + 10000;

bool animation_active(const State& state, uint64_t now_ms);
// Reading whose age is shown on Status, or nullptr if none is visible.
const Freshness* status_reading(const ProviderData& provider, uint64_t now_ms);
// First monotonic time the reset label changes without new input, or UINT64_MAX.
uint64_t next_countdown_ms(const State& state, const Window& window, uint64_t now_ms);
// Renders rows [first_row, first_row + rows) into pixels, which holds rows * kDisplayWidth values.
void render(const State& state, uint64_t now_ms, uint16_t* pixels, int first_row = 0,
            int rows = kDisplayHeight);
} // namespace pipkin
