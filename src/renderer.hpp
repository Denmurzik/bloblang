#pragma once

#include "common.hpp"

#include <cstdint>

namespace bloblang {

class PillRenderer {
public:
    PillRenderer();
    ~PillRenderer();
    PillRenderer(const PillRenderer&) = delete;
    PillRenderer& operator=(const PillRenderer&) = delete;

    bool Init(HINSTANCE hinst);
    void Shutdown();
    void SetTheme(const ThemeColors& theme);
    void SetConfig(const Config& cfg);

    void ShowAt(const PillContent& content, const RECT& anchor_rect, bool persistent);
    void MoveTo(const RECT& anchor_rect);
    void Hide(bool immediate = false);

    bool IsVisible() const;
    bool IsAnimating() const;
    PillContent CurrentContent() const;
    bool TickAnimation(uint64_t now_ms);
    HWND WindowHandle() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang
