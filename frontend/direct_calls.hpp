#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "direct_calls.h"

namespace xd::direct {
// Runtime half of direct cross-chunk calls. A gate byte is open only while
// the chunk is verified and nothing could make the dispatcher treat an address
// in it differently: no interpreter range, host call, pending return or idle
// loop. Every chunk-state change updates the matching byte; any doubt closes
// gates until the next burst recomputes them.
class Gates {
  const XdDirectCalls* calls_ = nullptr;
  std::vector<std::uint32_t> starts_;
  std::vector<unsigned char> eligible_;
  bool dirty_ = true;

  void close_all() {
    if (calls_)
      std::memset(calls_->gate, 0, calls_->count);
  }

public:
  // Starts must be the module descriptor's chunk starts in order.
  bool attach(const XdDirectCalls* calls, std::vector<std::uint32_t> starts) {
    detach();
    if (!calls || calls->abi != XD_DIRECT_CALLS_ABI || !calls->gate || !calls->exceptions ||
        !calls->sync_mask || calls->count != starts.size() || starts.empty())
      return false;
    calls_ = calls;
    starts_ = std::move(starts);
    eligible_.assign(starts_.size(), 0);
    close_all();
    dirty_ = true;
    return true;
  }

  void detach() {
    close_all();
    calls_ = nullptr;
    starts_.clear();
    eligible_.clear();
    dirty_ = true;
  }

  bool attached() const { return calls_ != nullptr; }

  // A chunk has just been verified (true) or failed/invalidated (false).
  void set_verified(std::uint32_t index, bool verified) {
    if (calls_ && index < calls_->count)
      calls_->gate[index] = verified && eligible_[index] ? 1 : 0;
  }

  // Unknown state change: close everything and recompute at the next burst.
  void invalidate() {
    close_all();
    dirty_ = true;
  }

  // A host call may have queued a return hook here. Closing is permanent until
  // a full recompute, which queries the host's ranges again.
  void block(std::uint32_t address) {
    if (!calls_ || address < starts_.front())
      return;
    const auto i = std::upper_bound(starts_.begin(), starts_.end(), address) - starts_.begin() - 1;
    eligible_[i] = 0;
    calls_->gate[i] = 0;
  }

  // eligible(index) excludes chunks the dispatcher could treat specially;
  // verified(index) is the current SMC state. Both run only when dirty.
  template<class Eligible, class Verified>
  void refresh(const std::uint32_t* exceptions, std::uint32_t sync_mask, Eligible eligible,
               Verified verified) {
    if (!calls_ || !dirty_)
      return;
    *calls_->exceptions = exceptions;
    *calls_->sync_mask = sync_mask;
    for (std::uint32_t i = 0; i < calls_->count; ++i) {
      eligible_[i] = eligible(i) ? 1 : 0;
      calls_->gate[i] = eligible_[i] && verified(i) ? 1 : 0;
    }
    dirty_ = false;
  }
};

inline Gates gates;
}  // namespace xd::direct
