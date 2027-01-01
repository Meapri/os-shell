// A password in one page of its own: locked into memory, left out of core dumps and of child processes, never
// reallocated, and wiped when it is cleared, moved over or destroyed.
#pragma once

#include <cstddef>
#include <string_view>

namespace os_lock {

class Secret {
public:
    // PAM_MAX_RESP_SIZE without the terminator
    static constexpr size_t kMaxBytes = 511;

    Secret() = default;
    ~Secret();
    Secret(Secret &&other) noexcept;
    Secret &operator=(Secret &&other) noexcept;
    Secret(const Secret &) = delete;
    Secret &operator=(const Secret &) = delete;

    // All of the UTF-8 text, or none of it when it does not fit or there is no memory
    bool append(std::string_view text);
    bool removeLastCharacter();
    void clear();

    bool empty() const { return size_ == 0; }
    // Code points, which is what the field shows dots for
    size_t characters() const;
    const char *c_str() const { return page_ ? page_ : ""; }
    std::string_view view() const { return {c_str(), size_}; }

private:
    void release();

    char *page_ = nullptr; // zero-terminated
    size_t size_ = 0;
};

} // namespace os_lock
