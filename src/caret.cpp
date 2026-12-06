#include "caret.hpp"

#include <objbase.h>
#include <oleacc.h>
#include <oleauto.h>
#include <uiautomation.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace bloblang {

namespace {

constexpr LONG kMinCaretHeight = 2;
constexpr LONG kMaxCaretHeight = 400;
constexpr LONG kMinMsaaCaretHeight = 4;
constexpr LONG kMaxMsaaCaretHeight = 200;
constexpr LONG kMaxMsaaCaretWidth = 400;
constexpr LONG kMinNormalizedWidth = 2;
constexpr LONG kMinCompactInputWidth = 20;
constexpr LONG kMinCompactInputHeight = 12;
constexpr LONG kMaxCompactInputHeight = 160;
constexpr LONG kMaxSafeCoord = 10000000;
constexpr TEXTATTRIBUTEID kUiaIsReadOnlyAttributeId = 40015;  // UIA_IsReadOnlyAttributeId

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void Reset() noexcept {
        if (ptr_ != nullptr) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    T* Get() const noexcept { return ptr_; }
    T** Put() noexcept {
        Reset();
        return &ptr_;
    }

    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

class SafeArrayGuard {
public:
    explicit SafeArrayGuard(SAFEARRAY* sa) noexcept : sa_(sa) {}
    ~SafeArrayGuard() {
        if (sa_ != nullptr) {
            SafeArrayDestroy(sa_);
        }
    }

    SafeArrayGuard(const SafeArrayGuard&) = delete;
    SafeArrayGuard& operator=(const SafeArrayGuard&) = delete;

private:
    SAFEARRAY* sa_ = nullptr;
};

bool IsOwnProcessWindow(HWND hwnd) noexcept {
    if (hwnd == nullptr) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

bool IsOnAnyMonitor(const RECT& rc) noexcept {
    RECT probe = rc;
    if (probe.right <= probe.left) {
        probe.right = probe.left + 1;
    }
    if (probe.bottom <= probe.top) {
        probe.bottom = probe.top + 1;
    }
    return MonitorFromRect(&probe, MONITOR_DEFAULTTONULL) != nullptr;
}

bool NormalizeAndValidateCaretRect(RECT& rc, bool limit_width) noexcept {
    const LONG width = rc.right - rc.left;
    const LONG height = rc.bottom - rc.top;
    if (height < kMinCaretHeight || height > kMaxCaretHeight) {
        return false;
    }
    if (width < 0) {
        return false;
    }
    if (limit_width && width > kMaxMsaaCaretWidth) {
        return false;
    }
    if (width < kMinNormalizedWidth) {
        rc.right = rc.left + kMinNormalizedWidth;
    }
    return IsOnAnyMonitor(rc);
}

bool ExtractBoundingRectRaw(IUIAutomationTextRange* range, RECT& out_rc) noexcept {
    if (range == nullptr) {
        return false;
    }
    SAFEARRAY* sa = nullptr;
    const HRESULT hr = range->GetBoundingRectangles(&sa);
    SafeArrayGuard guard(sa);
    if (FAILED(hr) || sa == nullptr) {
        return false;
    }
    if (SafeArrayGetDim(sa) != 1) {
        return false;
    }

    LONG lbound = 0;
    LONG ubound = -1;
    if (FAILED(SafeArrayGetLBound(sa, 1, &lbound)) || FAILED(SafeArrayGetUBound(sa, 1, &ubound))) {
        return false;
    }
    const LONG count = ubound - lbound + 1;
    if (count < 4) {
        return false;
    }

    double* data = nullptr;
    if (FAILED(SafeArrayAccessData(sa, reinterpret_cast<void**>(&data))) || data == nullptr) {
        return false;
    }

    const double left = data[0];
    const double top = data[1];
    const double width = data[2];
    const double height = data[3];
    SafeArrayUnaccessData(sa);

    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(width) || !std::isfinite(height)) {
        return false;
    }
    if (std::fabs(left) >= 1e7 || std::fabs(top) >= 1e7 ||
        std::fabs(width) >= 1e7 || std::fabs(height) >= 1e7) {
        return false;
    }
    if (height < static_cast<double>(kMinCaretHeight) ||
        height > static_cast<double>(kMaxCaretHeight) ||
        width < 0.0) {
        return false;
    }

    const LONG l = static_cast<LONG>(std::lround(left));
    const LONG t = static_cast<LONG>(std::lround(top));
    const LONG w = static_cast<LONG>(std::lround(width));
    const LONG h = static_cast<LONG>(std::lround(height));

    RECT rc{l, t, l + std::max(w, kMinNormalizedWidth), t + h};
    if (!NormalizeAndValidateCaretRect(rc, false)) {
        return false;
    }
    out_rc = rc;
    return true;
}

bool ExtractCaretRectFromRange(IUIAutomationTextRange* range, RECT& out_rc) noexcept {
    if (range == nullptr) {
        return false;
    }

    // (a) Direct bounding rectangle on the range.
    if (ExtractBoundingRectRaw(range, out_rc)) {
        return true;
    }

    // (b) End-of-line fix (Chrome/Edge/Electron/VS Code/Telegram/Win11 Notepad):
    // step back one character on a clone and take the right edge of the preceding char.
    ComPtr<IUIAutomationTextRange> prev_char;
    if (SUCCEEDED(range->Clone(prev_char.Put())) && prev_char) {
        int moved = 0;
        if (SUCCEEDED(prev_char->MoveEndpointByUnit(
                TextPatternRangeEndpoint_Start, TextUnit_Character, -1, &moved)) &&
            moved != 0) {
            RECT prev_rc{};
            if (ExtractBoundingRectRaw(prev_char.Get(), prev_rc)) {
                RECT edge_rc{prev_rc.right, prev_rc.top, prev_rc.right + kMinNormalizedWidth, prev_rc.bottom};
                if (NormalizeAndValidateCaretRect(edge_rc, false)) {
                    out_rc = edge_rc;
                    return true;
                }
            }
        }
    }

    // (c) Start-of-line fix: expand a clone to the enclosing character and take its left edge.
    ComPtr<IUIAutomationTextRange> expanded;
    if (SUCCEEDED(range->Clone(expanded.Put())) && expanded) {
        if (SUCCEEDED(expanded->ExpandToEnclosingUnit(TextUnit_Character))) {
            RECT char_rc{};
            if (ExtractBoundingRectRaw(expanded.Get(), char_rc)) {
                RECT edge_rc{char_rc.left, char_rc.top, char_rc.left + kMinNormalizedWidth, char_rc.bottom};
                if (NormalizeAndValidateCaretRect(edge_rc, false)) {
                    out_rc = edge_rc;
                    return true;
                }
            }
        }
    }

    return false;
}

bool IsTextRangeReadOnly(IUIAutomationTextRange* range) noexcept {
    if (range == nullptr) {
        return false;
    }
    VARIANT var{};
    VariantInit(&var);
    const HRESULT hr = range->GetAttributeValue(kUiaIsReadOnlyAttributeId, &var);
    const bool is_ro = SUCCEEDED(hr) && var.vt == VT_BOOL && var.boolVal == VARIANT_TRUE;
    VariantClear(&var);
    return is_ro;
}

bool TryWin32CaretOnThread(DWORD tid,
                           CaretResult& out,
                           HWND& out_focus_hwnd,
                           HWND& out_caret_hwnd) noexcept {
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (!GetGUIThreadInfo(tid, &gui)) {
        return false;
    }

    if (out_focus_hwnd == nullptr && gui.hwndFocus != nullptr && !IsOwnProcessWindow(gui.hwndFocus)) {
        out_focus_hwnd = gui.hwndFocus;
    }
    if (out_caret_hwnd == nullptr && gui.hwndCaret != nullptr && !IsOwnProcessWindow(gui.hwndCaret)) {
        out_caret_hwnd = gui.hwndCaret;
    }

    if (gui.hwndCaret == nullptr || IsOwnProcessWindow(gui.hwndCaret)) {
        return false;
    }

    RECT rc = gui.rcCaret;
    const LONG raw_h = rc.bottom - rc.top;
    const LONG raw_w = rc.right - rc.left;
    if (raw_h < kMinCaretHeight || raw_h > kMaxCaretHeight || raw_w < 0) {
        return false;
    }

    SetLastError(0);
    if (MapWindowPoints(gui.hwndCaret, nullptr, reinterpret_cast<POINT*>(&rc), 2) == 0 &&
        GetLastError() != 0) {
        return false;
    }

    if (!NormalizeAndValidateCaretRect(rc, false)) {
        return false;
    }

    out.rect = rc;
    out.valid = true;
    out.is_editable = true;
    out.source = CaretSource::Win32;
    out.hwnd = gui.hwndCaret;
    return true;
}

bool TryWin32Caret(HWND fg_hwnd,
                   DWORD fg_tid,
                   CaretResult& out,
                   HWND& out_focus_hwnd,
                   HWND& out_caret_hwnd) noexcept {
    // 1. idThread = 0 queries the active foreground thread across attached/UWP/WinUI threads.
    if (TryWin32CaretOnThread(0, out, out_focus_hwnd, out_caret_hwnd)) {
        return true;
    }

    // 2. Fallback to the foreground window's thread directly.
    if (fg_tid != 0 && TryWin32CaretOnThread(fg_tid, out, out_focus_hwnd, out_caret_hwnd)) {
        return true;
    }

    // 3. Fallback to UWP ApplicationFrameWindow -> CoreWindow child thread.
    if (fg_hwnd != nullptr) {
        HWND core_hwnd = FindWindowExW(fg_hwnd, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
        if (core_hwnd != nullptr && !IsOwnProcessWindow(core_hwnd)) {
            DWORD core_pid = 0;
            const DWORD core_tid = GetWindowThreadProcessId(core_hwnd, &core_pid);
            if (core_tid != 0 && core_tid != fg_tid && core_pid != GetCurrentProcessId()) {
                if (TryWin32CaretOnThread(core_tid, out, out_focus_hwnd, out_caret_hwnd)) {
                    return true;
                }
            }
        }
    }

    return false;
}

bool TryMsaaCaretOnWindow(HWND target_hwnd, CaretResult& out) noexcept {
    if (target_hwnd == nullptr || IsOwnProcessWindow(target_hwnd)) {
        return false;
    }

    ComPtr<IAccessible> acc;
    const HRESULT hr = AccessibleObjectFromWindow(
        target_hwnd,
        static_cast<DWORD>(OBJID_CARET),
        IID_IAccessible,
        reinterpret_cast<void**>(acc.Put()));
    if (FAILED(hr) || !acc) {
        return false;
    }

    VARIANT var_self{};
    var_self.vt = VT_I4;
    var_self.lVal = CHILDID_SELF;

    LONG x = 0;
    LONG y = 0;
    LONG cx = 0;
    LONG cy = 0;
    if (FAILED(acc->accLocation(&x, &y, &cx, &cy, var_self))) {
        return false;
    }

    if (cy < kMinMsaaCaretHeight || cy > kMaxMsaaCaretHeight || cx < 0 || cx > kMaxMsaaCaretWidth) {
        return false;
    }
    if (x == 0 && y == 0 && cx == 0) {
        return false;
    }

    RECT rc{x, y, x + std::max(cx, kMinNormalizedWidth), y + cy};
    if (!NormalizeAndValidateCaretRect(rc, true)) {
        return false;
    }

    out.rect = rc;
    out.valid = true;
    out.is_editable = true;
    out.source = CaretSource::Msaa;
    out.hwnd = target_hwnd;
    return true;
}

bool TryMsaaCaretMulti(HWND caret_hwnd,
                       HWND focus_hwnd,
                       HWND fg_hwnd,
                       CaretResult& out) noexcept {
    HWND chrome_child = nullptr;
    HWND core_child = nullptr;
    if (fg_hwnd != nullptr) {
        chrome_child = FindWindowExW(fg_hwnd, nullptr, L"Chrome_RenderWidgetHostHWND", nullptr);
        core_child = FindWindowExW(fg_hwnd, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
    }

    const HWND candidates[5] = {
        caret_hwnd,
        focus_hwnd,
        fg_hwnd,
        chrome_child,
        core_child,
    };

    for (int i = 0; i < 5; ++i) {
        const HWND h = candidates[i];
        if (h == nullptr) {
            continue;
        }
        bool seen = false;
        for (int j = 0; j < i; ++j) {
            if (candidates[j] == h) {
                seen = true;
                break;
            }
        }
        if (seen) {
            continue;
        }
        if (TryMsaaCaretOnWindow(h, out)) {
            return true;
        }
    }

    return false;
}

struct UiaQueryResult {
    bool is_editable = false;
    bool has_rect = false;
    RECT rect{};
    HWND hwnd = nullptr;
};

UiaQueryResult QueryUiaFocusedElement(IUIAutomation* uia, HWND fallback_hwnd, bool need_rect) noexcept {
    UiaQueryResult res{};
    if (uia == nullptr) {
        return res;
    }

    ComPtr<IUIAutomationElement> elem;
    if (FAILED(uia->GetFocusedElement(elem.Put())) || !elem) {
        return res;
    }

    int elem_pid = 0;
    if (SUCCEEDED(elem->get_CurrentProcessId(&elem_pid)) &&
        static_cast<DWORD>(elem_pid) == GetCurrentProcessId()) {
        return res;
    }

    UIA_HWND native_hwnd = nullptr;
    if (SUCCEEDED(elem->get_CurrentNativeWindowHandle(&native_hwnd)) && native_hwnd != nullptr) {
        res.hwnd = reinterpret_cast<HWND>(native_hwnd);
    } else {
        res.hwnd = fallback_hwnd;
    }

    CONTROLTYPEID ctrl_type = 0;
    elem->get_CurrentControlType(&ctrl_type);
    const bool is_edit_ctrl = (ctrl_type == UIA_EditControlTypeId);
    const bool is_combobox_ctrl = (ctrl_type == UIA_ComboBoxControlTypeId);
    const bool is_doc_ctrl = (ctrl_type == UIA_DocumentControlTypeId);

    BOOL kb_focusable = FALSE;
    const bool is_keyboard_focusable =
        SUCCEEDED(elem->get_CurrentIsKeyboardFocusable(&kb_focusable)) && (kb_focusable != FALSE);

    bool has_value_pattern = false;
    bool value_is_readonly = false;
    {
        ComPtr<IUIAutomationValuePattern> val_pat;
        if (SUCCEEDED(elem->GetCurrentPatternAs(
                UIA_ValuePatternId,
                IID_IUIAutomationValuePattern,
                reinterpret_cast<void**>(val_pat.Put()))) &&
            val_pat) {
            BOOL is_ro = FALSE;
            if (SUCCEEDED(val_pat->get_CurrentIsReadOnly(&is_ro))) {
                has_value_pattern = true;
                value_is_readonly = (is_ro != FALSE);
            }
        }
    }

    bool has_caret_range = false;
    bool caret_is_active = false;
    bool text_range_readonly = false;

    ComPtr<IUIAutomationTextPattern2> text_pat2;
    if (SUCCEEDED(elem->GetCurrentPatternAs(
            UIA_TextPattern2Id,
            IID_IUIAutomationTextPattern2,
            reinterpret_cast<void**>(text_pat2.Put()))) &&
        text_pat2) {
        BOOL is_active = FALSE;
        ComPtr<IUIAutomationTextRange> caret_range;
        if (SUCCEEDED(text_pat2->GetCaretRange(&is_active, caret_range.Put())) && caret_range) {
            has_caret_range = true;
            caret_is_active = (is_active != FALSE);
            text_range_readonly = IsTextRangeReadOnly(caret_range.Get());
            if (need_rect) {
                res.has_rect = ExtractCaretRectFromRange(caret_range.Get(), res.rect);
            }
        }
    }

    if (need_rect && !res.has_rect) {
        ComPtr<IUIAutomationTextPattern> text_pat;
        IUIAutomationTextPattern* active_text_pat = text_pat2.Get();
        if (active_text_pat == nullptr) {
            if (SUCCEEDED(elem->GetCurrentPatternAs(
                    UIA_TextPatternId,
                    IID_IUIAutomationTextPattern,
                    reinterpret_cast<void**>(text_pat.Put()))) &&
                text_pat) {
                active_text_pat = text_pat.Get();
            }
        }

        if (active_text_pat != nullptr) {
            ComPtr<IUIAutomationTextRangeArray> selection;
            if (SUCCEEDED(active_text_pat->GetSelection(selection.Put())) && selection) {
                int len = 0;
                if (SUCCEEDED(selection->get_Length(&len)) && len > 0) {
                    ComPtr<IUIAutomationTextRange> first_range;
                    if (SUCCEEDED(selection->GetElement(0, first_range.Put())) && first_range) {
                        if (!has_caret_range) {
                            text_range_readonly = IsTextRangeReadOnly(first_range.Get());
                        }
                        res.has_rect = ExtractCaretRectFromRange(first_range.Get(), res.rect);
                    }
                }
            }
        }
    }

    if (has_value_pattern && value_is_readonly) {
        res.is_editable = false;
    } else if (text_range_readonly) {
        res.is_editable = false;
    } else if (is_edit_ctrl || is_combobox_ctrl) {
        res.is_editable = true;
    } else if (is_doc_ctrl) {
        res.is_editable = (has_caret_range && caret_is_active) ||
                          (has_value_pattern && !value_is_readonly);
    } else if ((has_caret_range && caret_is_active) ||
               (has_value_pattern && !value_is_readonly && is_keyboard_focusable)) {
        res.is_editable = true;
    } else {
        res.is_editable = false;
    }

    // Empty-input element rect fallback for compact single/multi-line inputs
    // (empty search bars, address bars, Telegram/Discord message boxes).
    // Never applied to huge full-page Document containers (height > 160).
    if (need_rect && res.is_editable && !res.has_rect &&
        (is_edit_ctrl || is_combobox_ctrl || (has_value_pattern && !value_is_readonly))) {
        RECT box{};
        if (SUCCEEDED(elem->get_CurrentBoundingRectangle(&box))) {
            if (std::abs(box.left) < kMaxSafeCoord && std::abs(box.top) < kMaxSafeCoord &&
                std::abs(box.right) < kMaxSafeCoord && std::abs(box.bottom) < kMaxSafeCoord) {
                const LONG width = box.right - box.left;
                const LONG height = box.bottom - box.top;
                if (width >= kMinCompactInputWidth &&
                    height >= kMinCompactInputHeight &&
                    height <= kMaxCompactInputHeight &&
                    IsOnAnyMonitor(box)) {
                    RECT synth{
                        box.left + 10,
                        box.top + 4,
                        box.left + 12,
                        std::min(box.bottom - 4, box.top + 28),
                    };
                    if (NormalizeAndValidateCaretRect(synth, false)) {
                        res.rect = synth;
                        res.has_rect = true;
                    }
                }
            }
        }
    }

    return res;
}

}  // namespace

POINT ComputePillPlacement(const RECT& caret_rect,
                           const RECT& monitor_work_area,
                           int pill_w,
                           int pill_h,
                           int offset_x,
                           int offset_y,
                           int shadow_pad) {
    int visual_x = static_cast<int>(caret_rect.left) - pill_w / 4 + offset_x;
    int visual_y = static_cast<int>(caret_rect.bottom) + offset_y;

    const int work_left = static_cast<int>(monitor_work_area.left);
    const int work_top = static_cast<int>(monitor_work_area.top);
    const int work_right = static_cast<int>(monitor_work_area.right);
    const int work_bottom = static_cast<int>(monitor_work_area.bottom);

    if (visual_y + pill_h > work_bottom) {
        const int above_y = static_cast<int>(caret_rect.top) - pill_h - offset_y;
        const int below_overflow = (visual_y + pill_h) - work_bottom;
        const int above_overflow = std::max(0, work_top - above_y);
        if (above_overflow < below_overflow) {
            visual_y = above_y;
        }
    }

    const int max_x = std::max(work_left, work_right - pill_w);
    const int max_y = std::max(work_top, work_bottom - pill_h);
    visual_x = std::clamp(visual_x, work_left, max_x);
    visual_y = std::clamp(visual_y, work_top, max_y);

    return POINT{visual_x - shadow_pad, visual_y - shadow_pad};
}

struct CaretResolver::Impl {
    ComPtr<IUIAutomation> uia;
    bool com_initialized = false;
};

CaretResolver::CaretResolver() : impl_(new Impl()) {}

CaretResolver::~CaretResolver() {
    Shutdown();
    delete impl_;
    impl_ = nullptr;
}

bool CaretResolver::Init() {
    if (impl_ == nullptr) {
        impl_ = new Impl();
    }
    if (impl_->uia) {
        return true;
    }

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (com_hr == S_OK || com_hr == S_FALSE) {
        impl_->com_initialized = true;
    } else if (com_hr != RPC_E_CHANGED_MODE) {
        return false;
    }

    HRESULT hr = CoCreateInstance(
        CLSID_CUIAutomation8,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IUIAutomation,
        reinterpret_cast<void**>(impl_->uia.Put()));
    if (FAILED(hr) || !impl_->uia) {
        hr = CoCreateInstance(
            CLSID_CUIAutomation,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_IUIAutomation,
            reinterpret_cast<void**>(impl_->uia.Put()));
    }

    if (FAILED(hr) || !impl_->uia) {
        impl_->uia.Reset();
        if (impl_->com_initialized) {
            CoUninitialize();
            impl_->com_initialized = false;
        }
        return false;
    }

    return true;
}

void CaretResolver::Shutdown() {
    if (impl_ == nullptr) {
        return;
    }
    impl_->uia.Reset();
    if (impl_->com_initialized) {
        CoUninitialize();
        impl_->com_initialized = false;
    }
}

CaretResult CaretResolver::Resolve(bool allow_mouse_fallback) {
    CaretResult result{};

    HWND fg_hwnd = GetForegroundWindow();
    DWORD fg_pid = 0;
    DWORD fg_tid = 0;
    bool own_process = false;

    if (fg_hwnd != nullptr) {
        fg_tid = GetWindowThreadProcessId(fg_hwnd, &fg_pid);
        own_process = (fg_pid == GetCurrentProcessId());
    }

    if (fg_hwnd != nullptr && fg_tid != 0 && !own_process) {
        HWND focus_hwnd = nullptr;
        HWND caret_hwnd = nullptr;

        // Layer 1: Win32 GetGUIThreadInfo (0 -> fg_tid -> CoreWindow child thread)
        if (TryWin32Caret(fg_hwnd, fg_tid, result, focus_hwnd, caret_hwnd)) {
            return result;
        }
        if (focus_hwnd == nullptr) {
            focus_hwnd = fg_hwnd;
        }

        // Layer 2: Multi-HWND MSAA OBJID_CARET probe
        if (TryMsaaCaretMulti(caret_hwnd, focus_hwnd, fg_hwnd, result)) {
            return result;
        }

        // Layer 3: UI Automation (TextPattern2 -> TextPattern -> compact empty-input fallback)
        if (impl_ != nullptr && impl_->uia) {
            const UiaQueryResult uia_res =
                QueryUiaFocusedElement(impl_->uia.Get(), focus_hwnd, true);
            if (uia_res.is_editable && uia_res.has_rect) {
                result.rect = uia_res.rect;
                result.valid = true;
                result.is_editable = true;
                result.source = CaretSource::Uia;
                result.hwnd = uia_res.hwnd;
                return result;
            }
        }
    }

    // Layer 4: Mouse fallback (only when explicitly allowed)
    if (allow_mouse_fallback) {
        POINT pt{};
        if (GetCursorPos(&pt)) {
            result.rect = RECT{pt.x, pt.y, pt.x + 1, pt.y + 20};
            result.valid = true;
            result.is_editable = false;
            result.source = CaretSource::MouseFallback;
            result.hwnd = own_process ? nullptr : fg_hwnd;
            return result;
        }
    }

    return result;
}

bool CaretResolver::IsForegroundEditable() {
    HWND fg_hwnd = GetForegroundWindow();
    if (fg_hwnd == nullptr) {
        return false;
    }

    DWORD fg_pid = 0;
    const DWORD fg_tid = GetWindowThreadProcessId(fg_hwnd, &fg_pid);
    if (fg_tid == 0 || fg_pid == GetCurrentProcessId()) {
        return false;
    }

    HWND focus_hwnd = nullptr;
    HWND caret_hwnd = nullptr;
    CaretResult dummy{};

    // Layer 1: Win32 caret present
    if (TryWin32Caret(fg_hwnd, fg_tid, dummy, focus_hwnd, caret_hwnd)) {
        return true;
    }
    if (focus_hwnd == nullptr) {
        focus_hwnd = fg_hwnd;
    }

    // Layer 2: Multi-HWND MSAA caret present
    if (TryMsaaCaretMulti(caret_hwnd, focus_hwnd, fg_hwnd, dummy)) {
        return true;
    }

    // Layer 3: UI Automation editability check
    if (impl_ != nullptr && impl_->uia) {
        const UiaQueryResult uia_res =
            QueryUiaFocusedElement(impl_->uia.Get(), focus_hwnd, false);
        return uia_res.is_editable;
    }

    return false;
}

}  // namespace bloblang
