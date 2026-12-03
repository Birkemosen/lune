#include "dynamic_balance.h"
#include "zone_area.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace lv6::dynamic_balance;

static void expect(bool cond, const char *msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL  %s\n", msg);
    std::exit(1);
  }
  std::printf("PASS  %s\n", msg);
}

static void expect_near(float a, float b, float tol, const char *msg) {
  if (std::fabs(a - b) > tol)
    std::fprintf(stderr, "      got %.4f, want %.4f\n", a, b);
  expect(std::fabs(a - b) <= tol, msg);
}

static float sum6(const float (&v)[6]) {
  float s = 0.0f;
  for (float x : v) s += x;
  return s;
}

static void test_load_factor() {
  const Params p{0.5f, 1.0f, 0.0f};
  expect_near(load_factor(20.0f, 21.0f, p), 1.0f, 1e-4f, "load: one band below target → 1");
  expect_near(load_factor(20.5f, 21.0f, p), 1.0f, 1e-4f, "load: exactly one band below → 1");
  expect_near(load_factor(22.0f, 21.0f, p), G_MIN, 1e-4f, "load: target + margin → G_MIN");
  expect_near(load_factor(23.0f, 21.0f, p), G_MIN, 1e-4f, "load: hotter still → G_MIN");
  const float at_target = G_MIN + (1.0f / 1.5f) * (1.0f - G_MIN);
  expect_near(load_factor(21.0f, 21.0f, p), at_target, 1e-4f, "load: at target, linear");
  expect_near(load_factor(NAN, 21.0f, p), 1.0f, 1e-4f, "load: no temperature → 1");
  expect(load_factor(21.2f, 21.0f, p) < load_factor(21.1f, 21.0f, p), "load: falls as the room warms");

  // Touch: a room on another manifold is cold → G_MIN already at the target.
  Params y{0.5f, 0.3f, 0.0f};
  y.yield_at_target = true;
  expect_near(load_factor(22.0f, 22.0f, y), G_MIN, 1e-4f, "yield: at target → G_MIN");
  expect_near(load_factor(22.2f, 22.0f, y), G_MIN, 1e-4f, "yield: above target → G_MIN");
  expect_near(load_factor(21.9f, 22.0f, y), G_MIN + 0.2f * (1.0f - G_MIN), 1e-4f, "yield: 0.1 below, linear");
  expect_near(load_factor(21.5f, 22.0f, y), 1.0f, 1e-4f, "yield: one band below → 1");
  y.yield_at_target = false;
  expect(load_factor(22.0f, 22.0f, y) > 0.5f, "no yield: at target keeps about half load");
}

static void test_closed_latch() {
  const Params p{0.5f, 1.0f, 0.0f};
  // Limit = 21 + 1.0 = 22.0: the margin counts from the target, not the band's edge
  expect(!update_closed(false, 22.0f, 21.0f, p), "latch: at the limit stays open");
  expect(update_closed(false, 22.1f, 21.0f, p), "latch: above the limit closes");
  expect(update_closed(false, 22.6f, 21.0f, p), "latch: target + band + margin is well past the limit");
  expect(update_closed(true, 21.8f, 21.0f, p), "latch: stays closed inside the hysteresis");
  expect(!update_closed(true, 21.6f, 21.0f, p), "latch: reopens 0.3 below the limit");
  const Params absorb{0.5f, 1.0f, 1.0f};
  expect(!update_closed(false, 22.5f, 21.0f, absorb), "latch: absorb band raises the limit");
  expect(update_closed(false, 23.1f, 21.0f, absorb), "latch: absorb limit = target + margin + band");
  expect(!update_closed(true, NAN, 21.0f, p), "latch: no temperature → open");
}

// Ground floor priors from a real manifold (design share incl. learned correction).
static const float SHARES[6] = {0.35f, 0.315f, 0.67f, 0.85f, 1.0f, 0.24f};

static void make_loops(Loop (&loops)[6], const float (&temps)[6], float sp) {
  for (int i = 0; i < 6; i++) {
    loops[i].enabled = true;
    loops[i].design_share = SHARES[i];
    loops[i].house_balance = 1.0f;
    loops[i].temp_c = temps[i];
    loops[i].setpoint_c = sp;
    loops[i].max_opening_pct = 100.0f;
    loops[i].curve = {0.0f, 100.0f};  // linear: openings read as relative flow
  }
}

static void test_all_cold_is_static_balance() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {20, 20, 20, 20, 20, 20};
  make_loops(loops, temps, 21.0f);
  bool closed[6]{};
  float open[6], q[6];
  const Result r = distribute(loops, p, closed, open, q);
  expect_near(r.q_ref, 3.425f, 1e-3f, "static: Q_ref = Σ shares");
  expect_near(sum6(q), r.q_ref, 1e-3f, "static: total equals Q_ref");
  expect_near(open[4], 100.0f, 0.01f, "static: index loop fully open");
  expect_near(open[3], 85.0f, 0.01f, "static: others at their design share");
  expect_near(open[5], 24.0f, 0.01f, "static: smallest at its share");
}

static void test_warm_rooms_give_flow_to_cold() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  // Kontor cold, everyone else 0.8 above target.
  const float temps[6] = {20.0f, 21.8f, 21.8f, 21.8f, 21.8f, 21.8f};
  make_loops(loops, temps, 21.0f);
  bool closed[6]{};
  float open[6], q[6];
  const Result r = distribute(loops, p, closed, open, q);
  expect_near(r.load, 1.0f, 1e-4f, "redistribute: a cold room keeps the manifold at full load");
  expect_near(open[0], 100.0f, 0.01f, "redistribute: cold room takes up to full flow");
  const float g = load_factor(21.8f, 21.0f, p);
  for (int i = 1; i < 6; i++)
    expect_near(q[i], std::max(SHARES[i] * g, Q_MIN), 1e-3f,
                "redistribute: warm rooms keep their share × load, not the cold room's surplus");
  expect(sum6(q) < r.q_ref, "redistribute: what the cold room cannot take is not passed on");
}

static void test_closed_flow_goes_to_others() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {21.0f, 21.0f, 21.0f, 21.0f, 23.0f, 21.0f};  // index overheated
  make_loops(loops, temps, 21.0f);
  bool closed[6]{};
  for (int i = 0; i < 6; i++)
    closed[i] = update_closed(closed[i], loops[i].temp_c, loops[i].setpoint_c, p);
  float open[6], q[6];
  const Result r = distribute(loops, p, closed, open, q);
  expect(closed[4], "closed: overheated index loop latched");
  expect_near(open[4], 0.0f, 1e-4f, "closed: no flow in the overheated loop");
  expect_near(r.load, load_factor(21.0f, 21.0f, p), 1e-4f, "closed: load = the neediest open room");
  expect_near(sum6(q), r.q_ref * r.load, 1e-3f, "closed: the others carry the manifold's flow");
  expect(q[3] > 0.85f * r.load + 0.05f, "closed: the next loop gets more than its own share");
}

static void test_closed_flow_skips_warm_rooms() {
  // Stueetage 2026-11-05 01:00: five rooms closed, Bad open at target + 1.0 (limit 23.0).
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {23.4f, 23.9f, 23.4f, 23.3f, 23.4f, 23.0f};
  make_loops(loops, temps, 22.0f);
  bool closed[6]{};
  for (int i = 0; i < 6; i++)
    closed[i] = update_closed(closed[i], loops[i].temp_c, loops[i].setpoint_c, p);
  float open[6], q[6];
  const Result r = distribute(loops, p, closed, open, q);
  expect(!closed[5] && closed[0] && closed[4], "warm rest: only Bad stays open");
  expect_near(q[5], std::max(SHARES[5] * G_MIN, Q_MIN), 1e-3f, "warm rest: Bad keeps its own share × load (min Q_MIN), not the closed loops' flow");
  expect_near(r.q_target, SHARES[5] * G_MIN, 1e-3f, "warm rest: the target counts only the open loop");
}

static void test_warm_manifold_throttles() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  // Every room above target (a warm floor): the manifold passes less in total.
  const float temps[6] = {22.6f, 22.5f, 22.8f, 23.2f, 22.9f, 23.0f};
  make_loops(loops, temps, 22.0f);
  bool closed[6]{};
  float open[6], q[6];
  const Result r = distribute(loops, p, closed, open, q);
  expect_near(r.load, load_factor(22.5f, 22.0f, p), 1e-4f, "warm floor: load = the coolest room");
  expect(r.load < 0.6f, "warm floor: well below full load");
  for (int i = 0; i < 6; i++)
    expect_near(q[i], std::max(SHARES[i] * load_factor(temps[i], 22.0f, p), Q_MIN), 1e-3f,
                "warm floor: every room at its share × its own load");
  expect(sum6(q) <= r.q_ref * r.load + Q_MIN, "warm floor: total at most Q_ref × load (+ the Q_MIN floor)");
  expect(open[4] < 100.0f, "warm floor: index loop no longer fully open");
  for (int i = 0; i < 6; i++)
    expect(open[i] > 0.0f, "warm floor: every loop keeps flow");
}

static void test_never_all_closed() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {23.5f, 23.0f, 24.0f, 23.2f, 23.8f, 23.1f};
  make_loops(loops, temps, 21.0f);
  bool closed[6];
  for (bool &c : closed) c = true;
  float open[6], q[6];
  distribute(loops, p, closed, open, q);
  int open_count = 0;
  for (int i = 0; i < 6; i++)
    if (open[i] > 0.0f) open_count++;
  expect(open_count == 1, "all hot: exactly one loop stays open");
  expect(open[1] > 0.0f, "all hot: the one nearest its limit");
}

static void test_house_balance_and_caps() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {20, 20, 20, 20, 20, 20};
  make_loops(loops, temps, 21.0f);
  for (Loop &l : loops) l.house_balance = 0.5f;
  bool closed[6]{};
  float open[6], q[6];
  Result r = distribute(loops, p, closed, open, q);
  expect_near(r.q_ref, 3.425f * 0.5f, 1e-3f, "house balance: lowers the manifold's total");
  expect_near(open[4], 50.0f, 0.01f, "house balance: index at half");

  make_loops(loops, temps, 21.0f);
  loops[4].max_opening_pct = 80.0f;
  loops[5].design_share = 0.02f;
  r = distribute(loops, p, closed, open, q);
  expect_near(open[4], 80.0f, 0.01f, "cap: max opening respected");
  expect_near(open[5], 100.0f * Q_MIN, 0.01f, "floor: an open loop never below Q_MIN");

  loops[2].enabled = false;
  r = distribute(loops, p, closed, open, q);
  expect_near(open[2], 0.0f, 1e-4f, "disabled: no flow");
}

static void test_valve_curve() {
  using namespace lv6::valve_curve;
  const Curve c{8.0f, 40.0f};
  expect_near(flow_fraction(5.0f, c), 0.0f, 1e-6f, "curve: no flow below start");
  expect_near(flow_fraction(24.0f, c), 0.5f, 1e-6f, "curve: linear between start and full");
  expect_near(flow_fraction(70.0f, c), 1.0f, 1e-6f, "curve: full flow above full");
  expect_near(opening_for(0.5f, c), 24.0f, 1e-4f, "curve: inverse");
  expect_near(opening_for(0.0f, c), 0.0f, 1e-6f, "curve: zero flow is closed");
  expect_near(opening_for(1.5f, c), 40.0f, 1e-4f, "curve: q above 1 stops at full");
  // The fixed model: a heating loop opens at least MIN_HEAT_OPEN_PCT, linear to 100 %.
  expect_near(opening_for(0.01f), MIN_HEAT_OPEN_PCT + 0.9f, 1e-3f, "model: smallest flow opens past the minimum");
  expect_near(opening_for(1.0f), 100.0f, 1e-4f, "model: full flow is the pin's full travel");
  expect_near(flow_fraction(55.0f), 0.5f, 1e-4f, "model: linear between the minimum and 100 %");
  // Laura, 1. sal 2026-11-13: 51 % of 1767 counts measured 1.0 mm.
  expect_near(opening_mm(51.0f, 1767.0f), 0.99f, 0.02f, "model: 51 % of Laura's travel is 1.0 mm");
  expect(std::isnan(opening_mm(51.0f, 0.0f)), "model: no learned travel, no mm");
}

static void test_distribute_through_curve() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {20, 20, 20, 20, 20, 20};
  make_loops(loops, temps, 21.0f);
  for (Loop &l : loops) l.curve = {8.0f, 40.0f};  // 8 → 40 %, independent of the default
  bool closed[6]{};
  float open[6], q[6];
  distribute(loops, p, closed, open, q);
  expect_near(open[4], 8.0f + 1.1f * 32.0f, 0.01f, "curve: index loop at 110 % on its curve, not 100 %");
  expect_near(open[3], 8.0f + 0.85f * 32.0f, 0.01f, "curve: share mapped through the curve");
  expect(open[5] > 8.0f, "curve: smallest loop above where flow starts");

  // Warm manifold: small flows stay above the start of the curve.
  const float warm[6] = {22.6f, 22.5f, 22.8f, 23.2f, 22.9f, 23.0f};
  make_loops(loops, warm, 22.0f);
  for (Loop &l : loops) l.curve = {8.0f, 40.0f};
  distribute(loops, p, closed, open, q);
  for (int i = 0; i < 6; i++)
    expect(open[i] >= 8.0f + Q_MIN * 32.0f - 1e-3f, "curve: warm loop keeps real flow");

  // Max opening below full flow caps the loop's flow.
  make_loops(loops, temps, 21.0f);
  for (Loop &l : loops) l.curve = {8.0f, 40.0f};
  loops[4].max_opening_pct = 24.0f;
  distribute(loops, p, closed, open, q);
  expect_near(q[4], 0.5f, 1e-3f, "curve: max opening 24 % caps the loop at half flow");
  expect_near(open[4], 24.0f, 0.01f, "curve: and the valve at 24 %");
  // Max opening above full flow does not cap.
  loops[4].max_opening_pct = 80.0f;
  distribute(loops, p, closed, open, q);
  expect_near(q[4], 1.0f, 1e-3f, "curve: max opening above full flow is no cap");
}

static void test_zone_area() {
  using namespace lv6::zone_area;
  lv6::ZoneConfig z[lv6::NUM_ZONES];
  expect(z[0].area_m2 == 0.0f && !is_set(z[0].area_m2), "area: a new zone has no area");
  expect_near(fallback(z), FALLBACK_M2, 1e-4f, "area: no areas anywhere → fallback");
  z[0].area_m2 = 20.0f;
  z[1].area_m2 = 10.0f;
  z[2].area_m2 = 40.0f;
  z[2].enabled = false;
  expect_near(fallback(z), 15.0f, 1e-4f, "area: mean of the enabled zones that have one");
  fill_unset(z);
  expect_near(z[3].area_m2, 15.0f, 1e-4f, "area: unset zone gets the mean");
  expect_near(z[0].area_m2, 20.0f, 1e-4f, "area: a set area is kept");
}

static void test_heat_moving() {
  // 1. sal 2026-11-07 afternoon: Stue Repo in the sun far over its limit, supply 25 C
  // from the buffer, Josephine below target.
  Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {22.3f, 22.4f, 22.6f, 30.5f, 22.5f, 22.5f};
  make_loops(loops, temps, 22.5f);
  bool closed[6]{};
  for (int i = 0; i < 6; i++)
    closed[i] = update_closed(closed[i], loops[i].temp_c, loops[i].setpoint_c, p);
  float open0[6], q0[6], open[6], q[6];
  bool closed0[6];
  for (int i = 0; i < 6; i++) closed0[i] = closed[i];
  distribute(loops, p, closed0, open0, q0);  // no supply temperature: no heat moving
  p.supply_c = 25.0f;
  bool moving[6]{};
  const Result r = distribute(loops, p, closed, open, q, moving);
  expect(closed[3] && moving[3] && r.moving == 1, "moving: the sunny room's loop reopens");
  expect_near(q[3], SHARES[3], 1e-3f, "moving: it gets its balanced share");
  for (int i = 0; i < 6; i++)
    if (i != 3)
      expect_near(q[i], q0[i], 1e-4f, "moving: the other loops keep their flows");

  // Hysteresis: 0.4 K below keeps it moving, but does not start it.
  loops[3].temp_c = 25.4f;
  distribute(loops, p, closed, open, q, moving);
  expect(closed[3] && moving[3], "moving: holds above on − MOVE_HYST_K");
  expect(!update_moving(false, 25.4f, 25.0f), "moving: does not start below MOVE_ON_K");
  expect(!update_moving(true, 25.15f, 25.0f), "moving: stops below on − MOVE_HYST_K");
  expect(update_moving(false, 25.0f, 25.0f, 0.0f), "moving: threshold 0 starts at equal temperatures");
  expect(!update_moving(false, 25.9f, 25.0f, 1.0f), "moving: threshold 1 waits for 1 K");

  // No room wants heat: nothing moves.
  const float warm[6] = {23.5f, 23.4f, 23.6f, 30.5f, 23.5f, 23.5f};
  make_loops(loops, warm, 22.5f);
  bool c2[6]{}, m2[6]{};
  for (int i = 0; i < 6; i++)
    c2[i] = update_closed(c2[i], loops[i].temp_c, loops[i].setpoint_c, p);
  const Result r2 = distribute(loops, p, c2, open, q, m2);
  expect(r2.moving == 0 && q[3] == 0.0f, "moving: not while every room is warm");
}

static void test_idle_static_balance() {
  // Heat source idle: open loops at or below target at their design share; a warm room at
  // its share × load factor (1. sal 2026-11-13: Stue Repo 1.4 K warm at 100 %).
  Params p{0.5f, 1.0f, 0.0f};
  p.idle = true;
  p.supply_c = 30.0f;  // buffer still warm after a charge
  Loop loops[6];
  const float temps[6] = {21.0f, 22.4f, 22.9f, 25.0f, 22.0f, 22.9f};
  make_loops(loops, temps, 22.0f);
  bool closed[6]{}, moving[6]{};
  for (int i = 0; i < 6; i++)
    closed[i] = update_closed(closed[i], loops[i].temp_c, loops[i].setpoint_c, p);
  float open[6], q[6];
  distribute(loops, p, closed, open, q, moving);
  for (int i = 0; i < 6; i++) {
    if (i == 3)
      continue;
    if (temps[i] > 22.0f)
      expect_near(q[i], std::max(SHARES[i] * load_factor(temps[i], 22.0f, p), Q_MIN), 1e-3f,
                  "idle: a warm room at its share × load factor");
    else  // what the warm rooms no longer take goes to the rooms that want it
      expect(q[i] >= SHARES[i] - 1e-3f && q[i] <= 1.0f + 1e-3f, "idle: a cold room at least at its design share");
  }
  expect(q[5] < SHARES[5] * 0.5f, "idle: 0.9 K warm takes well under half its share");
  expect(closed[3] && !moving[3] && q[3] == 0.0f, "idle: a warm room stays closed while the water would heat it");

  // The buffer has cooled below the warm room: it moves heat even with no cold room.
  const float warm[6] = {22.8f, 22.9f, 22.7f, 25.0f, 22.6f, 22.8f};
  make_loops(loops, warm, 22.0f);
  p.supply_c = 23.5f;
  bool c2[6]{}, m2[6]{};
  for (int i = 0; i < 6; i++)
    c2[i] = update_closed(c2[i], loops[i].temp_c, loops[i].setpoint_c, p);
  distribute(loops, p, c2, open, q, m2);
  expect(c2[3] && m2[3], "idle: moves heat without a cold room");
  expect_near(q[3], SHARES[3], 1e-3f, "idle: the moving loop at its design share");
  expect_near(q[4], std::max(SHARES[4] * load_factor(22.6f, 22.0f, p), Q_MIN), 1e-3f,
              "idle: warm open rooms at their share × load factor");
}

static void test_short_loop_share_cap() {
  // 1. sal 2026-11-13 (heat pump running): Soveværelse closed, the long loops cold at 100 %;
  // the rest of the target landed on Toilet (share 0.15) at 92 %, ΔT 1.4 K.
  const Params p{0.5f, 1.0f, 0.0f};
  const float shares[6] = {0.88f, 0.88f, 0.15f, 1.0f, 1.0f, 1.0f};
  const float temps[6] = {21.3f, 18.9f, 20.5f, 23.0f, 22.5f, 22.3f};
  const float sps[6] = {22.0f, 22.0f, 22.0f, 23.0f, 23.0f, 21.0f};
  Loop loops[6];
  make_loops(loops, temps, 22.0f);
  for (int i = 0; i < 6; i++) {
    loops[i].design_share = shares[i];
    loops[i].setpoint_c = sps[i];
  }
  bool closed[6]{false, false, false, false, false, true};  // Soveværelse closed, as live
  float open[6], q[6];
  const Result r = distribute(loops, p, closed, open, q);
  expect_near(q[2], 0.15f * SHARE_OVER_MAX, 1e-3f, "share cap: Toilet at most 1.25 × its share");
  expect(open[1] >= 99.9f && open[0] >= 99.9f, "share cap: the cold long loops still at full flow");
  expect(r.q_total < r.q_target, "share cap: the manifold passes less rather than overfeed a short loop");
}

static void test_full_flow_margin() {
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {20, 20, 20, 20, 20, 20};
  make_loops(loops, temps, 21.0f);
  loops[4].curve = {2.5f, 27.5f};  // Stue Repo
  bool closed[6]{};
  float open[6], q[6];
  distribute(loops, p, closed, open, q);
  expect_near(q[4], 1.0f, 1e-4f, "full margin: index loop at full flow");
  expect_near(open[4], 2.5f + 1.1f * 25.0f, 1e-3f, "full margin: opens to 110 % on its curve");
  loops[4].max_opening_pct = 29.0f;
  distribute(loops, p, closed, open, q);
  expect_near(open[4], 29.0f, 1e-3f, "full margin: never past the max opening");
}

static void test_group_shares_pooled() {
  // Stue Repo (Z4) and Stue (Z5) in one sync group: the room's mean temperature for both,
  // learned shares 0.95 and 0.55. Pooled, they share one share and open alike; the group was
  // the index loop, so all shares are scaled back until it is 0.95 again.
  const Params p{0.5f, 1.0f, 0.0f};
  Loop loops[6];
  const float temps[6] = {22.2f, 20.9f, 21.2f, 22.2f, 22.2f, 21.0f};
  make_loops(loops, temps, 22.0f);
  loops[3].setpoint_c = loops[4].setpoint_c = 23.0f;
  loops[3].design_share = 0.95f;
  loops[4].design_share = 0.55f;
  const float other = loops[0].design_share;
  const int8_t root[6] = {0, 1, 2, 3, 3, 5};
  pool_group_shares(loops, root);
  expect_near(loops[3].design_share, 0.95f, 1e-4f, "group: primary gets the members' mean share, scaled to the index share");
  expect_near(loops[4].design_share, 0.95f, 1e-4f, "group: member gets the same share");
  expect_near(loops[0].design_share, other * 0.95f / 0.75f, 1e-5f, "group: loops outside the group keep their ratio");
  bool closed[6]{};
  float open[6], q[6];
  distribute(loops, p, closed, open, q);
  expect_near(open[3], open[4], 0.01f, "group: both loops open alike");
  // A disabled member is left out of the pool.
  loops[4].enabled = false;
  loops[3].design_share = 0.9f;
  pool_group_shares(loops, root);
  expect_near(loops[3].design_share, 0.9f, 1e-6f, "group: one enabled member keeps its own share");
}

static void test_group_pool_keeps_index_share() {
  // 1. sal 2026-11-17: Stue Repo (1.0, the index loop) and Stue (0.51) pooled to 0.755 left
  // nothing at full flow; Soveværelse (0.34) 0.8 K cold sat at 42 %. Scaled back, the group
  // keeps 1.0 and the others rise with it.
  Loop loops[6];
  const float temps[6] = {22.1f, 21.2f, 22.2f, 22.0f, 22.0f, 20.2f};
  make_loops(loops, temps, 22.0f);
  const float shares[6] = {0.20f, 0.56f, 0.05f, 1.0f, 0.51f, 0.34f};
  for (int i = 0; i < 6; i++) loops[i].design_share = shares[i];
  const int8_t root[6] = {0, 1, 2, 3, 3, 5};
  pool_group_shares(loops, root);
  expect_near(loops[3].design_share, 1.0f, 1e-4f, "group pool: the index group keeps share 1");
  expect_near(loops[4].design_share, 1.0f, 1e-4f, "group pool: both members at 1");
  expect_near(loops[5].design_share, 0.34f / 0.755f, 1e-3f, "group pool: the others scale with it");
  loops[3].setpoint_c = loops[4].setpoint_c = 23.0f;
  loops[5].setpoint_c = 21.0f;
  bool closed[6]{};
  float open[6], q[6];
  distribute(loops, Params{0.5f, 1.0f, 0.0f}, closed, open, q);
  expect(q[3] >= 0.999f && q[4] >= 0.999f, "group pool: the cold group at full flow");
  expect(q[5] > 0.44f, "group pool: Soveværelse gets its balanced flow, not 0.755 of it");
}

static void test_rising_room_lead() {
  // Lead: a rising room is taken one floor lag ahead, capped; steady or falling as measured.
  expect_near(lead_temp_c(22.4f, 0.2f, 1.95f), 22.79f, 1e-3f, "lead: 0.2 C/h × 1.95 h ahead");
  expect_near(lead_temp_c(22.4f, 1.0f, 1.95f), 22.4f + MAX_LEAD_C, 1e-4f, "lead: capped at MAX_LEAD_C");
  expect_near(lead_temp_c(22.4f, -0.3f, 1.95f), 22.4f, 1e-4f, "lead: falling room as measured");
  expect_near(lead_temp_c(22.4f, NAN, 1.95f), 22.4f, 1e-4f, "lead: no trend yet as measured");

  // Stueetage 2026-11-19: target 22.0, margin 0.8 → limit 22.8. Hobbyrum at 22.5 rising
  // 0.2 C/h with a 1.95 h floor closes now instead of at 22.9 (it then rose to 23.2).
  const Params p{0.5f, 0.8f, 0.0f};
  const float lead = lead_temp_c(22.5f, 0.2f, 1.95f);
  expect(!update_closed(false, 22.5f, 22.0f, p), "lead: measured alone stays open");
  expect(update_closed(false, lead, 22.0f, p), "lead: rising room closes ahead");
  // Still rising after closing: stays closed; turned at 22.6: lead = measured, inside the hysteresis.
  expect(update_closed(true, lead_temp_c(22.6f, 0.1f, 1.95f), 22.0f, p), "lead: closed while still rising");
  expect(update_closed(true, lead_temp_c(22.6f, -0.1f, 1.95f), 22.0f, p), "lead: turned, held to limit − 0.3");
  expect(!update_closed(true, lead_temp_c(22.4f, -0.1f, 1.95f), 22.0f, p), "lead: reopens 0.3 below the limit");

  // In the distribution a rising room gets less than a steady one at the same temperature,
  // and the flow it gives up goes to the cold room.
  Loop loops[6];
  const float temps[6] = {22.3f, 22.3f, 21.0f, 22.3f, 22.3f, 22.3f};
  make_loops(loops, temps, 22.0f);
  bool closed[6]{};
  float open0[6], q0[6], open[6], q[6];
  distribute(loops, p, closed, open0, q0);
  loops[4].lead_c = lead_temp_c(22.3f, 0.2f, 1.95f);
  distribute(loops, p, closed, open, q);
  expect(q[4] < q0[4] - 0.05f, "lead: the rising room is turned down further");
  expect(q[2] >= q0[2] - 1e-4f, "lead: the cold room keeps (or gains) its flow");

  // Heat moving looks at the measured room, not the lead.
  Params pm = p;
  pm.supply_c = 22.0f;
  Loop l2[6];
  const float t2[6] = {23.0f, 21.0f, 22.0f, 22.0f, 22.0f, 22.0f};
  make_loops(l2, t2, 22.0f);
  l2[0].lead_c = 23.6f;
  bool c2[6] = {true, false, false, false, false, false};
  bool mv[6]{};
  distribute(l2, pm, c2, open, q, mv);
  expect(mv[0], "lead: heat moving on the measured room (23.0 vs supply 22.0)");
}

int main() {
  test_full_flow_margin();
  test_short_loop_share_cap();
  test_group_pool_keeps_index_share();
  test_zone_area();
  test_valve_curve();
  test_distribute_through_curve();
  test_load_factor();
  test_closed_latch();
  test_rising_room_lead();
  test_all_cold_is_static_balance();
  test_warm_rooms_give_flow_to_cold();
  test_closed_flow_goes_to_others();
  test_closed_flow_skips_warm_rooms();
  test_warm_manifold_throttles();
  test_never_all_closed();
  test_heat_moving();
  test_idle_static_balance();
  test_house_balance_and_caps();
  test_group_shares_pooled();
  std::printf("All dynamic balance tests passed.\n");
  return 0;
}
