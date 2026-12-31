#pragma once
// What the guest allocator knows about each buffer (size, format, usage, stride), looked up again when the composer gets
// the bare handle. The key must belong to one buffer alone: with a shared key every buffer had the size of the latest
// allocation, the host refused to import it and its layer stayed hidden. No Android dependencies, so
// buffer_registry_test.cpp runs it on any host.
#include <sys/stat.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

namespace rhbuf {

struct Key {
    uint64_t dev = 0, id = 0;
    auto operator<=>(const Key&) const = default;
};

// A dma-buf has an inode of its own. A device node's inode is shared by every buffer opened through it (the emulator:
// /dev/goldfish_address_space); there the handle's own fields name the buffer. gfxstream's cb_handle_t, 17 ints: pad,
// usage (2), mmapedOffset (2), bufferPtr (2), magic, hostHandle, ...; mmapedOffset is the buffer's place in the device.
// nullopt: nothing here tells this buffer from another one.
inline std::optional<Key> keyOf(int fd, const int32_t* ints, size_t n) {
    struct stat st{};
    if (fd < 0 || fstat(fd, &st) != 0) return std::nullopt;
    if (!S_ISCHR(st.st_mode)) return Key{uint64_t(st.st_dev), uint64_t(st.st_ino)};
    if (n == 17 && uint32_t(ints[7]) == 0xABFABF05u)
        return Key{uint64_t(st.st_rdev), uint64_t(uint32_t(ints[3])) | uint64_t(uint32_t(ints[4])) << 32};
    return std::nullopt;
}

// Nobody tells the allocator when a buffer is freed, so sizes must be dropped at some point: at most kMax of them are kept
// for buffers that no layer holds, and the one let go (or allocated) longest ago goes first. A buffer that a layer holds
// is never dropped, however many newer ones there are. What a layer let go is still needed when it comes back: the
// wallpaper loses its layer behind a large window. Hence the high number (192 bytes each on Android, 12.6 MB when full).
template <typename Desc, size_t kMax = 65536>
class Registry {
    struct Entry {
        Desc desc;
        uint32_t holds = 0;
        std::list<Key>::iterator age;   // valid while holds == 0
    };

  public:
    // A layer's hold on one buffer, given back when the slot is cleared, filled anew, or its layer goes.
    class Hold {
      public:
        Hold() = default;
        Hold(Registry* r, const Key& k) : reg_(r), key_(k) {}
        Hold(Hold&& o) noexcept : reg_(std::exchange(o.reg_, nullptr)), key_(o.key_) {}
        Hold& operator=(Hold&& o) noexcept {
            if (this != &o) {
                letGo();
                reg_ = std::exchange(o.reg_, nullptr);
                key_ = o.key_;
            }
            return *this;
        }
        ~Hold() { letGo(); }

      private:
        void letGo() {
            if (reg_) std::exchange(reg_, nullptr)->release(key_);
        }
        Registry* reg_ = nullptr;
        Key key_;
    };

    // false: the buffer cannot be identified, so nothing is stored and hold() will not guess.
    bool record(int fd, const int32_t* ints, size_t n, const Desc& desc) {
        const auto key = keyOf(fd, ints, n);
        if (!key) return false;
        std::lock_guard l(mu_);
        const auto [it, fresh] = map_.try_emplace(*key);
        it->second.desc = desc;
        if (fresh) {
            it->second.age = age_.insert(age_.end(), *key);
            trim();
        } else if (it->second.holds == 0) {   // a freed buffer's key in use again: the newest now
            age_.splice(age_.end(), age_, it->second.age);
        }
        return true;
    }
    // The size, and in `out` a hold on it. nullopt: not known (any more).
    std::optional<Desc> hold(int fd, const int32_t* ints, size_t n, Hold* out) {
        const auto key = keyOf(fd, ints, n);
        if (!key) return std::nullopt;
        std::optional<Desc> desc;
        {
            std::lock_guard l(mu_);
            const auto it = map_.find(*key);
            if (it == map_.end()) return std::nullopt;
            if (it->second.holds++ == 0) age_.erase(it->second.age);
            desc = it->second.desc;
        }
        *out = Hold(this, *key);   // outside the lock: the hold that was there is given back here
        return desc;
    }
    size_t size() {
        std::lock_guard l(mu_);
        return map_.size();
    }

  private:
    void release(const Key& key) {
        std::lock_guard l(mu_);
        const auto it = map_.find(key);
        if (it == map_.end() || --it->second.holds != 0) return;
        it->second.age = age_.insert(age_.end(), key);
        trim();
    }
    void trim() {
        if (age_.size() <= kMax) return;
        map_.erase(age_.front());
        age_.pop_front();
    }
    std::mutex mu_;
    std::map<Key, Entry> map_;
    std::list<Key> age_;   // the buffers no layer holds, the longest unused first
};

}  // namespace rhbuf
