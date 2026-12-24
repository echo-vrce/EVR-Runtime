// social/roster_cell.h: the friends list as every thread sees it. The worker hands in what it fetched, the game loop
// puts it in use once per frame, and anyone may read: a reader holds the list it got, which never changes, while newer
// ones replace it. Pure logic, PC and Quest (tests/social/test_roster_cell.cpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "social/social.h"

namespace evr_social {

class RosterCell {
 public:
  /// The list in use, never null.
  std::shared_ptr<const Roster> Get() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return current_;
  }

  /// A newly fetched list, put in use at the next Adopt. The caller keeps no reference to it.
  void Fetched(std::shared_ptr<Roster> roster) {
    const std::lock_guard<std::mutex> lock(mutex_);
    fetched_ = std::move(roster);
  }

  /// Drops a friend at the next Adopt.
  void Remove(std::uint64_t id) {
    const std::lock_guard<std::mutex> lock(mutex_);
    removals_.push_back(id);
  }

  void Adopt() {
    std::shared_ptr<const Roster> old;  // freed after the lock
    const std::lock_guard<std::mutex> lock(mutex_);
    if (fetched_ == nullptr && removals_.empty()) return;
    std::shared_ptr<Roster> next = fetched_ != nullptr ? std::move(fetched_) : std::make_shared<Roster>(*current_);
    fetched_ = nullptr;
    auto& all = next->friends_;
    for (const std::uint64_t id : removals_)
      all.erase(std::remove_if(all.begin(), all.end(), [id](const Friend& f) { return f.id == id; }), all.end());
    removals_.clear();
    old = std::move(current_);
    current_ = std::move(next);
  }

 private:
  mutable std::mutex mutex_;
  std::shared_ptr<const Roster> current_ = std::make_shared<Roster>();
  std::shared_ptr<Roster> fetched_;
  std::vector<std::uint64_t> removals_;
};

}  // namespace evr_social
