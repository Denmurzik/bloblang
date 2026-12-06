#pragma once

#include "common.hpp"

namespace bloblang {

POINT ComputePillPlacement(const RECT& caret_rect,
                           const RECT& monitor_work_area,
                           int pill_w,
                           int pill_h,
                           int offset_x,
                           int offset_y,
                           int shadow_pad);

class CaretResolver {
public:
    CaretResolver();
    ~CaretResolver();
    CaretResolver(const CaretResolver&) = delete;
    CaretResolver& operator=(const CaretResolver&) = delete;

    bool Init();
    void Shutdown();
    CaretResult Resolve(bool allow_mouse_fallback);
    bool IsForegroundEditable();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang
