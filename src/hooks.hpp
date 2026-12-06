#pragma once
#include "common.hpp"

namespace bloblang {

class InputHooks {
public:
    InputHooks();
    ~InputHooks();
    InputHooks(const InputHooks&) = delete;
    InputHooks& operator=(const InputHooks&) = delete;

    bool Start(HWND target_hwnd);
    void Stop();

    HKL GetCurrentForegroundHkl(HWND* out_hwnd = nullptr) const;
    bool IsCapsLockOn() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang
