#pragma once
#include <functional>
#include <mutex>
#include <stdexcept>
#include <utility>

// A caller-owned synchronization record for one native map handle. The host
// supplies the two effects explicitly; its lifetime must outlast all calls.
// The mutex serializes installation, cancellation and completion across threads.
struct CalendarMapOperation final {
    std::mutex mutex;
    void* handle = nullptr;
    bool installed = false, finished = false, cancellationRequested = false;
    std::function<void(void*)> cancel, release;
};

// Install once. A cancellation or completion that won the race consumes the
// returned handle immediately, outside the lock, through the supplied effect.
inline void installMapHandle(CalendarMapOperation& state, void* handle) {
    bool release = false, cancel = false;
    {
        std::lock_guard lock(state.mutex);
        if (state.installed) throw std::logic_error("Map handle was already installed");
        state.installed = true;
        if (state.finished) release = true;
        else if (state.cancellationRequested) cancel = true;
        else state.handle = handle;
    }
    if (release && handle) state.release(handle);
    if (cancel && handle) state.cancel(handle);
}

// Idempotently consume the handle as a cancellation; completion may still
// arrive later and must release its separate callback context exactly once.
inline void cancelMapOperation(CalendarMapOperation& state) {
    void* handle = nullptr;
    {
        std::lock_guard lock(state.mutex);
        if (state.finished || state.cancellationRequested) return;
        state.cancellationRequested = true; handle = std::exchange(state.handle, nullptr);
    }
    if (handle) state.cancel(handle);
}

// Idempotently retire the provider handle after its callback. Whichever of
// cancellation or completion obtains the handle first owns the sole effect.
inline void finishMapOperation(CalendarMapOperation& state) {
    void* handle = nullptr;
    {
        std::lock_guard lock(state.mutex);
        if (state.finished) return;
        state.finished = true; handle = std::exchange(state.handle, nullptr);
    }
    if (handle) state.release(handle);
}
