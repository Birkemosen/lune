// Host tests for safety_limits.h - the runtime ceilings and the absolute
// current-cap ladder.  These are the two guarantees that do not depend on
// endstop detection working at all.
//
//   make test-safety-limits

#include "safety_limits.h"
#include "../../components/lv6_config_store/lv6_types.h"

#include <cassert>
#include <initializer_list>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

using namespace lv6;

namespace {

// Measured/derived policy for the HmIP-VDMOT on Rev 3.3.  40 s of close travel
// puts the plunger at the housing exit (3120 counts at the measured 78 Hz), so
// the close ceilings sit ~17% inside that.
constexpr uint32_t kCloseBootstrapMs = 34000;
constexpr uint32_t kCloseBootstrapCounts = 2600;
constexpr uint32_t kOpenBootstrapMs = 45000;
constexpr uint32_t kOpenBootstrapCounts = 3600;

MoveCeilingInputs close_inputs() {
  MoveCeilingInputs in{};
  in.direction_is_open = false;
  in.bootstrap_ms = kCloseBootstrapMs;
  in.bootstrap_counts = kCloseBootstrapCounts;
  in.overrun_budget_ms = 2000;
  in.overrun_budget_counts = 150;
  in.stroke_uncertainty_pct = 20;
  in.runtime_floor_ms = 2000;
  return in;
}

MoveCeilingInputs open_inputs() {
  MoveCeilingInputs in = close_inputs();
  in.direction_is_open = true;
  in.bootstrap_ms = kOpenBootstrapMs;
  in.bootstrap_counts = kOpenBootstrapCounts;
  in.overrun_budget_ms = 3000;
  in.overrun_budget_counts = 250;
  return in;
}

// ---------------------------------------------------------------------------
// Runtime ceilings
// ---------------------------------------------------------------------------

/// The load-bearing invariant: nothing a caller can ask for may produce a close
/// ceiling past the mechanical limit.  Swept over the whole input space.
void test_close_ceiling_never_exceeds_destruction() {
  for (uint32_t stroke_ms = 0; stroke_ms <= 120000; stroke_ms += 2500) {
    for (uint32_t stroke_ct = 0; stroke_ct <= 6000; stroke_ct += 250) {
      for (int fi = 0; fi <= 10; fi++) {
        for (int flags = 0; flags < 8; flags++) {
          MoveCeilingInputs in = close_inputs();
          in.learned_stroke_ms = stroke_ms;
          in.learned_stroke_counts = stroke_ct;
          in.remaining_fraction = static_cast<float>(fi) / 10.0f;
          in.calibrating = (flags & 1) != 0;
          in.drive_to_endstop = (flags & 2) != 0;
          in.position_confident = (flags & 4) != 0;

          const MoveCeiling c = compute_move_ceiling(in);
          assert(c.limit_ms <= kCloseBootstrapMs);
          assert(c.limit_counts <= kCloseBootstrapCounts);
          assert(c.limit_ms >= in.runtime_floor_ms);
        }
      }
    }
  }
}

void test_travel_scaling_tightens_a_partial_move() {
  MoveCeilingInputs in = close_inputs();
  in.learned_stroke_ms = 20000;
  in.learned_stroke_counts = 2000;
  in.position_confident = true;
  in.remaining_fraction = 0.20f;

  const MoveCeiling c = compute_move_ceiling(in);
  // 20000 * 0.20 * 1.2 + 2000 = 6800 ms, not the full 34 s.
  assert(c.limit_ms == 6800);
  assert(c.source == CeilingSource::LEARNED);
  assert(c.limit_counts == static_cast<uint32_t>(2000 * 0.20f * 1.2f) + 150);
}

void test_untrusted_position_is_identical_to_a_full_stroke() {
  MoveCeilingInputs a = close_inputs();
  a.learned_stroke_ms = 20000;
  a.learned_stroke_counts = 2000;
  a.position_confident = false;
  a.remaining_fraction = 0.05f;  // must be ignored

  MoveCeilingInputs b = a;
  b.position_confident = true;
  b.remaining_fraction = 1.0f;

  const MoveCeiling ca = compute_move_ceiling(a);
  const MoveCeiling cb = compute_move_ceiling(b);
  assert(ca.limit_ms == cb.limit_ms);
  assert(ca.limit_counts == cb.limit_counts);
}

void test_timed_and_user_max_can_only_lower() {
  MoveCeilingInputs in = close_inputs();
  in.learned_stroke_ms = 20000;
  in.learned_stroke_counts = 2000;
  in.position_confident = true;
  in.remaining_fraction = 1.0f;
  const uint32_t base = compute_move_ceiling(in).limit_ms;

  in.timed_duration_ms = 5000;
  const MoveCeiling timed = compute_move_ceiling(in);
  assert(timed.limit_ms == 5000 && timed.source == CeilingSource::TIMED);

  // A timed duration longer than the derived ceiling must not raise it - this
  // is the Motor Lab "+15 s headroom" path that destroyed a plunger.
  in.timed_duration_ms = 90000;
  assert(compute_move_ceiling(in).limit_ms == base);

  in.timed_duration_ms = 0;
  in.user_max_runtime_ms = 7000;
  const MoveCeiling um = compute_move_ceiling(in);
  assert(um.limit_ms == 7000 && um.source == CeilingSource::USER_MAX);
}

void test_uncalibrated_bootstrap_and_refusal() {
  MoveCeilingInputs in = close_inputs();
  in.learned_stroke_ms = 0;

  // A calibration pass is allowed to run on the bootstrap ceiling...
  in.calibrating = true;
  in.drive_to_endstop = true;
  MoveCeiling c = compute_move_ceiling(in);
  assert(c.source == CeilingSource::BOOTSTRAP);
  assert(c.limit_ms == kCloseBootstrapMs);
  assert(!c.requires_calibration);

  // ...but an ordinary drive-to-endstop move on an unlearned zone must not be
  // the thing that discovers the stroke length.
  in.calibrating = false;
  c = compute_move_ceiling(in);
  assert(c.requires_calibration);
}

void test_directions_are_not_symmetric() {
  MoveCeilingInputs c = close_inputs();
  MoveCeilingInputs o = open_inputs();
  c.learned_stroke_ms = o.learned_stroke_ms = 0;
  const MoveCeiling cc = compute_move_ceiling(c);
  const MoveCeiling oo = compute_move_ceiling(o);
  // Guards against a symmetric regression creeping back in.
  assert(cc.limit_ms != oo.limit_ms);
  assert(cc.limit_counts != oo.limit_counts);
  assert(cc.limit_ms < oo.limit_ms);
}

void test_floor_applies() {
  MoveCeilingInputs in = close_inputs();
  in.learned_stroke_ms = 500;
  in.learned_stroke_counts = 40;
  in.position_confident = true;
  in.remaining_fraction = 0.01f;
  in.overrun_budget_ms = 0;
  const MoveCeiling c = compute_move_ceiling(in);
  assert(c.limit_ms == in.runtime_floor_ms);
  assert(c.source == CeilingSource::FLOOR);
}

// ---------------------------------------------------------------------------
// Current thresholds
// ---------------------------------------------------------------------------

void test_trip_is_offset_immune() {
  // Our sense is rail-total: every reading carries a fixed offset from the
  // driver quiescent current.  A fraction of the stall span must cancel it
  // exactly, which is why this is not `baseline * factor`.
  const float k = 0.30f;
  const float base = current_trip_ma(24.0f, 100.0f, k, 0.0f, 1000.0f);
  for (float off : {2.0f, 5.0f, 8.0f, 20.0f}) {
    const float shifted = current_trip_ma(24.0f + off, 100.0f + off, k, 0.0f, 1000.0f);
    assert(std::fabs((shifted - off) - base) < 1e-3f);
  }
}

void test_trip_is_clamped_and_cannot_be_disabled() {
  // A corrupted k must not put the threshold out of reach (VdMot #132 saw a
  // stored factor silently become 3.7, which could never trip).
  assert(current_trip_ma(24.0f, 100.0f, 5.0f, 30.0f, 44.0f) == 44.0f);
  assert(current_trip_ma(24.0f, 100.0f, -1.0f, 30.0f, 44.0f) == 30.0f);
  // Degenerate span falls back to the floor rather than producing nonsense.
  assert(current_trip_ma(50.0f, 50.0f, 0.3f, 30.0f, 44.0f) == 30.0f);
  assert(current_trip_ma(60.0f, 50.0f, 0.3f, 30.0f, 44.0f) == 30.0f);
}

// ---------------------------------------------------------------------------
// Cap ladder
// ---------------------------------------------------------------------------

CapContext close_ctx() {
  CapContext c{};
  c.direction_is_open = false;
  c.past_blanking = true;
  c.seat_phase = false;
  return c;
}

FastTrip feed(const CapLadder &l, const CapContext &ctx, float mean, float peak,
              int frames, uint16_t valid = 64) {
  CapCounters c{};
  FastTrip worst = FastTrip::NONE;
  for (int i = 0; i < frames; i++) {
    const FastTrip t = evaluate_cap_ladder(l, ctx, {mean, peak, valid}, c);
    if (t > worst)
      worst = t;
  }
  return worst;
}

void test_healthy_transient_fires_nothing() {
  // The case that killed the earlier naive open cap: a commutation transient
  // peaks at 60 mA while the frame mean is a perfectly normal 30 mA.
  const CapLadder l{};
  assert(feed(l, close_ctx(), 30.0f, 60.0f, 10) == FastTrip::NONE);
  CapContext o = close_ctx();
  o.direction_is_open = true;
  o.open_cap_armed = true;
  assert(feed(l, o, 30.0f, 60.0f, 10) == FastTrip::NONE);
}

void test_close_popoff_is_ungated() {
  // No stroke phase, no learned stroke, nothing but a sustained mean - this is
  // the rung that has to work when the phase machine is the thing that broke.
  const CapLadder l{};
  CapContext ctx = close_ctx();
  ctx.seat_phase = false;
  assert(feed(l, ctx, 37.0f, 40.0f, 1) == FastTrip::NONE);
  assert(feed(l, ctx, 37.0f, 40.0f, 2) == FastTrip::CLOSE_POPOFF);
}

void test_set_pin_breakaway_is_not_a_jam() {
  // 1. sal z5 2026-12-03: a valve that stood open sets its pin; breaking it
  // loose peaked at 35-37 mA and had blocked at up to 43 mA. Before the bump
  // has passed, popoff steps up to the breakaway rung.
  const CapLadder l{};
  CapContext ctx = close_ctx();
  ctx.pin_breakaway = true;
  assert(feed(l, ctx, 43.0f, 45.0f, 10) == FastTrip::NONE);
  assert(feed(l, ctx, 47.0f, 48.0f, 2) == FastTrip::CLOSE_POPOFF);
  // Past the bump (or at the seat) the ordinary popoff applies again.
  ctx.pin_breakaway = false;
  assert(feed(l, ctx, 37.0f, 40.0f, 2) == FastTrip::CLOSE_POPOFF);
  // Never above the stall rung, never below popoff.
  CapLadder hi{};
  hi.breakaway_ma = 80.0f;
  assert(sanitize_cap_ladder(hi, 150.0f).breakaway_ma == CapLadder{}.breakaway_ma);
  CapLadder lo{};
  lo.popoff_ma = 40.0f;
  lo.breakaway_ma = 38.0f;
  const CapLadder fixed = sanitize_cap_ladder(lo, 150.0f);
  assert(fixed.popoff_ma <= fixed.breakaway_ma && cap_ladder_is_monotonic(fixed));
}

void test_seat_cap_requires_a_seated_phase() {
  const CapLadder l{};
  CapContext ctx = close_ctx();
  ctx.seat_phase = false;
  assert(feed(l, ctx, 35.0f, 35.0f, 6) == FastTrip::NONE);  // pin contact must not trip
  ctx.seat_phase = true;
  assert(feed(l, ctx, 35.0f, 35.0f, 6) == FastTrip::CLOSE_SEAT);
}

void test_open_cap_does_not_arm_during_breakaway() {
  // Measured open breakaway is 57-59 mA for ~4 s. Before the baseline settles
  // the cap must be inert or every open move dies at t=0.
  const CapLadder l{};
  CapContext ctx{};
  ctx.direction_is_open = true;
  ctx.past_blanking = true;
  ctx.open_cap_armed = false;
  assert(feed(l, ctx, 58.0f, 60.0f, 10) != FastTrip::OPEN_STOP);
  ctx.open_cap_armed = true;
  assert(feed(l, ctx, 45.0f, 46.0f, 3) == FastTrip::OPEN_STOP);
}

void test_circuit_fault_wins_and_ignores_blanking() {
  const CapLadder l{};
  CapContext ctx = close_ctx();
  ctx.seat_phase = true;
  // A peak fault arriving in the same frame as a seat trip must not be masked.
  CapCounters c{};
  FastTrip t = FastTrip::NONE;
  for (int i = 0; i < 4; i++)
    t = evaluate_cap_ladder(l, ctx, {35.0f, 90.0f, 64}, c);
  assert(t == FastTrip::CIRCUIT_FAULT);

  // ...and it is not gated on blanking: a short is a fault from frame one.
  ctx.past_blanking = false;
  assert(feed(l, ctx, 0.0f, 90.0f, 2) == FastTrip::CIRCUIT_FAULT);
}

void test_short_frames_do_not_advance_mean_rungs() {
  const CapLadder l{};
  CapContext ctx = close_ctx();
  // A frame straddling drive-start carries few valid samples; its mean is junk.
  assert(feed(l, ctx, 37.0f, 40.0f, 10, /*valid=*/4) == FastTrip::NONE);
  // The peak rung still works on such a frame.
  assert(feed(l, ctx, 0.0f, 90.0f, 2, /*valid=*/4) == FastTrip::CIRCUIT_FAULT);
}

void test_counter_resets_on_a_clean_frame() {
  const CapLadder l{};
  CapContext ctx = close_ctx();
  CapCounters c{};
  evaluate_cap_ladder(l, ctx, {37.0f, 40.0f, 64}, c);
  assert(c.popoff == 1);
  evaluate_cap_ladder(l, ctx, {20.0f, 25.0f, 64}, c);
  assert(c.popoff == 0 && "a single below-threshold frame must reset the rung");
}

void test_sanitize_rejects_a_reordered_ladder_wholesale() {
  CapLadder bad{};
  bad.seat_ma = 90.0f;  // above circuit - nonsense
  const CapLadder fixed = sanitize_cap_ladder(bad, 150.0f);
  assert(cap_ladder_is_monotonic(fixed));
  const CapLadder def{};
  assert(fixed.seat_ma == def.seat_ma);
  assert(fixed.popoff_ma == def.popoff_ma);

  // Firmware must always see a circuit fault before the hardware comparator.
  CapLadder high{};
  high.circuit_ma = 200.0f;
  const CapLadder clamped = sanitize_cap_ladder(high, 150.0f);
  assert(clamped.circuit_ma <= 150.0f * 0.9f + 1e-3f);
  assert(cap_ladder_is_monotonic(clamped));

  CapLadder z{};
  z.seat_frames = 0;
  z.min_valid_samples = 0;
  const CapLadder zf = sanitize_cap_ladder(z, 150.0f);
  assert(zf.seat_frames >= 1 && zf.min_valid_samples >= 1);
}

void test_rehome_to_the_seat_is_never_skipped() {
  // Ordinary small moves are noise.
  assert(skip_small_move(2.0f, 5.0f, 42.0f, false, true));
  assert(!skip_small_move(12.0f, 5.0f, 42.0f, false, true));
  // Believed at 0 %, re-homing to 0 %: must still drive to the seat.
  assert(!skip_small_move(0.0f, 5.0f, 0.0f, true, false));
  assert(!skip_small_move(0.0f, 5.0f, 0.0f, true, true));
  // Not confident, plain close to 0 %: also drives to the seat.
  assert(!skip_small_move(0.0f, 5.0f, 0.0f, false, false));
  // Confident and already at 0 %: nothing to do.
  assert(skip_small_move(0.0f, 5.0f, 0.0f, false, true));
}

// 1. sal z4 2026-12-25: each learn ended its last close on the seal ("no wall 701
// counts past the seal ... taking the seal as the seat"), and the commanded 100 %
// re-homed from that confirmed 0 % first. A close from 0 % gets only the seat
// approach margin (15 %), and the press ran on toward the wall past it:
// MECHANICAL_OVERRUN at 466/466 counts (37.0 mA, learn 1), BLOCKED at 498/508
// (45.4 mA, learn 2; the back-off retry found the wall). The open leg can start
// from the seat the learn confirmed; only a believed 0 % re-homes.
void test_open_from_a_seat_the_last_stop_confirmed_does_not_rehome() {
  // The two ceilings in the evidence: 0 % + 15 % of 100 % = 1761 / 1989 counts.
  for (const auto &c : {std::pair<uint32_t, uint32_t>{1761, 466}, {1989, 508}}) {
    MoveCeilingInputs in = close_inputs();
    in.drive_to_endstop = true;
    in.position_confident = true;
    in.learned_stroke_ms = 19000;
    in.learned_stroke_counts = c.first;
    in.remaining_fraction = 0.15f;
    assert(compute_move_ceiling(in).limit_counts == c.second);
  }

  // Controller sequence, with the flag the controller keeps per zone.
  bool seat_confirmed = false;     // boot
  bool confident = false;
  float pos = 0.0f;                // restored from NVS
  assert(rehome_before_open(true, seat_confirmed, confident, pos) && "boot: re-home");

  seat_confirmed = true;           // learn OK: last close pass confirmed the seat
  confident = true;
  pos = 0.0f;
  assert(!rehome_before_open(true, seat_confirmed, confident, pos) &&
         "the open to 100 % after a learn starts from the learned seat");

  seat_confirmed = false;          // motor started: open by count to 100 %
  pos = 100.0f;
  assert(rehome_before_open(true, seat_confirmed, confident, pos) && "100 % -> 40 %: re-home");

  seat_confirmed = true;           // the re-home's close confirmed its endpoint
  pos = 0.0f;
  assert(!rehome_before_open(true, seat_confirmed, confident, pos));

  // 0 % without a stop that confirmed it (a count close clamped at 0, a reset
  // guide hint, a fault cleared position confidence): still re-homes.
  assert(rehome_before_open(true, false, true, 0.0f));
  assert(rehome_before_open(true, true, false, 0.0f));
  assert(rehome_before_open(true, true, true, 3.0f));
  // A policy that does not ask for a re-home is unchanged.
  assert(!rehome_before_open(false, false, false, 40.0f));
}

}  // namespace


// The drive loop's window follows the ceiling as it stands: a breakaway lift
// raises it mid-move, and the profile limit stays the outer bound.
void test_drive_window_follows_a_lifted_ceiling() {
  assert(drive_window_ms(38000, 26436) == 26436);
  assert(drive_window_ms(38000, 38000) == 38000 && "lifted: the window opens with it");
  assert(drive_window_ms(38000, 60000) == 38000 && "never past the profile limit");
  assert(drive_window_ms(5000, 26436) == 5000);
}

// The fault evidence's own NVS blob: a round trip, and a blob of another size
// or version is ignored instead of misread.
void test_fault_evidence_blob_round_trip_and_rejects_others() {
  lv6::MotorFaultEvidence ev{};
  ev.code = lv6::FaultCode::MECHANICAL_OVERRUN;
  ev.breach = lv6::FaultBreach::WINDOW;
  ev.ceiling_lifted = 1;
  ev.run_ms = 26436;
  ev.ceiling_ms = 38000;
  ev.counts = 2110;
  ev.ceiling_counts = 3000;
  ev.contact_count = 241;
  ev.breakover_count = 1020;
  ev.start_pos_pct = 72.2f;
  ev.last_ma = 32.1f;
  ev.plateau_ma = 31.4f;
  uint8_t blob[lv6::MOTOR_FAULT_EVIDENCE_BLOB_SIZE];
  lv6::pack_fault_evidence(ev, blob);
  lv6::MotorFaultEvidence back{};
  assert(lv6::unpack_fault_evidence(blob, sizeof(blob), back));
  assert(back.code == ev.code && back.breach == ev.breach && back.ceiling_lifted == 1);
  assert(back.run_ms == 26436 && back.counts == 2110 && back.ceiling_counts == 3000);
  assert(back.contact_count == 241 && back.breakover_count == 1020);
  assert(std::fabs(back.start_pos_pct - 72.2f) < 1e-4f && std::fabs(back.plateau_ma - 31.4f) < 1e-4f);

  lv6::MotorFaultEvidence untouched{};
  untouched.counts = 7;
  assert(!lv6::unpack_fault_evidence(blob, sizeof(blob) - 1, untouched) && "other size");
  assert(!lv6::unpack_fault_evidence(nullptr, sizeof(blob), untouched));
  uint8_t other[sizeof(blob)];
  std::memcpy(other, blob, sizeof(blob));
  other[0] = 3;  // a version this build does not know
  assert(!lv6::unpack_fault_evidence(other, sizeof(other), untouched) && "other version");
  std::memcpy(other, blob, sizeof(blob));
  other[sizeof(uint32_t)] = 99;  // code byte out of range
  assert(!lv6::unpack_fault_evidence(other, sizeof(other), untouched));
  assert(untouched.counts == 7 && "a rejected blob leaves the output alone");
  std::memcpy(other, blob, sizeof(blob));
  other[0] = 1;  // v1 tag on a v2-sized blob: neither layout
  assert(!lv6::unpack_fault_evidence(other, sizeof(other), untouched));

  // v2: recovered + retry_seat_count round-trip.
  lv6::MotorFaultEvidence blocked{};
  blocked.code = lv6::FaultCode::BLOCKED;
  blocked.counts = 624;
  lv6::mark_fault_evidence_recovered(blocked, 2193);
  assert(blocked.recovered == 1 && blocked.retry_seat_count == 2193);
  lv6::pack_fault_evidence(blocked, blob);
  lv6::MotorFaultEvidence r2{};
  assert(lv6::unpack_fault_evidence(blob, sizeof(blob), r2));
  assert(r2.recovered == 1 && r2.retry_seat_count == 2193 && r2.counts == 624);
  lv6::MotorFaultEvidence none{};
  lv6::mark_fault_evidence_recovered(none, 100);
  assert(none.recovered == 0 && none.retry_seat_count == 0 && "no record, nothing to mark");

  // v1 blobs (build 346, the five BLOCKED records) migrate as not recovered.
  static_assert(lv6::MOTOR_FAULT_EVIDENCE_V1_BLOB_SIZE < lv6::MOTOR_FAULT_EVIDENCE_BLOB_SIZE, "v2 appends");
  static_assert(lv6::MOTOR_FAULT_EVIDENCE_V1_BLOB_SIZE == 60, "the v1 blob size of build 346 (origin/main 85b60be)");
  uint8_t v1[lv6::MOTOR_FAULT_EVIDENCE_V1_BLOB_SIZE];
  const uint32_t one = 1;
  std::memcpy(v1, &one, sizeof(one));
  std::memcpy(v1 + sizeof(one), &ev, sizeof(v1) - sizeof(one));
  lv6::MotorFaultEvidence m{};
  m.recovered = 1;
  m.retry_seat_count = 5;
  assert(lv6::unpack_fault_evidence(v1, sizeof(v1), m));
  assert(m.code == ev.code && m.counts == 2110 && m.contact_count == 241 && m.epoch_s == ev.epoch_s);
  assert(m.recovered == 0 && m.retry_seat_count == 0);
  uint32_t two = 2;
  std::memcpy(v1, &two, sizeof(two));
  assert(!lv6::unpack_fault_evidence(v1, sizeof(v1), m) && "a v2 tag needs the v2 length");

  assert(std::strcmp(lv6::fault_breach_to_string(lv6::FaultBreach::COUNTS), "counts") == 0);
  assert(std::strcmp(lv6::ceiling_source_name(static_cast<uint8_t>(CeilingSource::LEARNED)), "learned") == 0);
  assert(std::strcmp(lv6::ceiling_source_name(static_cast<uint8_t>(CeilingSource::FLOOR)), "floor") == 0);
}

// A restart restores every learned field of the telemetry blob. 1. sal z5
// 2026-12-25: working range 1849 counts on build 346, full stroke with 0 after
// the OTA to 347, because the boot copied fields one by one and stroke_model,
// the seating depth, the count deadzone and the counters were not among them.
void test_boot_restores_every_learned_telemetry_field() {
  // A new field must be placed: restored (the default) or kept from this boot
  // in restore_persisted_telemetry(). Then update this size and the checks.
  static_assert(sizeof(lv6::MotorTelemetry) == 124, "MotorTelemetry changed: decide whether a restart restores it");

  lv6::MotorTelemetry saved{};
  saved.movement_count = 4101;
  saved.open_count = 2050;
  saved.close_count = 2051;
  saved.last_open_endstop_ms = 22855;
  saved.last_close_endstop_ms = 23432;
  saved.learned_open_ms = 22855;
  saved.learned_close_ms = 23432;
  saved.learned_open_ripples = 1899;
  saved.learned_close_ripples = 1899;
  saved.deadzone_ms = -12;
  saved.drift_percent = 1.5f;
  saved.movements_since_learn = 37;
  saved.last_learn_ms = 123456;  // a previous boot's clock
  saved.calibration_retries = 2;
  saved.blocked = true;
  saved.present = false;
  saved.presence_known = false;
  saved.mean_current_ma = 27.5f;
  saved.mean_open_current_ma = 26.5f;
  saved.mean_close_current_ma = 28.5f;
  saved.current_position_pct = 12.0f;
  saved.pin_engage_close_ripples = 348;
  saved.stroke_model = lv6::StrokeModel::WORKING_RANGE;
  saved.pin_engage_open_ripples = 1551;
  saved.contact_to_stop_close_ripples = 1849;
  saved.deadzone_ripples = 31;
  saved.learned_open_current_factor = 1.21f;
  saved.learned_close_current_factor = 1.64f;
  saved.learned_open_confidence = 3;
  saved.learned_close_confidence = 4;
  saved.last_open_candidate_factor = 1.25f;
  saved.last_close_candidate_factor = 1.66f;
  saved.last_open_peak_ma = 41.5f;
  saved.last_close_peak_ma = 37.8f;
  saved.last_learning_sample_valid = true;
  saved.last_fault_code = lv6::FaultCode::BLOCKED;

  // What this boot already knows when the blob loads.
  lv6::MotorTelemetry live{};
  live.present = true;
  live.presence_known = true;
  live.blocked = false;
  live.current_position_pct = 0.0f;

  const lv6::MotorTelemetry t = lv6::restore_persisted_telemetry(live, saved, 5000);

  // The working-range model, the fields build 347 dropped.
  assert(t.stroke_model == lv6::StrokeModel::WORKING_RANGE && "a working-range zone stays one");
  assert(t.contact_to_stop_close_ripples == 1849 && "working_ripples / seating depth");
  assert(t.pin_engage_open_ripples == 1551);
  assert(t.deadzone_ripples == 31);
  assert(t.open_count == 2050 && t.close_count == 2051);
  assert(t.last_open_endstop_ms == 22855 && t.last_close_endstop_ms == 23432);
  assert(std::fabs(t.drift_percent - 1.5f) < 1e-6f);
  assert(t.calibration_retries == 2);
  // Restored before as well.
  assert(t.movement_count == 4101 && t.movements_since_learn == 37);
  assert(t.learned_open_ms == 22855 && t.learned_close_ms == 23432 && t.deadzone_ms == -12);
  assert(t.learned_open_ripples == 1899 && t.learned_close_ripples == 1899);
  assert(t.pin_engage_close_ripples == 348);
  assert(t.mean_current_ma == 27.5f && t.mean_open_current_ma == 26.5f && t.mean_close_current_ma == 28.5f);
  assert(t.learned_open_current_factor == 1.21f && t.learned_close_current_factor == 1.64f);
  assert(t.learned_open_confidence == 3 && t.learned_close_confidence == 4);
  assert(t.last_open_candidate_factor == 1.25f && t.last_close_candidate_factor == 1.66f);
  assert(t.last_open_peak_ma == 41.5f && t.last_close_peak_ma == 37.8f);
  assert(t.last_learning_sample_valid && t.last_fault_code == lv6::FaultCode::BLOCKED);
  // This boot's own.
  assert(t.last_learn_ms == 5000 && "the relearn clock restarts at this boot");
  assert(t.present && t.presence_known && "the driver probe of this boot");
  assert(!t.blocked && "blocked is the caller's decision from last_fault_code");
  assert(t.current_position_pct == 0.0f && "the position has its own key");

  // A full-stroke zone stays one, and a byte no build wrote reads as full stroke.
  saved.stroke_model = lv6::StrokeModel::FULL_STROKE;
  assert(lv6::restore_persisted_telemetry(live, saved, 0).stroke_model == lv6::StrokeModel::FULL_STROKE);
  saved.stroke_model = static_cast<lv6::StrokeModel>(7);
  assert(lv6::restore_persisted_telemetry(live, saved, 0).stroke_model == lv6::StrokeModel::FULL_STROKE);
}

int main() {
  test_boot_restores_every_learned_telemetry_field();
  test_rehome_to_the_seat_is_never_skipped();
  test_open_from_a_seat_the_last_stop_confirmed_does_not_rehome();
  test_close_ceiling_never_exceeds_destruction();
  test_travel_scaling_tightens_a_partial_move();
  test_untrusted_position_is_identical_to_a_full_stroke();
  test_timed_and_user_max_can_only_lower();
  test_uncalibrated_bootstrap_and_refusal();
  test_directions_are_not_symmetric();
  test_floor_applies();
  test_drive_window_follows_a_lifted_ceiling();
  test_fault_evidence_blob_round_trip_and_rejects_others();

  test_trip_is_offset_immune();
  test_trip_is_clamped_and_cannot_be_disabled();

  test_healthy_transient_fires_nothing();
  test_close_popoff_is_ungated();
  test_set_pin_breakaway_is_not_a_jam();
  test_seat_cap_requires_a_seated_phase();
  test_open_cap_does_not_arm_during_breakaway();
  test_circuit_fault_wins_and_ignores_blanking();
  test_short_frames_do_not_advance_mean_rungs();
  test_counter_resets_on_a_clean_frame();
  test_sanitize_rejects_a_reordered_ladder_wholesale();

  std::printf("safety_limits: all assertions passed\n");
  return 0;
}
