#include "../../components/lv6_config_store/group_model.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

using lv6::GroupConfig;
using lv6::GroupsConfig;
using lv6::ZoneConfig;
using lv6::group_model::ValidateError;
using lv6::group_model::from_sync_to_zone;
using lv6::group_model::validate;

int main() {
  ZoneConfig zones[lv6::NUM_ZONES]{};
  zones[1].sync_to_zone = 0;  // Z2 → Z1
  zones[2].sync_to_zone = 0;  // Z3 → Z1
  GroupsConfig g = from_sync_to_zone(zones);
  assert(lv6::group_model::group_active(g.groups[0]));
  assert(g.groups[0].primary_loop == 0);
  assert((g.groups[0].member_mask & (1u << 1)) != 0);
  assert((g.groups[0].member_mask & (1u << 2)) != 0);

  bool faults[lv6::NUM_ZONES]{};
  assert(validate(g, faults) == ValidateError::OK);

  // Cycle / dual membership: make Z1 a member of another group while primary of first
  GroupsConfig bad = g;
  bad.groups[1].primary_loop = 3;
  std::strncpy(bad.groups[1].group_id, "g4", sizeof(bad.groups[1].group_id));
  bad.groups[1].member_mask = (1u << 0);  // Z1 is member elsewhere
  assert(validate(bad, faults) == ValidateError::MEMBER_IS_PRIMARY ||
         validate(bad, faults) == ValidateError::LOOP_IN_MULTIPLE);

  // Faulted primary rejected
  faults[0] = true;
  assert(validate(g, faults) == ValidateError::PRIMARY_FAULT);

  // Chain via sync conversion should star-resolve
  ZoneConfig chain[lv6::NUM_ZONES]{};
  chain[2].sync_to_zone = 1;
  chain[1].sync_to_zone = 0;
  GroupsConfig starred = from_sync_to_zone(chain);
  // Z3 and Z2 should end under primary 0
  bool found = false;
  for (uint8_t i = 0; i < lv6::MAX_GROUPS; i++) {
    if (!lv6::group_model::group_active(starred.groups[i]))
      continue;
    if (starred.groups[i].primary_loop == 0) {
      found = true;
      assert((starred.groups[i].member_mask & (1u << 1)) != 0);
      assert((starred.groups[i].member_mask & (1u << 2)) != 0);
    }
  }
  assert(found);

  // ua_scope: a group-scope learned UA is cleared where the group changed.
  {
    ZoneConfig z[lv6::NUM_ZONES]{};
    GroupsConfig before{};
    before.groups[0].primary_loop = 0;
    before.groups[0].member_mask = (1u << 1);
    std::strncpy(before.groups[0].group_id, "g1", sizeof(before.groups[0].group_id));
    for (int i = 0; i < 3; i++) {
      z[i].ua_learned_w_per_k = 40.0f;
      z[i].ua_learned_confidence = 0.8f;
      z[i].ua_learned_observed_days = 9;
      z[i].ua_learned_ts_epoch_s = 123;
    }
    z[0].ua_scope = z[1].ua_scope = lv6::UaScope::GROUP;  // grouped pair
    z[2].ua_scope = lv6::UaScope::LOOP;                   // single loop, own value
    assert(lv6::group_model::group_member_count(before, 1) == 2);
    assert(lv6::group_model::group_member_count(before, 2) == 1);

    // Unchanged groups: nothing cleared.
    assert(lv6::group_model::clear_group_ua_for_changed_loops(before, before, z) == 0);
    assert(z[0].ua_learned_w_per_k == 40.0f);

    // Z3 joins the group: the pair's old total no longer fits; Z3's loop value stays.
    GroupsConfig grown = before;
    grown.groups[0].member_mask |= (1u << 2);
    assert(lv6::group_model::clear_group_ua_for_changed_loops(before, grown, z) == 2);
    for (int i = 0; i < 2; i++) {
      assert(std::isnan(z[i].ua_learned_w_per_k) && std::isnan(z[i].ua_learned_confidence));
      assert(z[i].ua_learned_observed_days == 0 && z[i].ua_learned_ts_epoch_s == 0);
      assert(z[i].ua_scope == lv6::UaScope::LOOP);
    }
    assert(z[2].ua_learned_w_per_k == 40.0f && z[2].ua_scope == lv6::UaScope::LOOP);

    // Dissolved group: members with group scope are cleared too.
    z[0].ua_learned_w_per_k = 50.0f;
    z[0].ua_scope = lv6::UaScope::GROUP;
    GroupsConfig none{};
    assert(lv6::group_model::clear_group_ua_for_changed_loops(before, none, z) == 1);
    assert(std::isnan(z[0].ua_learned_w_per_k) && z[0].ua_scope == lv6::UaScope::LOOP);
  }

  // Stored layout: v7 appends ua_scope; a v6 blob (prefix) still matches, scope zero = loop.
  {
    static_assert(static_cast<uint8_t>(lv6::UaScope::LOOP) == 0, "old data must read as loop");
    static_assert(lv6::ZONE_CONFIG_V6_SIZE == offsetof(ZoneConfig, ua_scope), "v6 prefix");
    static_assert(lv6::ZONE_CONFIG_V6_SIZE < sizeof(ZoneConfig), "v7 is larger than v6");
    assert(lv6::zone_config_blob_is_current(lv6::ZONE_CONFIG_VERSION,
                                            sizeof(uint32_t) + sizeof(ZoneConfig) * lv6::NUM_ZONES));
    assert(lv6::zone_config_blob_is_v6(6, sizeof(uint32_t) + lv6::ZONE_CONFIG_V6_SIZE * lv6::NUM_ZONES));
    assert(!lv6::zone_config_blob_is_current(6, sizeof(uint32_t) + lv6::ZONE_CONFIG_V6_SIZE * lv6::NUM_ZONES));
    // The migration copies the v6 prefix into a default struct: every field survives.
    ZoneConfig old{};
    old.area_m2 = 17.0f; old.setpoint_c = 22.5f; old.ua_learned_w_per_k = 31.0f; old.tau_learned_h = 55.0f;
    old.solar_gain = 0.25f;
    ZoneConfig migrated{};
    std::memcpy(&migrated, &old, lv6::ZONE_CONFIG_V6_SIZE);
    assert(migrated.area_m2 == 17.0f && migrated.setpoint_c == 22.5f &&
           migrated.ua_learned_w_per_k == 31.0f && migrated.tau_learned_h == 55.0f &&
           migrated.solar_gain == 0.25f);
    assert(migrated.ua_scope == lv6::UaScope::LOOP);
    assert(std::strcmp(lv6::ua_scope_to_string(lv6::UaScope::GROUP), "group") == 0);
    lv6::UaScope sc{};
    assert(lv6::ua_scope_from_string("group", &sc) && sc == lv6::UaScope::GROUP);
    assert(!lv6::ua_scope_from_string("house", &sc));
  }

  std::puts("Group model tests passed.");
  return 0;
}
