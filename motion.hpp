#pragma once
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <map>
#include <string>

namespace motion {
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
inline constexpr unsigned framesPerSecond = 144;

struct Track {
    double from = 0, target = 0;
    Time start{};
    int milliseconds = 0;

    double phase(Time now) const {
        if (milliseconds <= 0) return 1;
        const auto elapsed = std::chrono::duration<double, std::milli>(now - start).count();
        return std::clamp(elapsed / milliseconds, 0.0, 1.0);
    }
    double value(Time now) const {
        const double tail = 1 - phase(now);
        return target + (from - target) * tail * tail * tail;
    }
    bool running(Time now) const { return from != target && phase(now) < 1; }
    void snap(double next) { from = target = next; milliseconds = 0; }
    void set(double next, Time now, int duration) {
        if (!duration) { snap(next); return; }
        if (next == target) return;
        from = value(now);
        target = next;
        start = now;
        milliseconds = duration;
    }
};

struct Buffer {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ original = nullptr;
    std::uint32_t* pixels = nullptr;
    int width = 0, height = 0;
    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { clear(); }

    void clear() {
        if (dc && original) SelectObject(dc, original);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc = nullptr; bitmap = nullptr; original = nullptr; pixels = nullptr; width = height = 0;
    }
    bool ensure(HDC source, int w, int h) {
        if (dc && w == width && h == height) return true;
        clear();
        if (w <= 0 || h <= 0) return false;
        dc = CreateCompatibleDC(source);
        if (!dc) return false;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0};
        void* bits = nullptr;
        bitmap = CreateDIBSection(source, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap) { clear(); return false; }
        original = SelectObject(dc, bitmap);
        if (!original || original == HGDI_ERROR) {
            original = nullptr;
            clear();
            return false;
        }
        width = w;
        height = h;
        pixels = static_cast<std::uint32_t*>(bits);
        return true;
    }
    std::uint32_t* row(int y) const { return pixels + static_cast<size_t>(y) * width; }
};

inline void blendRow(std::uint32_t* out, const std::uint32_t* old, const std::uint32_t* next,
                     int width, unsigned oldWeight) {
    if (oldWeight == 0) { std::memcpy(out, next, width * sizeof *out); return; }
    if (oldWeight >= 256) { std::memcpy(out, old, width * sizeof *out); return; }
    const auto a = _mm_set1_epi16(static_cast<short>(oldWeight));
    const auto b = _mm_set1_epi16(static_cast<short>(256 - oldWeight));
    const auto zero = _mm_setzero_si128();
    int x = 0;
    for (; x + 4 <= width; x += 4) {
        const auto oldPixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(old + x));
        const auto newPixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(next + x));
        const auto low = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(oldPixels, zero), a),
            _mm_mullo_epi16(_mm_unpacklo_epi8(newPixels, zero), b)), 8);
        const auto high = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(oldPixels, zero), a),
            _mm_mullo_epi16(_mm_unpackhi_epi8(newPixels, zero), b)), 8);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), _mm_packus_epi16(low, high));
    }
    for (; x < width; ++x) {
        unsigned pixel = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            const auto value = (((old[x] >> shift) & 255u) * oldWeight + ((next[x] >> shift) & 255u) * (256 - oldWeight)) >> 8;
            pixel |= value << shift;
        }
        out[x] = pixel;
    }
}
struct FrameClock {
    HANDLE timer = nullptr;
    Time next{};
    unsigned rate = 0;
    bool queued = false;
    bool precise = false;
    FrameClock() = default;
    FrameClock(const FrameClock&) = delete;
    FrameClock& operator=(const FrameClock&) = delete;
    ~FrameClock() { close(); }

    void stop() {
        if (queued && timer) CancelWaitableTimer(timer);
        queued = false;
        rate = 0;
    }
    void close() {
        stop();
        if (timer) CloseHandle(timer);
        timer = nullptr;
        precise = false;
    }
    bool arm(unsigned desired, Time now) {
        if (!desired) { stop(); return true; }
        if (!timer) {
            constexpr DWORD access = TIMER_MODIFY_STATE | SYNCHRONIZE;
            timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, access);
            precise = timer != nullptr;
            if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, access);
            if (!timer) return false;
        }
        if (queued && rate == desired) return true;
        const auto period = std::chrono::round<Clock::duration>(std::chrono::duration<double>(1.0 / desired));
        if (rate != desired) next = now + period;
        else if (next <= now) next += period * ((now - next) / period + 1);
        rate = desired;
        using Units = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<LONGLONG>(1, std::chrono::ceil<Units>(next - now).count());
        queued = SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != FALSE;
        return queued;
    }
    void consume() { queued = false; }
    HANDLE waitHandle() const { return queued ? timer : nullptr; }
};

struct State {
    bool enabled = false, frameActive = false, ready = false;
    UINT fallbackInterval = 0;
    Time now{};
    Track page{1, 1}, rail, cpu, apply;
    std::map<std::wstring, Track> controls;
    std::wstring pressed;
    Buffer frame, previous, destination, background;
    bool destinationReady = false;
    int backgroundDpi = 0;
    FrameClock clock;
    RECT damage{};

    double sample(const std::wstring& id, double next, int duration, double initial) {
        if (!enabled) return next;
        auto [it, inserted] = controls.try_emplace(id);
        if (inserted) it->second.snap(initial);
        return update(it->second, next, duration);
    }
    double update(Track& track, double next, int duration) {
        track.set(next, now, enabled ? duration : 0);
        frameActive = frameActive || track.running(now);
        return track.value(now);
    }
};
}
