// =============================================================================
// LV6 Config Store — ESPHome Component Header
// =============================================================================
// NVS persistence for device configuration, zone settings, and motor telemetry.
// Ported from lib/config_store/ with ESPHome Component lifecycle.
// =============================================================================

#pragma once

#include <utility>

#include "esphome/core/component.h"
#include "lv6_types.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

namespace lv6 {

class Lv6ConfigStore : public esphome::Component {
 public:
  float get_setup_priority() const override { return esphome::setup_priority::HARDWARE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  // Thread-safe config access
  /// Whole config by value: ~2.6 KiB on the caller's stack. Prefer read() or a
  /// section getter on task stacks (lv6_valve, lv6_ripple) and in nested calls.
  DeviceConfig get_config() const;
  /// Run f(const DeviceConfig &) under the store mutex without copying the config.
  /// f must be short and must not call back into the store (the mutex is not recursive).
  template <typename F> auto read(F &&f) const -> decltype(f(std::declval<const DeviceConfig &>())) {
    struct Unlock {
      SemaphoreHandle_t m;
      ~Unlock() {
        if (m != nullptr)
          xSemaphoreGive(m);
      }
    } unlock{mutex_};
    if (mutex_ != nullptr)
      xSemaphoreTake(mutex_, portMAX_DELAY);
    return f(static_cast<const DeviceConfig &>(config_));
  }
  MotorConfig get_motor_config() const;
  SensorConfig get_sensor_config() const;
  ZoneConfig get_zone_config(uint8_t zone) const;
  ManifoldType get_manifold_type() const;
  ProbeConfig get_probe_config() const;
  SystemConfig get_system_config() const;
  TempSource get_zone_temp_source(uint8_t zone) const;
  void get_zone_ble_mac_str(uint8_t zone, char *ble, size_t ble_len) const;
  void get_zone_sensor_id_str(uint8_t zone, char *out, size_t out_len) const;
  void set_config(const DeviceConfig &config);
  void mark_dirty();
  /// Cancel the debounce timer and commit the current config to NVS now.
  /// Call before OTA / reboot so a pending 1s dirty write is not lost.
  void flush_now();

  // Individual section updates
  void update_zone(uint8_t zone, const ZoneConfig &zone_cfg);
  void update_system(const SystemConfig &system);
  void update_control(const ControlConfig &ctrl);
  void update_probes(const ProbeConfig &probes);
  /// Atomically set one zone return probe (avoids read-modify-write races).
  void set_zone_return_probe(uint8_t zone, int8_t probe);
  void update_pid(const PIDParams &pid);
  void update_motor(const MotorConfig &motor);
  void update_sensor_config(const SensorConfig &sensor_config);
  void update_balancing(const BalancingConfig &balancing);
  void update_authority(const AuthorityConfig &authority);
  AuthorityConfig get_authority_config() const;
  void update_house_physics(const HousePhysicsConfig &house);
  HousePhysicsConfig get_house_physics() const;
  void update_groups(const GroupsConfig &groups);
  GroupsConfig get_groups() const;

  // Motor telemetry persistence (calibration data)
  void save_motor_telemetry(uint8_t motor, const MotorTelemetry &telemetry);
  bool load_motor_telemetry(uint8_t motor, MotorTelemetry &telemetry);
  /// Last known valve positions (all motors in one small blob), so a reboot
  /// knows roughly where each motor stood relative to its endstop.
  void save_motor_positions(const float *pos, size_t count);
  bool load_motor_positions(float *pos, size_t count);
  /// Evidence from a motor's last fault (MotorFaultEvidence), one key per motor.
  void save_motor_fault_evidence(uint8_t motor, const MotorFaultEvidence &ev);
  bool load_motor_fault_evidence(uint8_t motor, MotorFaultEvidence &ev);

  /// User preference: keep motor drivers armed across reboot. Missing key →
  /// returns false from load (caller keeps boot default).
  void set_drivers_enabled_pref(bool enabled);
  bool load_drivers_enabled_pref(bool *out) const;
  /// What the learned balance factors are deviations from (Lv6ZoneController::balance_basis_).
  void set_balance_basis(uint32_t basis);
  bool load_balance_basis(uint32_t *out) const;
  /// ΔT-learned share factors (dt_balance.h), one per zone. Own key: survives section resets.
  void set_balance_dt(const float (&f)[NUM_ZONES]);
  bool load_balance_dt(float (&f)[NUM_ZONES]) const;
  /// Learned floor response time per loop (floor_response.h): hours (NaN: none) and sample count.
  void set_floor_response(const float (&lag_h)[NUM_ZONES], const uint8_t (&samples)[NUM_ZONES]);
  bool load_floor_response(float (&lag_h)[NUM_ZONES], uint8_t (&samples)[NUM_ZONES]) const;

  // Maintenance helpers
  bool erase_namespace();
  bool erase_namespace_and_restart();

 protected:
  // Current NVS namespace. Legacy HeatValve-era namespace "hv6" is migrated once
  // on first boot after the rename (see migrate_legacy_nvs_namespace_).
  static constexpr const char *NVS_NAMESPACE = "lv6";
  static constexpr const char *NVS_NAMESPACE_LEGACY = "hv6";
  static constexpr const char *KEY_CONFIG = "config";
  static constexpr const char *KEY_MOTOR_PFX = "mot";
  static constexpr const char *KEY_MOTOR_POS = "motpos";
  static constexpr const char *KEY_MOTOR_EVIDENCE_PFX = "motev";  ///< motev0..5: u32 version + MotorFaultEvidence
  static constexpr const char *KEY_SENSORS = "sensors";  // BLE pairing, survives main-blob resets
  static constexpr const char *KEY_ZONES = "zones";      // Zone config, survives main-blob resets
  // Remaining global-settings sections, each mirrored to its own durable key so
  // user settings (preheat, authority, balancing, ...) survive a
  // legacy main-config reset just like zones/sensors do.
  static constexpr const char *KEY_SYSTEM = "system";
  static constexpr const char *KEY_CONTROL = "control";
  static constexpr const char *KEY_PROBES = "probes";
  static constexpr const char *KEY_PID = "pid";
  static constexpr const char *KEY_MOTOR_CFG = "motorcfg";  // distinct from per-motor telemetry mot0..5
  static constexpr const char *KEY_MANIFOLD = "manifold";
  static constexpr const char *KEY_BALANCING = "balancing";
  static constexpr const char *KEY_AUTHORITY = "authority";
  static constexpr const char *KEY_HOUSE_PHYS = "housephys";
  static constexpr const char *KEY_GROUPS = "groups";
  /// Persisted motor-driver arm preference (u8 0/1). Separate from MotorConfig
  /// so toggling it does not bump MOTOR_CONFIG_VERSION / reset tuning.
  static constexpr const char *KEY_DRIVERS_EN = "drven";
  static constexpr const char *KEY_BALANCE_BASIS = "balbasis";  ///< u32, own key: no section reset
  static constexpr const char *KEY_BALANCE_DT = "baldt";        ///< u32 version + float[NUM_ZONES]
  static constexpr uint32_t BALANCE_DT_VERSION = 1;
  static constexpr const char *KEY_FLOOR_RESPONSE = "flrlag";   ///< u32 version + float[NUM_ZONES] + u8[NUM_ZONES]
  static constexpr uint32_t FLOOR_RESPONSE_VERSION = 1;
  static constexpr uint64_t DIRTY_DELAY_US = 1000000ULL;  // 1 second
  // Dedicated NVS persistence task — keeps flash commits off the main loop
  // task so loopTask isn't blocked for the 50–500 ms a commit can take.
  // Pinned to Core 1, low priority, modest stack. Triggered by save_sem_.
  static constexpr uint32_t NVS_TASK_STACK = 8192;
  static constexpr UBaseType_t NVS_TASK_PRIO = 1;
  static constexpr BaseType_t NVS_TASK_CORE = 1;

  void load_config_();
  void save_config_();
  /// One-time copy of keys from NVS_NAMESPACE_LEGACY ("hv6") → NVS_NAMESPACE
  /// ("lv6") when the new namespace is empty. Safe no-op otherwise.
  void migrate_legacy_nvs_namespace_();
  static bool nvs_namespace_has_config_(const char *ns);

  /// Persist/restore the sensor pairing (BLE MAC + temp source) under KEY_SENSORS,
  /// independent of the main config blob's version gate. Called from save_config_/
  /// load_config_ with an already-open NVS handle.
  void save_sensor_config_(nvs_handle_t handle, const SensorConfig &sensor);
  /// Returns true if a valid durable sensor blob was found and applied.
  bool load_sensor_config_(nvs_handle_t handle);

  /// Persist/restore the zone configuration array under KEY_ZONES, independent of
  /// the main config blob's version gate (same rationale as the sensor pairing —
  /// keeps area/pipe/wall settings across legacy main-config resets). Called from
  /// save_config_/load_config_ with an already-open NVS handle.
  void save_zone_config_(nvs_handle_t handle, const ZoneConfig (&zones)[NUM_ZONES]);
  /// Returns true if a valid durable zone blob was found and applied.
  bool load_zone_config_(nvs_handle_t handle);

  static void dirty_timer_cb_(void *arg);
  static void nvs_task_entry_(void *arg);
  void nvs_task_loop_();
  void read_balance_basis_();
  void write_balance_basis_();
  void read_balance_dt_();
  void write_balance_dt_();
  void read_floor_response_();
  void write_floor_response_();

  DeviceConfig config_{};
  SemaphoreHandle_t mutex_ = nullptr;
  SemaphoreHandle_t save_sem_ = nullptr;
  TaskHandle_t nvs_task_ = nullptr;
  esp_timer_handle_t dirty_timer_ = nullptr;
  volatile bool save_pending_ = false;
  uint32_t balance_basis_ = 0;
  bool balance_basis_known_ = false;
  volatile bool balance_basis_dirty_ = false;
  float balance_dt_[NUM_ZONES]{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
  bool balance_dt_known_ = false;
  volatile bool balance_dt_dirty_ = false;
  float floor_lag_h_[NUM_ZONES]{NAN, NAN, NAN, NAN, NAN, NAN};
  uint8_t floor_lag_samples_[NUM_ZONES]{};
  bool floor_response_known_ = false;
  volatile bool floor_response_dirty_ = false;
  bool initialized_ = false;
};

}  // namespace lv6
