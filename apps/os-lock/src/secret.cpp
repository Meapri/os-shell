#include "secret.hpp"

#include <sys/mman.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace os_lock {
namespace {

constexpr size_t kPage = 4096;
static_assert(Secret::kMaxBytes < kPage);

bool isContinuation(char byte) {
    return (static_cast<unsigned char>(byte) & 0xC0) == 0x80;
}

} // namespace

Secret::~Secret() {
    release();
}

Secret::Secret(Secret &&other) noexcept
    : page_(std::exchange(other.page_, nullptr)), size_(std::exchange(other.size_, 0)) {}

Secret &Secret::operator=(Secret &&other) noexcept {
    if (this != &other) {
        release();
        page_ = std::exchange(other.page_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

void Secret::release() {
    if (!page_) return;
    clear();
    munmap(page_, kPage);
    page_ = nullptr;
}

bool Secret::append(std::string_view text) {
    if (text.size() > kMaxBytes - size_ || text.find('\0') != text.npos) return false;
    if (!page_) {
        void *page = mmap(nullptr, kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) return false;
        page_ = static_cast<char *>(page);
        // Best effort: RLIMIT_MEMLOCK may be used up
        mlock(page_, kPage);
        madvise(page_, kPage, MADV_DONTDUMP);
        madvise(page_, kPage, MADV_WIPEONFORK); // PAM's helpers get it from PAM
    }
    std::memcpy(page_ + size_, text.data(), text.size());
    size_ += text.size();
    return true;
}

bool Secret::removeLastCharacter() {
    if (size_ == 0) return false;
    const size_t end = size_;
    do --size_;
    while (size_ > 0 && isContinuation(page_[size_]));
    explicit_bzero(page_ + size_, end - size_);
    return true;
}

void Secret::clear() {
    if (page_) explicit_bzero(page_, kPage);
    size_ = 0;
}

size_t Secret::characters() const {
    return size_t(std::ranges::count_if(view(), [](char byte) { return !isContinuation(byte); }));
}

} // namespace os_lock
