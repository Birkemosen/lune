// Host tests for stroke_learning.h: pin onset from current, and the
// working-range learning sequence (home -> bounded open -> close, repeated).

#include "stroke_learning.h"
#include "safety_limits.h"
#include "endpoint_logic.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace lv6;

namespace {

struct Row {
  uint32_t t_ms;
  float count;
  float current_ma;
};

std::string fixture_dir = "test/fixtures";

std::vector<Row> load(const std::string &name) {
  std::vector<Row> rows;
  FILE *f = std::fopen((fixture_dir + "/" + name).c_str(), "r");
  if (f == nullptr) {
    std::fprintf(stderr, "cannot open fixture %s\n", name.c_str());
    std::exit(1);
  }
  char line[2048];
  if (std::fgets(line, sizeof line, f) == nullptr) {
    std::fclose(f);
    return rows;
  }
  while (std::fgets(line, sizeof line, f) != nullptr) {
    char *s = line;
    char *a = strsep(&s, ",");
    char *b = strsep(&s, ",");
    char *c = strsep(&s, ",");
    if (a && b && c)
      rows.push_back({static_cast<uint32_t>(std::atof(a)), static_cast<float>(std::atof(b)),
                      static_cast<float>(std::atof(c))});
  }
  std::fclose(f);
  return rows;
}

/// Replay at the 10 ms FSM tick with the firmware's running-minimum baseline.
PinOnsetDetector replay_onset(const std::vector<Row> &rows) {
  PinOnsetDetector det{};
  det.reset();
  float baseline = 0.0f;
  size_t i = 0;
  for (uint32_t now = rows.front().t_ms; now <= rows.back().t_ms; now += 10) {
    while (i + 1 < rows.size() && rows[i + 1].t_ms <= now)
      i++;
    const Row &a = rows[i];
    const Row &b = rows[i + 1 < rows.size() ? i + 1 : i];
    const float f = b.t_ms > a.t_ms ? float(now - a.t_ms) / float(b.t_ms - a.t_ms) : 0.0f;
    const float c = a.current_ma + (b.current_ma - a.current_ma) * f;
    const uint32_t count = static_cast<uint32_t>(a.count + (b.count - a.count) * f);
    if (now >= 400 && (baseline == 0.0f || c < baseline - 0.5f))
      baseline = c;
    det.observe(now, count, c, baseline);
  }
  return det;
}

void test_pin_onset_on_the_close_fixture() {
  // The measured pin ramp starts at ~12.3-12.8 s, count ~960-1000, and climbs
  // ~1 mA/s. A 2 mA step alone latches ~2 s / ~150 counts later; the onset
  // must be back-projected to where the ramp left the baseline.
  const auto det = replay_onset(load("motor-lab-z1-close.csv"));
  assert(det.detected() && "pin contact must be found on the close fixture");
  assert(det.onset_count() >= 900 && det.onset_count() <= 1050);
  assert(det.detect_count() > det.onset_count() + 50 && "the step itself latches late");
}

void test_pin_onset_ignores_flat_travel() {
  // The open fixture decays from breakaway to a flat 24.4 mA: nothing rises.
  const auto det = replay_onset(load("motor-lab-z1-open.csv"));
  assert(!det.detected());
}

void test_pin_onset_needs_a_sustained_step() {
  PinOnsetDetector det{};
  det.reset();
  uint32_t count = 0;
  for (uint32_t t = 10; t <= 3000; t += 10, count++) {
    // One 100 ms spike of +3 mA at 1.5 s: shorter than the 200 ms sustain.
    const float c = (t >= 1500 && t < 1600) ? 27.0f : 24.0f;
    det.observe(t, count, c, 24.0f);
  }
  assert(!det.detected());
}

// --- seat rise ----------------------------------------------------------------

struct SeatReplay {
  bool tripped{false};
  uint32_t trip_count{0};
  float plateau_ma{0.0f};
  float rise_ma{0.0f};
};

/// Same replay as the onset, feeding the seat detector from pin contact on.
SeatReplay replay_seat(const std::vector<Row> &rows) {
  PinOnsetDetector pin{};
  SeatRiseDetector seat{};
  pin.reset();
  seat.reset();
  float baseline = 0.0f;
  size_t i = 0;
  SeatReplay out;
  for (uint32_t now = rows.front().t_ms; now <= rows.back().t_ms; now += 10) {
    while (i + 1 < rows.size() && rows[i + 1].t_ms <= now)
      i++;
    const Row &a = rows[i];
    const Row &b = rows[i + 1 < rows.size() ? i + 1 : i];
    const float f = b.t_ms > a.t_ms ? float(now - a.t_ms) / float(b.t_ms - a.t_ms) : 0.0f;
    const float c = a.current_ma + (b.current_ma - a.current_ma) * f;
    const uint32_t count = static_cast<uint32_t>(a.count + (b.count - a.count) * f);
    if (!pin.detected() && now >= 400 && (baseline == 0.0f || c < baseline - 0.5f))
      baseline = c;
    pin.observe(now, count, c, baseline);
    if (!pin.detected())
      continue;
    seat.observe(now, count, c, pin.onset_count(), baseline);
    if (seat.tripped()) {
      out.tripped = true;
      out.trip_count = count;
      out.plateau_ma = seat.plateau_ma();
      out.rise_ma = seat.rise_ma();
      break;
    }
  }
  return out;
}

void test_soft_seat_is_found_before_the_count_ceiling() {
  // Both z1 strokes ran into the 3000-count ceiling: the bump at ~1530 counts
  // reaches 35-36.5 mA, the ~32 mA plateau follows, and the seat rises slowly
  // from ~2650 counts. The stop must land past the bump and inside the ceiling.
  for (const char *name : {"motor-lab-z1-close-soft-seat-a.csv",
                           "motor-lab-z1-close-soft-seat-b.csv"}) {
    const SeatReplay r = replay_seat(load(name));
    std::printf("  %s: seat at %u counts, %.2f mA over %.1f mA plateau\n", name, r.trip_count,
                r.rise_ma, r.plateau_ma);
    assert(r.tripped && "the soft seat must be detected");
    assert(r.trip_count > 2600 && "the pin bump is not the seat");
    assert(r.trip_count < 3000 && "the seat must be found inside the ceiling");
    assert(r.plateau_ma > 31.0f && r.plateau_ma < 33.0f);
  }
}

void test_pin_ramp_is_not_a_seat() {
  // z1 stopped at 1429 counts / 33.3 mA on a contact-anchored level tuned to
  // 1.3x: ~500 counts past contact, still climbing toward the bump.
  const SeatReplay r = replay_seat(load("motor-lab-z1-close-pin-ramp-stop.csv"));
  assert(!r.tripped && "the pin ramp must not read as the seat");
}

void test_seat_rise_ignores_a_dip_in_the_pin_ramp() {
  SeatRiseDetector det{};
  det.reset();
  uint32_t count = 1000;
  for (uint32_t t = 10; t <= 6000; t += 10, count++) {
    // A rising ramp with a 200 ms, 2 mA dip: too short to count as break-over.
    float c = 24.0f + static_cast<float>(t) * 0.0015f;
    if (t >= 2000 && t < 2200)
      c -= 2.0f;
    det.observe(t, count, c, 1000, 22.0f);
  }
  assert(!det.armed() && "a transient dip is not the bump");
}

void test_seat_rise_arms_by_distance_without_a_bump() {
  SeatRiseDetector det{};
  det.reset();
  uint32_t count = 1000;
  bool armed_early = false;
  for (uint32_t t = 10; t <= 20000; t += 10) {
    count = 1000 + t / 12;
    // Ramp to a flat 30 mA, then a +2 mA seat from count 2500.
    float c = std::min(30.0f, 24.0f + static_cast<float>(count - 1000) * 0.02f);
    if (count >= 2500)
      c += std::min(2.0f, static_cast<float>(count - 2500) * 0.02f);
    det.observe(t, count, c, 1000, 24.0f);
    if (det.armed() && count < 1800)
      armed_early = true;
    if (det.tripped())
      break;
  }
  assert(!armed_early);
  assert(!det.broke_over() && "armed by distance, no breakaway");
  assert(det.tripped() && count >= 2500 && count < 2700);
}

void test_seat_rise_passes_a_set_pin_breakaway() {
  // 1. sal z5 2026-12-03, closing from open: contact at 1025 (22 mA), the set
  // pin ramps to a 37 mA breakaway at ~1640, falls to a flat 30 mA plateau,
  // and the seat lies well past it. The bump is not the seat; the fall arms
  // the plateau reference and marks the breakaway.
  SeatRiseDetector det{};
  det.reset();
  uint32_t count = 1025;
  uint32_t armed_at = 0;
  for (uint32_t t = 10; t <= 40000; t += 10) {
    count = 1025 + t * 85 / 1000;
    float c;
    if (count < 1640)
      c = 22.0f + static_cast<float>(count - 1025) * (15.0f / 615.0f);
    else if (count < 1700)
      c = 37.0f - static_cast<float>(count - 1640) * (7.0f / 60.0f);
    else
      c = 30.0f;
    if (count >= 2600)
      c += std::min(2.5f, static_cast<float>(count - 2600) * 0.02f);
    det.observe(t, count, c, 1025, 22.0f);
    if (det.armed() && armed_at == 0)
      armed_at = count;
    if (det.tripped())
      break;
  }
  assert(det.broke_over() && "the fall after the bump is a breakaway");
  assert(armed_at > 1640 && armed_at < 1800);
  assert(det.tripped() && count >= 2600 && count < 2800 && "the seat, not the bump");
}

/// Flat pin load at `plateau`, then a seat of `seat_step` mA from count 2500.
/// Returns the trip count, 0 = never tripped.
uint32_t synthetic_seat(float free_travel, float plateau, float seat_step, float *rise = nullptr) {
  SeatRiseDetector det{};
  det.reset();
  for (uint32_t t = 10; t <= 30000; t += 10) {
    const uint32_t count = 1000 + t / 12;
    float c = std::min(plateau, free_travel + static_cast<float>(count - 1000) * 0.02f);
    if (count >= 2500)
      c += std::min(seat_step, static_cast<float>(count - 2500) * 0.01f);
    det.observe(t, count, c, 1000, free_travel);
    if (det.tripped()) {
      if (rise)
        *rise = det.rise_ma();
      return count;
    }
  }
  return 0;
}

void test_seat_rise_scales_with_the_pin_load() {
  // Weak motor / soft pin: 5 mA pin load, the seat adds only 1.2 mA. A fixed
  // 1.5 mA would run it into the ceiling; the scaled rise sits at the floor.
  float rise = 0.0f;
  const uint32_t weak = synthetic_seat(22.0f, 27.0f, 1.2f, &rise);
  assert(weak > 2500 && std::fabs(rise - 1.0f) < 0.01f);
  // Strong motor / hard pin: 16 mA pin load needs a 2.56 mA seat, so a
  // 1.8 mA wobble on its plateau is not one...
  assert(synthetic_seat(22.0f, 38.0f, 1.8f) == 0);
  // ...while its real, proportionally larger seat is.
  const uint32_t strong = synthetic_seat(22.0f, 38.0f, 4.0f, &rise);
  assert(strong > 2500 && std::fabs(rise - 2.56f) < 0.01f);
}

// --- learner ------------------------------------------------------------------

/// Round numbers so the expansion arithmetic reads plainly in the asserts.
StrokeLearningConfig test_cfg() {
  StrokeLearningConfig c{};
  c.open_start_ripples = 2400;
  c.open_step_ripples = 400;
  c.open_max_ripples = 3600;
  return c;
}

OpenLegResult open_ok(uint32_t count, uint32_t ms = 0, bool stop = false) {
  OpenLegResult r;
  r.ok = true;
  r.count = count;
  r.ms = ms ? ms : count * 12;  // ~85 Hz
  r.open_stop_hit = stop;
  return r;
}

ClosePassResult close_ok(uint32_t pin, uint32_t total, bool pin_seen = true) {
  ClosePassResult r;
  r.seat_confirmed = true;
  r.pin_seen = pin_seen;
  r.pin_count = pin;
  r.total_count = total;
  r.ms = total * 13;  // ~78 Hz
  return r;
}

void test_happy_path_learns_the_median_range() {
  StrokeLearner l{test_cfg()};
  const uint32_t works[] = {2000, 2040, 1980};
  for (uint32_t w : works) {
    assert(l.step() == LearnStep::OPEN_LEG);
    assert(l.next_open_ripples() == 2400);
    l.on_open_leg(open_ok(2400));
    assert(l.step() == LearnStep::CLOSE_PASS);
    l.on_close_pass(close_ok(400, 400 + w));
  }
  assert(l.step() == LearnStep::DONE);
  const LearnedStroke r = l.result();
  assert(r.working_ripples == 2000);
  assert(r.open_span_ripples == 2050);
  assert(r.free_ripples == 400);
  assert(r.spread_ripples == 60);
  // Times are scaled from the legs' own speed, not copied from a full stroke.
  assert(r.open_ms == 2050u * 12u);
  assert(r.close_ms == 2050u * 13u);
}

void test_starting_on_the_pin_grows_the_open_leg() {
  StrokeLearner l{test_cfg()};
  l.on_open_leg(open_ok(2400));
  // Only 30 counts of free travel: the leg ended with the pin still engaged.
  l.on_close_pass(close_ok(30, 2030));
  assert(l.step() == LearnStep::OPEN_LEG);
  assert(l.next_open_ripples() == 2800);
  // No pin at all is the same answer: it never left the pressure phase.
  l.on_open_leg(open_ok(2800));
  l.on_close_pass(close_ok(0, 2400, false));
  assert(l.step() == LearnStep::OPEN_LEG && l.next_open_ripples() == 3200);
}

void test_no_dead_space_within_the_open_limit_fails() {
  StrokeLearningConfig cfg = test_cfg();
  cfg.open_start_ripples = 3200;
  StrokeLearner l{cfg};
  l.on_open_leg(open_ok(3200));
  l.on_close_pass(close_ok(20, 3000));
  assert(l.next_open_ripples() == 3600);
  l.on_open_leg(open_ok(3600));
  l.on_close_pass(close_ok(20, 3400));
  assert(l.step() == LearnStep::FAILED && l.failure() == LearnFailure::NO_DEAD_SPACE);
}

void test_open_stop_without_pin_is_pin_not_found() {
  StrokeLearner l{test_cfg()};
  // The gear stop came first: fully retracted is dead space by definition...
  l.on_open_leg(open_ok(1900, 0, true));
  // ...so a close pass with no onset means the detector missed the pin.
  l.on_close_pass(close_ok(0, 1900, false));
  assert(l.step() == LearnStep::FAILED && l.failure() == LearnFailure::PIN_NOT_FOUND);
}

void test_open_stop_caps_later_legs() {
  StrokeLearner l{test_cfg()};
  l.on_open_leg(open_ok(2100, 0, true));
  assert(l.next_open_ripples() == 2100);
  l.on_close_pass(close_ok(300, 2400));
  assert(l.step() == LearnStep::OPEN_LEG && l.next_open_ripples() == 2100);
}

void test_disagreeing_samples_fail_after_the_extra_attempts() {
  StrokeLearner l{test_cfg()};
  const uint32_t works[] = {2000, 2600, 1500, 2300, 1700};
  for (uint32_t w : works) {
    if (l.step() != LearnStep::OPEN_LEG)
      break;
    l.on_open_leg(open_ok(2400));
    l.on_close_pass(close_ok(400, 400 + w));
  }
  assert(l.step() == LearnStep::FAILED && l.failure() == LearnFailure::NOT_REPEATABLE);
}

void test_an_early_outlier_is_outlived() {
  StrokeLearner l{test_cfg()};
  const uint32_t works[] = {2600, 2000, 2020, 1990};
  for (uint32_t w : works) {
    l.on_open_leg(open_ok(2400));
    l.on_close_pass(close_ok(400, 400 + w));
  }
  assert(l.step() == LearnStep::DONE);
  assert(l.result().working_ripples == 2000);
}

void test_a_failed_seat_or_open_leg_aborts() {
  StrokeLearner a{test_cfg()};
  a.on_open_leg(open_ok(2400));
  ClosePassResult bad = close_ok(400, 2400);
  bad.seat_confirmed = false;
  a.on_close_pass(bad);
  assert(a.failure() == LearnFailure::CLOSE_FAILED);

  StrokeLearner b{test_cfg()};
  OpenLegResult fault{};
  b.on_open_leg(fault);
  assert(b.failure() == LearnFailure::OPEN_FAILED);
}

void test_firmware_defaults_fit_the_close_ceiling() {
  // Every leg is closed again under the 2600-count close ceiling with a
  // 150-count budget, so the defaults may never plan a longer leg.
  const StrokeLearningConfig d{};
  assert(d.open_max_ripples <= 2600 - 150);
  assert(d.open_start_ripples <= d.open_max_ripples);
  StrokeLearner l{d};
  uint32_t legs = 0;
  while (l.step() == LearnStep::OPEN_LEG && legs < 20) {
    assert(l.next_open_ripples() <= 2450);
    l.on_open_leg(open_ok(l.next_open_ripples()));
    l.on_close_pass(close_ok(20, 2000));  // never proves dead space
    legs++;
  }
  assert(l.failure() == LearnFailure::NO_DEAD_SPACE);
}

void test_an_implausibly_short_range_fails() {
  StrokeLearner l{test_cfg()};
  l.on_open_leg(open_ok(2400));
  l.on_close_pass(close_ok(2300, 2400));
  assert(l.failure() == LearnFailure::SPAN_IMPLAUSIBLE);
}


// 1. sal z5 2026-12-23 13:41: re-home close from a trusted 72.2 % (learned
// stroke 1872), ended in MECHANICAL_OVERRUN at ~2112 counts / ~26.3 s with no
// seat rise at all. Replayed from Home Assistant (motor_current and the live
// count at ~2 Hz, interpolated to the 10 ms tick and filtered like the FSM).
// What it shows: the breakaway bump falls off long before the fault, so the
// lift raises the ceiling to the plunger budget; what still sat at ~26.4 s was
// the drive loop's window, taken from the ceiling before the move began.
// What 2 Hz cannot show: dips shorter than ~0.5 s, the exact fault tick, and
// which of the two limits (count ceiling unlifted, or the stale window lifted)
// the firmware logged; both land on the same count.
void test_z5_overrun_replay_lifts_the_ceiling_but_not_the_window() {
  const auto rows = load("ha-z5-close-overrun-2026-12-23.csv");
  assert(rows.size() > 50);

  MoveCeilingInputs in{};
  in.direction_is_open = false;
  in.drive_to_endstop = true;
  in.position_confident = true;
  in.learned_stroke_ms = 23353;  // 30024 ms = full-stroke ceiling in the device log
  in.learned_stroke_counts = 1872;
  in.remaining_fraction = (72.2f + 15.0f) / 100.0f;  // + SEAT_APPROACH_MARGIN_PCT
  in.bootstrap_ms = 38000;
  in.bootstrap_counts = 2600;
  in.overrun_budget_ms = 2000;
  in.overrun_budget_counts = 150;
  in.stroke_uncertainty_pct = 20;
  in.runtime_floor_ms = 2000;
  in.user_max_runtime_ms = 40000;
  const MoveCeiling before = compute_move_ceiling(in);
  assert(before.limit_counts >= 2105 && before.limit_counts <= 2112 && "the count the fault came at");
  assert(before.limit_ms >= 26300 && before.limit_ms <= 26600);

  MoveCeilingInputs lifted_in = in;  // build_ceiling_inputs_ under breakover_lift_
  lifted_in.learned_stroke_ms = 0;
  lifted_in.learned_stroke_counts = 0;
  lifted_in.bootstrap_counts = 3000;  // LEARN_CLOSE_CEILING_MAX_COUNTS
  MoveCeiling lifted = compute_move_ceiling(lifted_in);
  lifted.limit_counts = std::max(lifted.limit_counts, before.limit_counts);
  lifted.limit_ms = std::max(lifted.limit_ms, before.limit_ms);

  PinOnsetDetector onset{};
  onset.reset();
  SeatRiseDetector rise{};
  rise.reset();
  const uint32_t profile_ms = 38000;  // effective_runtime_limit_s_ (HmIP)
  float filt = 0.0f, baseline = 0.0f;
  bool contact = false, lift = false;
  uint32_t contact_count = 0, lift_count = 0, lift_ms = 0, end_count = 0;
  MoveCeiling live = before;
  size_t i = 0;
  const uint32_t end_ms = rows.back().t_ms;
  for (uint32_t now = rows.front().t_ms; now <= end_ms; now += 10) {
    while (i + 1 < rows.size() && rows[i + 1].t_ms <= now)
      i++;
    const Row &a = rows[i];
    const Row &b = rows[i + 1 < rows.size() ? i + 1 : i];
    const float f = b.t_ms > a.t_ms ? float(now - a.t_ms) / float(b.t_ms - a.t_ms) : 0.0f;
    const float raw = a.current_ma + (b.current_ma - a.current_ma) * f;
    const uint32_t count = static_cast<uint32_t>(a.count + (b.count - a.count) * f);
    filt = filt == 0.0f ? raw : filt * 0.95f + raw * 0.05f;  // CURRENT_FILTER_ALPHA
    if (!contact && now >= 400 && (baseline == 0.0f || filt < baseline - 0.5f))
      baseline = filt;
    onset.observe(now, count, filt, baseline);
    if (!contact && onset.detected()) {
      contact = true;
      contact_count = onset.onset_count();
    }
    if (contact) {
      rise.observe(now, count, filt, contact_count, baseline);
      if (rise.broke_over() && !lift) {
        lift = true;
        lift_count = count;
        lift_ms = now;
        live = lifted;
      }
    }
    end_count = count;
    // The process_tick_ ceiling never fires on this drive once lifted...
    if (lift)
      assert(count < live.limit_counts && now < live.limit_ms);
  }
  // The onset is the last count still within 0.5 mA of the free-travel level;
  // at 2 Hz the samples from ~240 on already sit 0.6-0.8 mA above it, so it
  // reads early against the visible ramp start at ~385.
  assert(contact && contact_count > 200 && contact_count < 480 && "pin met after free travel");
  assert(lift && rise.broke_over() && "the bump at ~960 fell off: the ceiling is lifted");
  assert(lift_count > 960 && lift_count < 1150 && lift_ms < 13000);
  assert(!rise.tripped() && "no seat rise anywhere in the trace");
  assert(lifted.limit_counts == 3000 && lifted.limit_ms == 38000);
  // ...but the window copied before the move (min(profile, ceiling at start))
  // ends it where the recorded fault is (fixture t0 is good to ~0.3 s), while
  // the window that follows the live ceiling would have let it run on.
  const uint32_t stale_window = drive_window_ms(profile_ms, before.limit_ms);
  const uint32_t live_window = drive_window_ms(profile_ms, live.limit_ms);
  assert(stale_window <= end_ms + 500 && stale_window + 500 >= end_ms);
  assert(live_window == 38000 && live_window > end_ms + 10000);
  assert(end_count >= before.limit_counts && end_count < lifted.limit_counts);
  std::printf("z5 replay: contact %u, breakaway lift at %u counts (%u ms), recorded end %u counts / %u ms; "
              "ceiling before %u counts / %u ms, lifted %u / %u\n",
              static_cast<unsigned>(contact_count), static_cast<unsigned>(lift_count),
              static_cast<unsigned>(lift_ms), static_cast<unsigned>(end_count), static_cast<unsigned>(end_ms),
              static_cast<unsigned>(before.limit_counts), static_cast<unsigned>(before.limit_ms),
              static_cast<unsigned>(lifted.limit_counts), static_cast<unsigned>(lifted.limit_ms));
}


// The same trace with pin contact where the 2 Hz data cannot rule it out
// (160-220 counts: above 160 the popoff rung would have stopped the bump, so
// the detector was not armed at its peak). The distance mark (contact + 800)
// now comes before the bump's fall has held 500 ms; the fall afterwards still
// marks the breakaway, so the ceiling is lifted instead of faulting at 2108.
void test_z5_late_breakover_after_a_distance_arm() {
  const auto rows = load("ha-z5-close-overrun-2026-12-23.csv");
  for (uint32_t contact : {160u, 180u, 200u, 220u}) {
    SeatRiseDetector det{};
    det.reset();
    float filt = 0.0f;
    uint32_t armed_at = 0, broke_at = 0;
    bool armed_before_break = false;
    size_t i = 0;
    for (uint32_t now = rows.front().t_ms; now <= rows.back().t_ms; now += 10) {
      while (i + 1 < rows.size() && rows[i + 1].t_ms <= now)
        i++;
      const Row &a = rows[i];
      const Row &b = rows[i + 1 < rows.size() ? i + 1 : i];
      const float f = b.t_ms > a.t_ms ? float(now - a.t_ms) / float(b.t_ms - a.t_ms) : 0.0f;
      const float raw = a.current_ma + (b.current_ma - a.current_ma) * f;
      const uint32_t count = static_cast<uint32_t>(a.count + (b.count - a.count) * f);
      filt = filt == 0.0f ? raw : filt * 0.95f + raw * 0.05f;
      if (count < contact)
        continue;
      det.observe(now, count, filt, contact, 21.0f);
      if (det.armed() && armed_at == 0) {
        armed_at = count;
        armed_before_break = !det.broke_over();
      }
      if (det.broke_over() && broke_at == 0)
        broke_at = count;
    }
    assert(armed_before_break && armed_at >= contact + 800 && "armed by distance, bump not yet fallen off");
    assert(det.broke_over() && broke_at >= armed_at && broke_at < 1200 && "the later fall is the breakaway");
    assert(!det.tripped() && "no seat rise: the plateau logic is unchanged");
    assert(det.plateau_ma() > 30.0f && det.plateau_ma() < 33.0f);
  }
}

// 1. sal z5 2026-12-25 00:12: re-home close from a trusted 100 % in the working
// range (100 % = pin release + 50 counts). Pin contact came at 93 counts, under
// min_free_ripples, so the breakaway rung was not offered and the 36 mA popoff
// stopped the set pin's bump at 624 counts: BLOCKED (JAM). The back-off retry
// had 833 counts of free travel, got the rung, and pushed through the same bump
// (peak 37.8 mA) to the seat at 2193 counts. Replayed from Home Assistant (2 Hz,
// interpolated to the 10 ms tick, one cap-ladder frame per tick).
struct CapReplay {
  bool popoff_trip{false};
  uint32_t trip_count{0};
  uint32_t contact_count{0};
  bool contact{false};
  float peak_ma{0.0f};
};

CapReplay replay_cap_ladder(const std::vector<Row> &rows, bool from_released_pin,
                            uint32_t contact_override = 0) {
  CapLadder cfg{};  // .14: seat 34, popoff 36, breakaway 46
  CapCounters counters{};
  PinOnsetDetector onset{};
  onset.reset();
  SeatRiseDetector rise{};
  rise.reset();
  CapReplay r{};
  float filt = 0.0f, baseline = 0.0f;
  size_t i = 0;
  for (uint32_t now = rows.front().t_ms; now <= rows.back().t_ms; now += 10) {
    while (i + 1 < rows.size() && rows[i + 1].t_ms <= now)
      i++;
    const Row &a = rows[i];
    const Row &b = rows[i + 1 < rows.size() ? i + 1 : i];
    const float f = b.t_ms > a.t_ms ? float(now - a.t_ms) / float(b.t_ms - a.t_ms) : 0.0f;
    const float raw = a.current_ma + (b.current_ma - a.current_ma) * f;
    const uint32_t count = static_cast<uint32_t>(a.count + (b.count - a.count) * f);
    filt = filt == 0.0f ? raw : filt * 0.95f + raw * 0.05f;
    if (!r.contact && now >= 400 && (baseline == 0.0f || filt < baseline - 0.5f))
      baseline = filt;
    if (!r.contact) {
      onset.observe(now, count, filt, baseline);
      if (contact_override > 0 ? count >= contact_override : onset.detected()) {
        r.contact = true;
        r.contact_count = contact_override > 0 ? contact_override : onset.onset_count();
      }
    }
    if (r.contact)
      rise.observe(now, count, filt, r.contact_count, baseline);
    CapContext ctx{};
    ctx.past_blanking = now >= 250;
    ctx.pin_breakaway = pin_breakaway_rung(r.contact, rise.armed(), r.contact_count,
                                           StrokeLearningConfig{}.min_free_ripples, from_released_pin);
    FrameStats fs{};
    fs.mean_ma = raw;
    fs.peak_ma = raw;
    fs.valid_samples = 64;
    r.peak_ma = std::max(r.peak_ma, raw);
    if (evaluate_cap_ladder(cfg, ctx, fs, counters) == FastTrip::CLOSE_POPOFF && !r.popoff_trip) {
      r.popoff_trip = true;
      r.trip_count = count;
    }
  }
  return r;
}

void test_z5_set_pin_from_100_pct_gets_the_breakaway_rung() {
  assert(close_from_released_pin(true, true, true, true, 100.0f));
  assert(!close_from_released_pin(false, true, true, true, 100.0f) && "full-stroke zone: 100 % is the gear stop");
  assert(!close_from_released_pin(true, true, true, false, 100.0f) && "a hint is not a released pin");
  assert(!close_from_released_pin(true, true, true, true, 98.0f) && "partly open: on the pin");
  assert(!close_from_released_pin(true, false, true, true, 100.0f));
  assert(!close_from_released_pin(true, true, false, true, 100.0f));
  // The rung itself: free travel or a released pin, and never past the bump.
  assert(pin_breakaway_rung(true, false, 93, 100, true));
  assert(!pin_breakaway_rung(true, false, 93, 100, false) && "z6: meeting the pin at once keeps popoff");
  assert(pin_breakaway_rung(true, false, 120, 100, false));
  assert(!pin_breakaway_rung(true, true, 93, 100, true) && "past the bump the seat keeps popoff");
  assert(!pin_breakaway_rung(false, false, 0, 100, true));

  const auto close = load("ha-z5-close-pin-set-2026-12-25.csv");
  const auto retry = load("ha-z5-close-pin-set-retry-2026-12-25.csv");
  assert(close.size() > 20 && retry.size() > 80);
  // Contact as the firmware recorded it (evidence contact_count 93); at 2 Hz the
  // onset replay cannot place it that closely.
  const CapReplay before = replay_cap_ladder(close, false, 93);
  assert(before.popoff_trip && before.trip_count > 560 && before.trip_count <= 624 &&
         "the old gate: popoff stops the bump where the fault came");
  const CapReplay after = replay_cap_ladder(close, true, 93);
  assert(!after.popoff_trip && after.peak_ma < CapLadder{}.breakaway_ma &&
         "from a released pin the bump is under the breakaway rung");
  // The retry is the same bump with free travel first: its own onset is past
  // min_free_ripples, so it had the rung without the new rule, and the seat at
  // the end stays on popoff (no trip: it ends on the seat cap at ~34 mA).
  const CapReplay pushed = replay_cap_ladder(retry, false);
  assert(pushed.contact && pushed.contact_count >= StrokeLearningConfig{}.min_free_ripples);
  assert(!pushed.popoff_trip && pushed.peak_ma > CapLadder{}.popoff_ma && pushed.peak_ma < CapLadder{}.breakaway_ma);
  std::printf("z5 set pin: old gate popoff at %u counts (peak %.1f mA); released pin no trip (peak %.1f); "
              "retry contact %u, peak %.1f mA, no trip\n",
              static_cast<unsigned>(before.trip_count), before.peak_ma, after.peak_ma,
              static_cast<unsigned>(pushed.contact_count), pushed.peak_ma);
}

// stueetage z4 (Køkken), working-range learning. A close step on the seal ends a
// learning close unless it is well short of where the seat is expected
// (seat_stop_short, margin max(40, 4 % of the reference) as seat_short_margin_).
// The reference was the open leg the close returns over, but a close counts
// ~135 more than its leg on this actuator, so a step ~220 counts before the wall
// passed. Pass counts from the device log of the supervised relearn
// (2026-12-25 09:40) and from Home Assistant for the 02:46 relearn whose last
// close (2178, 30.5 mA) left the zero point ~400 counts high (BLOCKED at 04:59).
struct LearnPass {
  uint32_t leg;
  uint32_t close;
};

uint32_t learn_short_margin(uint32_t expected) {
  const uint32_t learned_close = 1980;  // the zone's stroke before these relearns
  const uint32_t stroke = expected > learned_close ? expected : learned_close;
  const uint32_t frac = static_cast<uint32_t>(stroke * 0.04f);
  return frac > 40 ? frac : 40;
}

void test_learn_close_reference_counts_what_the_closes_ran_past_their_leg() {
  // Supervised relearn: 2343 (wall), 2113 (close step at 30.9 mA), 2332, 2336.
  const LearnPass now[] = {{2201, 2343}, {2201, 2113}, {2201, 2332}, {2201, 2336}};
  LearnCloseReference ref{};
  for (size_t k = 0; k < 4; k++) {
    const uint32_t old_ref = now[k].leg;
    const uint32_t new_ref = ref.expected(now[k].leg);
    const bool old_short = seat_stop_short(now[k].close, old_ref, learn_short_margin(old_ref));
    const bool new_short = seat_stop_short(now[k].close, new_ref, learn_short_margin(new_ref));
    if (k == 0)
      assert(new_ref == old_ref && "first pass: no history, the open leg as before");
    if (k == 1) {
      assert(!old_short && "the bug: 2113 + 88 = 2201, on the margin's edge, taken as the seat");
      assert(new_ref == 2343 && new_short && "now ~230 short of 2343: the step is ignored, closing on");
    }
    if (k >= 2)
      assert(!new_short && "the wall itself (2332/2336) is not short of 2343");
    ClosePassResult pass{};
    pass.seat_confirmed = true;
    pass.total_count = now[k].close;
    ref.on_close(now[k].leg, pass);
  }
  assert(ref.max_excess == 142);

  // 02:46 relearn (HA): 2113, 2538, 2146, 2428, 2178 after 2200-count legs. The
  // short ones end at 30-34 mA, the catch-ups at 36-42 mA.
  const LearnPass night[] = {{2200, 2113}, {2200, 2538}, {2200, 2146}, {2200, 2428}, {2200, 2178}};
  ref.reset();
  for (size_t k = 0; k < 5; k++) {
    const uint32_t new_ref = ref.expected(night[k].leg);
    const bool old_short = seat_stop_short(night[k].close, night[k].leg, learn_short_margin(night[k].leg));
    const bool new_short = seat_stop_short(night[k].close, new_ref, learn_short_margin(new_ref));
    if (k == 2 || k == 4) {
      assert(!old_short && "accepted as the seat before");
      assert(new_short && "now ignored: 2146 / 2178 against 2538");
    }
    ClosePassResult pass{};
    pass.seat_confirmed = true;
    pass.total_count = night[k].close;
    ref.on_close(night[k].leg, pass);
  }
  // The catch-up after a short close carries that close's deficit, so the
  // reference can overshoot the wall (~2336 here): the wall's own close step is
  // then ignored too, and the close ends on the seat cap or a stall at that
  // wall. Neither is gated by this guard, so it ends at the wall, never short.
  assert(ref.max_excess == 338);
  assert(ref.expected(2200) < static_cast<uint32_t>(2200 * 1.25f) && "inside the unchanged learning ceiling");

  // A pass that did not confirm a seat, or came back short of its leg, says
  // nothing about how far a close runs past it.
  ref.reset();
  ClosePassResult failed{};
  failed.total_count = 2600;
  ref.on_close(2200, failed);
  ClosePassResult short_pass{};
  short_pass.seat_confirmed = true;
  short_pass.total_count = 2113;
  ref.on_close(2200, short_pass);
  assert(ref.max_excess == 0 && ref.expected(2200) == 2200 && ref.expected(0) == 0);
}

}  // namespace

int main(int argc, char **argv) {
  if (argc > 1)
    fixture_dir = argv[1];
  test_pin_onset_on_the_close_fixture();
  test_pin_onset_ignores_flat_travel();
  test_pin_onset_needs_a_sustained_step();
  test_soft_seat_is_found_before_the_count_ceiling();
  test_pin_ramp_is_not_a_seat();
  test_seat_rise_ignores_a_dip_in_the_pin_ramp();
  test_seat_rise_arms_by_distance_without_a_bump();
  test_seat_rise_passes_a_set_pin_breakaway();
  test_z5_overrun_replay_lifts_the_ceiling_but_not_the_window();
  test_z5_late_breakover_after_a_distance_arm();
  test_z5_set_pin_from_100_pct_gets_the_breakaway_rung();
  test_learn_close_reference_counts_what_the_closes_ran_past_their_leg();
  test_seat_rise_scales_with_the_pin_load();
  test_happy_path_learns_the_median_range();
  test_starting_on_the_pin_grows_the_open_leg();
  test_no_dead_space_within_the_open_limit_fails();
  test_open_stop_without_pin_is_pin_not_found();
  test_open_stop_caps_later_legs();
  test_disagreeing_samples_fail_after_the_extra_attempts();
  test_an_early_outlier_is_outlived();
  test_a_failed_seat_or_open_leg_aborts();
  test_an_implausibly_short_range_fails();
  test_firmware_defaults_fit_the_close_ceiling();
  std::printf("stroke_learning: all assertions passed\n");
  return 0;
}
