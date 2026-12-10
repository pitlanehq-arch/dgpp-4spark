#pragma once
// Adaptive width for context-lookup verify passes.
//
// lookup_draft.hpp proposes a copied continuation at the block's own width.
// On a long verbatim copy (a file rewritten with a small edit, a quoted
// diff) the target accepts every row, and the pass's fixed cost is then
// spread over too few tokens. This policy widens the lookup pass while
// copies keep landing whole and narrows it as soon as one does not:
// 16 -> 32 -> 64 rows a pass, the pending token among them.
//
// The rule is the tiered prompt-lookup schedule of Outstandly's SparkEngine
// (github.com/outstandly/ergo-1.1t-4x-dgx-spark, MIT, src/models/ergo_model.cu),
// restated as a host-side policy with no device state:
//
//   * A cold entry needs a longer suffix match than a running copy does.
//   * A pass accepted whole raises the tier. A pass that accepts most of
//     its rows keeps the copy running a tier lower. A pass that accepts
//     few ends the copy, and one that accepts almost none also holds the
//     lookup off for a few passes, so prose that happens to repeat a short
//     phrase does not keep paying for wide passes.
//   * The top tier is taken only when the match has enough continuation to
//     fill most of it.
//
// Exactness is not at stake: the target decides every token whatever the
// width. The policy only chooses how many rows a pass spends.
//
// This header is the policy alone. The engine's verify block is kSpecRows
// (8) rows today, so nothing here is wired to a pass yet.
#include <algorithm>

namespace dgpp {

struct LookupWidthConfig {
  int base_rows = 16;        // a pass's rows on entry and after a partial hit
  int streak_rows = 32;      // after one pass accepted whole
  int max_rows = 64;         // after two or more
  int cold_match = 8;        // suffix-match length that starts a copy
  int streak_match = 6;      // suffix-match length that continues one
  int keep_accept = 8;       // accepted drafts that keep the copy running
  int hold_accept = 16;      // accepted drafts that keep a tier above the base
  int end_accept = 5;        // below this the copy ends with a cooldown
  int cooldown_passes = 2;   // passes the lookup sits out after a weak pass
  int cooldown_miss = 8;     // and after a pass that accepted fewer than three
  int max_fill_min = 48;     // continuation tokens the top tier needs
};

// What the next pass may ask of the lookup.
struct LookupWidthPlan {
  bool allowed = false;  // false: the lookup sits this pass out
  int min_match = 0;     // suffix-match length the scan must reach
  int max_drafts = 0;    // continuation tokens to propose at most (rows - 1)
};

class LookupWidthPolicy {
 public:
  LookupWidthPolicy() = default;
  explicit LookupWidthPolicy(const LookupWidthConfig& c) : c_(c) {}

  // The plan for the coming pass. Does not change state.
  LookupWidthPlan plan() const {
    LookupWidthPlan p;
    if (cooldown_ > 0) return p;
    p.allowed = true;
    p.min_match = streak_ ? c_.streak_match : c_.cold_match;
    p.max_drafts = tier_rows() - 1;
    return p;
  }

  // Trim a proposal of `available` continuation tokens to the tier it may
  // fill: the top tier only with enough text to be worth its rows.
  int drafts_for(int available) const {
    int rows = tier_rows();
    if (rows >= c_.max_rows && available < c_.max_fill_min) rows = std::min(rows, c_.streak_rows);
    return std::clamp(available, 0, rows - 1);
  }

  // A pass the lookup fed: `proposed` drafts verified, `accepted` of them taken.
  void fed(int proposed, int accepted) {
    if (proposed <= 0) return skipped();
    const bool whole = accepted >= proposed && proposed >= c_.base_rows - 1;
    if (whole) {
      streak_ = true;
      level_ = std::min(2, level_ + 1);
      cooldown_ = 0;
    } else if (accepted >= c_.keep_accept) {
      streak_ = true;
      level_ = accepted >= c_.hold_accept ? std::max(1, level_ - 1) : 0;
      cooldown_ = 0;
    } else if (accepted >= c_.end_accept) {
      streak_ = false;
      level_ = 0;
      cooldown_ = 0;
    } else {
      streak_ = false;
      level_ = 0;
      cooldown_ = accepted < 3 ? c_.cooldown_miss : c_.cooldown_passes;
    }
  }

  // A pass the lookup did not feed (no match, or sitting out).
  void skipped() {
    streak_ = false;
    level_ = 0;
    if (cooldown_ > 0) --cooldown_;
  }

  void reset() {
    streak_ = false;
    level_ = 0;
    cooldown_ = 0;
  }

  bool streak() const { return streak_; }
  int level() const { return level_; }
  int cooldown() const { return cooldown_; }
  // The rows of the current tier, the pending token among them.
  int tier_rows() const { return level_ <= 0 ? c_.base_rows : level_ == 1 ? c_.streak_rows : c_.max_rows; }

 private:
  LookupWidthConfig c_;
  bool streak_ = false;
  int level_ = 0;     // 0: base, 1: streak, 2: top
  int cooldown_ = 0;  // passes left to sit out
};

}  // namespace dgpp
