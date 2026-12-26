#pragma once

#include "rfl/audio/types.hpp"

#include <Windows.h>
#include <objbase.h>
#include <propidl.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <avrt.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <string_view>

namespace rfl::win {

using Microsoft::WRL::ComPtr;

class ComInitScope {
public:
    explicit ComInitScope(DWORD coinit = COINIT_MULTITHREADED) noexcept {
        hr_ = CoInitializeEx(nullptr, coinit);
        should_uninit_ = (hr_ == S_OK || hr_ == S_FALSE);
    }

    ~ComInitScope() noexcept {
        if (should_uninit_) {
            CoUninitialize();
        }
    }

    ComInitScope(const ComInitScope&) = delete;
    ComInitScope& operator=(const ComInitScope&) = delete;

    [[nodiscard]] bool ok() const noexcept {
        return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE;
    }

    [[nodiscard]] HRESULT hr() const noexcept { return hr_; }

private:
    HRESULT hr_ = E_FAIL;
    bool should_uninit_ = false;
};

class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE h) noexcept : handle_(h) {}
    ~UniqueHandle() noexcept { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }

    HANDLE release() noexcept {
        HANDLE h = handle_;
        handle_ = nullptr;
        return h;
    }

    void reset(HANDLE h = nullptr) noexcept {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = h;
    }

private:
    HANDLE handle_ = nullptr;
};

class PropVariantScope {
public:
    PropVariantScope() noexcept { PropVariantInit(&var_); }
    ~PropVariantScope() noexcept { PropVariantClear(&var_); }

    PropVariantScope(const PropVariantScope&) = delete;
    PropVariantScope& operator=(const PropVariantScope&) = delete;

    PROPVARIANT* get() noexcept { return &var_; }
    PROPVARIANT* operator&() noexcept { return &var_; }
    const PROPVARIANT& ref() const noexcept { return var_; }

private:
    PROPVARIANT var_{};
};

template <typename T>
class CoTaskMemScope {
public:
    CoTaskMemScope() noexcept = default;
    explicit CoTaskMemScope(T* p) noexcept : ptr_(p) {}
    ~CoTaskMemScope() noexcept { reset(); }

    CoTaskMemScope(const CoTaskMemScope&) = delete;
    CoTaskMemScope& operator=(const CoTaskMemScope&) = delete;

    T* get() const noexcept { return ptr_; }
    T** put() noexcept {
        reset();
        return &ptr_;
    }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    void reset(T* p = nullptr) noexcept {
        if (ptr_ != nullptr) {
            CoTaskMemFree(ptr_);
        }
        ptr_ = p;
    }

private:
    T* ptr_ = nullptr;
};

class MmcssScope {
public:
    explicit MmcssScope(const wchar_t* task_name = L"Pro Audio") noexcept {
        DWORD task_index = 0;
        handle_ = AvSetMmThreadCharacteristicsW(task_name, &task_index);
        if (handle_ != nullptr) {
            AvSetMmThreadPriority(handle_, AVRT_PRIORITY_CRITICAL);
        }
    }

    ~MmcssScope() noexcept {
        if (handle_ != nullptr) {
            AvRevertMmThreadCharacteristics(handle_);
        }
    }

    MmcssScope(const MmcssScope&) = delete;
    MmcssScope& operator=(const MmcssScope&) = delete;

    [[nodiscard]] bool active() const noexcept { return handle_ != nullptr; }

private:
    HANDLE handle_ = nullptr;
};

inline std::string wide_to_utf8(std::wstring_view ws) {
    if (ws.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), size, nullptr, nullptr);
    return out;
}

inline std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), size);
    return out;
}

inline std::string format_hresult(HRESULT hr) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
    return std::string(buf);
}

inline rfl::audio::AudioFormat parse_wave_format(const WAVEFORMATEX* wfx) noexcept {
    rfl::audio::AudioFormat fmt{};
    if (wfx == nullptr || wfx->nSamplesPerSec == 0 || wfx->nChannels == 0) {
        return fmt;
    }

    fmt.sample_rate = wfx->nSamplesPerSec;
    fmt.channels = wfx->nChannels;
    fmt.bytes_per_sample = wfx->wBitsPerSample / 8;
    fmt.block_align = wfx->nBlockAlign;
    fmt.valid_bits_per_sample = wfx->wBitsPerSample;

    if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wfx->wBitsPerSample == 32) {
        fmt.sample_format = rfl::audio::SampleFormat::Float32;
    } else if (wfx->wFormatTag == WAVE_FORMAT_PCM) {
        if (wfx->wBitsPerSample == 16) {
            fmt.sample_format = rfl::audio::SampleFormat::Pcm16;
        } else if (wfx->wBitsPerSample == 24) {
            fmt.sample_format = rfl::audio::SampleFormat::Pcm24Packed;
        } else if (wfx->wBitsPerSample == 32) {
            fmt.sample_format = rfl::audio::SampleFormat::Pcm32;
        }
    } else if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
        fmt.valid_bits_per_sample = ext->Samples.wValidBitsPerSample > 0
            ? ext->Samples.wValidBitsPerSample
            : wfx->wBitsPerSample;
        if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) && wfx->wBitsPerSample == 32) {
            fmt.sample_format = rfl::audio::SampleFormat::Float32;
        } else if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            if (wfx->wBitsPerSample == 16) {
                fmt.sample_format = rfl::audio::SampleFormat::Pcm16;
            } else if (wfx->wBitsPerSample == 24) {
                fmt.sample_format = rfl::audio::SampleFormat::Pcm24Packed;
            } else if (wfx->wBitsPerSample == 32) {
                fmt.sample_format = (fmt.valid_bits_per_sample == 24)
                    ? rfl::audio::SampleFormat::Pcm24In32
                    : rfl::audio::SampleFormat::Pcm32;
            }
        }
    }

    return fmt;
}

inline std::string json_escape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char hex[8]{};
                    std::snprintf(hex, sizeof(hex), "\\u%04x", c);
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

} // namespace rfl::win
