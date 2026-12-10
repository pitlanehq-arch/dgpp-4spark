// The adaptive lookup width (engine/lookup_width.hpp): the tier a copy
// climbs, what ends it, and the cooldown after a miss. Host only.
#include <stdexcept>
#include <string>

#include "common/test.hpp"
#include "engine/lookup_width.hpp"

namespace {
void require(bool cond, const std::string& what) {
  if (!cond) throw std::runtime_error(what);
}
}  // namespace

DGPP_TEST(lookup_width_cold_entry_is_the_base_tier) {
  dgpp::LookupWidthPolicy p;
  const dgpp::LookupWidthPlan plan = p.plan();
  require(plan.allowed, "a fresh policy allows the lookup");
  require(plan.min_match == 8, "a cold entry needs the long match");
  require(plan.max_drafts == 15, "the base tier is 16 rows, 15 drafts");
}

DGPP_TEST(lookup_width_whole_passes_climb_to_the_top) {
  dgpp::LookupWidthPolicy p;
  p.fed(15, 15);
  require(p.streak() && p.tier_rows() == 32, "one whole pass reaches 32 rows");
  require(p.plan().min_match == 6, "a running copy continues on the shorter match");
  p.fed(31, 31);
  require(p.tier_rows() == 64, "a second whole pass reaches 64 rows");
  p.fed(63, 63);
  require(p.tier_rows() == 64, "the top tier holds");
}

DGPP_TEST(lookup_width_short_whole_pass_does_not_climb) {
  // Seven of seven is a whole pass of a short proposal, not a full base
  // block: it keeps the copy at most, it does not widen it.
  dgpp::LookupWidthPolicy p;
  p.fed(7, 7);
  require(p.tier_rows() == 16, "a short proposal does not raise the tier");
}

DGPP_TEST(lookup_width_partial_pass_steps_down) {
  dgpp::LookupWidthPolicy p;
  p.fed(15, 15);
  p.fed(31, 31);
  p.fed(63, 20);
  require(p.streak() && p.tier_rows() == 32, "sixteen or more accepted keeps a tier above the base");
  p.fed(31, 9);
  require(p.streak() && p.tier_rows() == 16, "eight or more accepted keeps the copy at the base");
  p.fed(15, 6);
  require(!p.streak() && p.cooldown() == 0, "five to seven accepted ends the copy without a cooldown");
  require(p.plan().min_match == 8, "and the next entry is cold");
}

DGPP_TEST(lookup_width_miss_holds_the_lookup_off) {
  dgpp::LookupWidthPolicy p;
  p.fed(15, 1);
  require(!p.plan().allowed && p.cooldown() == 8, "a miss sits out eight passes");
  for (int i = 0; i < 7; ++i) p.skipped();
  require(!p.plan().allowed, "still out after seven");
  p.skipped();
  require(p.plan().allowed, "back after the eighth");

  dgpp::LookupWidthPolicy q;
  q.fed(15, 4);
  require(q.cooldown() == 2, "a weak pass sits out two");
}

DGPP_TEST(lookup_width_skipped_pass_ends_the_streak) {
  dgpp::LookupWidthPolicy p;
  p.fed(15, 15);
  p.skipped();
  require(!p.streak() && p.tier_rows() == 16, "a pass without a match drops to the base");
}

DGPP_TEST(lookup_width_top_tier_needs_enough_text) {
  dgpp::LookupWidthPolicy p;
  p.fed(15, 15);
  p.fed(31, 31);
  require(p.drafts_for(200) == 63, "plenty of text fills the top tier");
  require(p.drafts_for(48) == 48, "forty-eight is enough for it");
  require(p.drafts_for(40) == 31, "less falls back to the 32-row tier");
  require(p.drafts_for(0) == 0, "nothing to propose");
  dgpp::LookupWidthPolicy cold;
  require(cold.drafts_for(200) == 15, "a cold entry stays in the base tier");
}

DGPP_TEST(lookup_width_custom_tiers) {
  dgpp::LookupWidthConfig c;
  c.base_rows = 8;
  c.streak_rows = 16;
  c.max_rows = 32;
  c.max_fill_min = 24;
  dgpp::LookupWidthPolicy p(c);
  require(p.plan().max_drafts == 7, "the base tier follows the config");
  p.fed(7, 7);
  require(p.tier_rows() == 16, "a whole base block of the configured width climbs");
}
