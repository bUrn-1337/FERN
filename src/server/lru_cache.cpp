#include "lru_cache.h"

// ─── Constructor ─────────────────────────────────────────────────────────────

LRUCache::LRUCache(size_t capacity) : capacity_(capacity) {
    map_.reserve(capacity);
}

// ─── get ─────────────────────────────────────────────────────────────────────

std::optional<std::vector<uint8_t>> LRUCache::get(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = map_.find(key);
    if (it == map_.end()) {
        ++misses_;
        return std::nullopt;
    }

    ++hits_;
    // Move the accessed node to the front (most recently used).
    // std::list::splice does not invalidate iterators, so it->second remains
    // valid and map_ does not need updating.
    list_.splice(list_.begin(), list_, it->second);
    return it->second->second;   // Return a copy of the cached data
}

// ─── put ─────────────────────────────────────────────────────────────────────

void LRUCache::put(const std::string& key, std::vector<uint8_t> value) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = map_.find(key);
    if (it != map_.end()) {
        // Update value in-place and move to front.
        it->second->second = std::move(value);
        list_.splice(list_.begin(), list_, it->second);
        return;
    }

    // New entry — insert at front (most recently used position).
    list_.emplace_front(key, std::move(value));
    map_[key] = list_.begin();

    // Evict the LRU entry (back of list) if we've hit capacity.
    if (list_.size() > capacity_) {
        map_.erase(list_.back().first);
        list_.pop_back();
    }
}

// ─── invalidate ──────────────────────────────────────────────────────────────

void LRUCache::invalidate(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = map_.find(key);
    if (it == map_.end()) return;

    list_.erase(it->second);
    map_.erase(it);
}

// ─── stats ───────────────────────────────────────────────────────────────────

LRUCache::Stats LRUCache::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {hits_, misses_};
}
