"""Compile actual firmware functions with host-only I/O stubs for CR regressions.

Requires a native C compiler. CC may be a command, e.g. `cc` or `zig cc`.
Only function bodies are extracted; no duplicate implementation is maintained.
Run: python -m unittest discover -s tools -p test_camera_review.py -v
"""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = Path(__file__).resolve().parent / "tests"


def function(source, name):
    """Extract a top-level function, ignoring braces inside strings/comments."""
    match = re.search(r"^[A-Za-z_][^;\n]*\b" + re.escape(name) + r"\s*\([^;{}]*\)\s*\{", source, re.M)
    if not match:
        raise AssertionError(f"Production function missing: {name}")
    start = match.end() - 1
    depth = 0
    pattern = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*.*?\*/|[{}]', re.S)
    for token in pattern.finditer(source, start):
        if token.group() == "{":
            depth += 1
        elif token.group() == "}":
            depth -= 1
            if depth == 0:
                return source[match.start():token.end()]
    raise AssertionError(f"Unterminated function: {name}")


class CameraReviewTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        command = os.environ.get("CC")
        cls.cc = shlex.split(command) if command else [shutil.which("cc") or shutil.which("clang") or shutil.which("gcc") or shutil.which("cl")]
        if not cls.cc[0]:
            raise unittest.SkipTest("Native C compiler required (set CC)")
        cls.directory = tempfile.TemporaryDirectory(prefix="passport-camera-review-")
        cls.addClassCleanup(cls.directory.cleanup)
        cls.work = Path(cls.directory.name)
        cls.executables = {}
        sources = {name: (ROOT / "main" / f"app_{name}.c").read_text(encoding="utf-8")
                   for name in ["camera", "camera_config", "mqtt", "printer", "config", "provision", "poweroff", "wifi"]}
        station_policy = ROOT / 'main/app_wifi_station.h'
        station = function(station_policy.read_text(encoding='utf-8'), 'app_wifi_station_config') if station_policy.exists() else ''
        main = (ROOT / "main/main.c").read_text(encoding="utf-8")
        reader = re.search(r"typedef struct \{.*?\} camera_reader_t;", sources["camera"], re.S).group()
        mqtt = sources["mqtt"][sources["mqtt"].index("static uint32_t parse_color"):sources["mqtt"].index("static void reset_report")]
        cloud_types = sources["provision"][sources["provision"].index("typedef struct {\n    char serial[sizeof"):
                                           sources["provision"].index("static void clear_discovery")]
        audio_bsp = (ROOT / "components/bsp/src/bsp_audio.c").read_text(encoding="utf-8")
        notification = (ROOT / "main/app_notify.c").read_text(encoding="utf-8")
        dma_constants = re.search(r"^enum \{ DMA_DESCRIPTORS = [^;]+;", audio_bsp, re.M).group()
        for kind, replacements in {
            "key_audio": {"DMA": dma_constants, "DRAIN": function(audio_bsp, "bsp_audio_wait_playback"),
                          "NOTIFY": notification[notification.index("#define SAMPLE_RATE"):]},
            "power": {"ACTIVE_JOB": function(sources["mqtt"], "app_mqtt_has_active_job"),
                      "SEQUENCE": function(sources["mqtt"], "app_mqtt_print_transition_sequence"), "MQTT": mqtt,
                      "WAKE": function(main, "screen_wake"), "TICK": function(main, "screen_off_tick"),
                      "KEY": function(main, "screen_off_on_key"), "BOOT_KEY": function(main, "boot_key_gesture")},
            "worker": {"READER": reader, "CURRENT": function(sources["camera"], "current"),
                       "CLOSE": function(sources["camera"], "close_camera"),
                       "STATUS": function(sources["camera"], "status"),
                       "RADIO": function(sources["camera"], "camera_receive_power_policy"),
                       "WORKER": function(sources["camera"], "worker")},
            "transport": {"READER": reader, "CLOSE": function(sources["camera"], "close_camera"),
                          "READ": function(sources["camera"], "read_bytes_inner"),
                          "WRITE": function(sources["camera"], "write_bytes"),
                          "FETCH": function(sources["camera"], "fetch")},
            "transport_reconnect": {"READER": reader, "CLOSE": function(sources["camera"], "close_camera"),
                          "READ": function(sources["camera"], "read_bytes_inner"),
                          "WRITE": function(sources["camera"], "write_bytes"),
                          "FETCH": function(sources["camera"], "fetch")},
            "render": {"READER": reader, "DRAW": function(sources["camera"], "draw_stripe"),
                       "ALLOCATE": function(sources["camera"], "allocate_preview"),
                       "PRESENT": function(sources["camera"], "present_frame"),
                       "OUTPUT": function(sources["camera"], "jpeg_output"),
                       "DECODE": function(sources["camera"], "decode")},
            "render_legacy": {"READER": reader, "DRAW": function(sources["camera"], "draw_stripe"),
                              "DECODE": function(sources["camera"], "decode")},
            "pages": {"PAGES": function(sources["printer"], "apply_page_vis")},
            "poweroff": {"ACTIVE_JOB": function(sources["mqtt"], "app_mqtt_has_active_job"),
                         **{marker: function(sources["poweroff"], name) for marker, name in {
                            "COMMITTED":"app_poweroff_committed", "ACTIVITY":"app_poweroff_activity",
                            "FINISHED":"request_finished", "TASK":"poweroff_task", "POLL":"app_poweroff_poll"}.items()}},
            "pin": {"READER": reader, "CURRENT": function(sources["camera"], "current"),
                    "CONNECT": function(sources["camera"], "connect_camera")},
            "topology": {"MQTT": mqtt, "CLIENT_ID": function(sources["mqtt"], "make_client_id"),
                         "REFRESH": function(sources["printer"], "refresh_all")},
            "settings": {"ROSTER": "\n".join(function(sources["config"], name)
                for name in ["config_machine_count", "config_load_printers", "config_wifi_count"]),
                "HELPERS": "\n".join(function(sources["provision"], name)
                for name in ["hexval", "url_decode", "form_field", "read_body", "json_str", "json_start_chunks",
                             "json_finish_chunks", "json_config_field", "utf8_copy", "printer_serial_valid",
                             "camera_repair_requested", "parse_cloud_selection"]),
                "READER": reader, "VERIFY": function(sources["camera"], "verify_certificate"),
                "GET": function(sources["provision"], "camera_get_handler"),
                "POST": function(sources["provision"], "camera_save_handler"),
                "GET_CFG": function(sources["provision"], "cfg_handler"),
                "SAVE_CFG": function(sources["provision"], "save_handler"),
                "CLOUD_TYPES": cloud_types,
                "DISCOVERY": "\n".join(function(sources["provision"], name)
                for name in ["clear_discovery", "save_cloud_printers", "send_discovery", "discover_handler"])},
            "roster": {"NVS_ROSTER": "\n".join(function(sources["config"], name) for name in [
                "ensure_open", "config_machine_count", "config_load", "config_save_wifi", "config_save_account", "config_wifi_count"])},
            "config": {"NAMESPACE": function(sources["camera_config"], "namespace_for"),
                       "LOAD": function(sources["camera_config"], "camera_config_load")},
            "wifi": {"STATION": station, "CONNECT": function(sources["wifi"], "connect_current"),
                     "HTTP_HELPERS": "\n".join(function(sources["provision"], name) for name in ["hexval", "url_decode", "form_field"]),
                     "JOIN": function(sources["provision"], "joinwifi_handler")},
        }.items():
            fixture = "transport" if kind.startswith("transport") else kind
            text = (FIXTURES / f"camera_review_{fixture}.c").read_text(encoding="utf-8")
            for key, value in replacements.items():
                marker = f"/* @{key}@ */"
                if marker not in text:
                    raise AssertionError(f"Missing fixture marker {marker}")
                text = text.replace(marker, value)
            source = cls.work / f"{kind}.c"
            source.write_text(text, encoding="utf-8")
            output = cls.work / (kind + (".exe" if os.name == "nt" else ""))
            flags = ["-DCAMERA_REUSE_SESSION=" + ("0" if kind == "transport_reconnect" else "1")] if kind.startswith("transport") else []
            inputs = [str(source),
                str(ROOT / "main/app_notify_transition.c"), str(ROOT / "main/app_screen_policy.c"),
                str(ROOT / "main/camera_frame.c"), str(ROOT / "main/camera_rate.c"),
                str(ROOT / "main/camera_geometry.c"), str(ROOT / "main/bambu_cloud.c")]
            if Path(cls.cc[0]).name.lower() in ("cl", "cl.exe"):
                options = ["/nologo", "/std:c11", "/experimental:c11atomics", "/Od", "/W4", "/WX", "/utf-8",
                           "/D_CRT_SECURE_NO_WARNINGS", "/wd4100", "/wd4101", "/wd4189", "/wd4505",
                           "/wd4018", "/wd4389", "/wd4244", "/wd4267", "/wd4127", "/wd4459",
                           "/I" + str(ROOT / "main"), "/I" + str(FIXTURES)]
                options += ["/D" + flag[2:] for flag in flags]
                options += inputs + ["/Fe:" + str(output)]
            else:
                options = flags + ["-std=c11", "-O0", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter", "-Wno-sign-compare",
                    "-I", str(ROOT / "main"), "-I", str(FIXTURES)] + inputs + ["-o", str(output)]
            result = subprocess.run(cls.cc + options, cwd=cls.work,
                                    capture_output=True, encoding="utf-8", errors="replace")
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            cls.executables[kind] = output

    def run_case(self, kind, case):
        result = subprocess.run([str(self.executables[kind]), case], capture_output=True, encoding="utf-8", errors="replace", timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_key_tones_drain_dma_and_respect_their_own_volume(self):
        self.run_case("key_audio", "playback")

    def test_offline_poll_retains_verified_image(self):
        self.run_case("worker", "offline")

    def test_saved_wifi_connection_searches_all_same_ssid_access_points(self):
        self.run_case("wifi", "saved")

    def test_provisioning_join_uses_the_same_signal_priority_policy(self):
        self.run_case("wifi", "provision")

    def test_camera_snapshot_session_is_reused_after_verified_frame(self):
        self.run_case("transport", "reuse")

    def test_camera_session_reconnects_after_request_or_decode_failure(self):
        self.run_case("transport", "failure")

    def test_camera_session_setup_failure_is_not_reused(self):
        self.run_case("transport", "setup-failure")

    def test_camera_reused_session_rejects_changed_identity_during_io(self):
        self.run_case("transport", "identity-io")

    def test_camera_read_ahead_coalesces_small_reads_and_preserves_fragment_order(self):
        self.run_case("transport", "read-ahead")

    def test_camera_read_ahead_discards_prefetch_on_close_and_cancellation(self):
        for case in ["read-ahead-close", "read-ahead-cancel"]:
            self.run_case("transport", case)

    def test_camera_reconnect_mode_and_unverified_stream_models_still_close(self):
        self.run_case("transport_reconnect", "reconnect")
        self.run_case("transport", "stream")

    def test_verified_preview_commits_complete_rgb565_and_dynamic_letterboxes(self):
        for case in ["landscape", "portrait", "small"]:
            self.run_case("render", case)

    def test_preview_errors_and_page_cancellation_retain_previous_image(self):
        for case in ["checksum", "cancel", "cancel-header", "input-failure", "decode-failure", "busy", "allocation", "low-memory"]:
            self.run_case("render", case)

    def test_partial_lcd_failure_ends_stream(self):
        self.run_case("render", "draw-failure")

    def test_legacy_decode_failure_before_output_retains_previous_frame(self):
        self.run_case("render_legacy", "untouched")

    def test_legacy_partial_draw_failure_invalidates_previous_frame(self):
        self.run_case("render_legacy", "partial")

    def test_legacy_successful_clear_counts_as_display_write(self):
        self.run_case("render_legacy", "clear")

    def test_legacy_untouched_failure_restores_displayed_geometry_for_retry(self):
        self.run_case("render_legacy", "retry-geometry")

    def test_measured_fps_window_and_loading_deadline(self):
        self.run_case("render", "rate")

    def test_navigation_bounds_page_memory_during_asynchronous_camera_stop(self):
        self.run_case("pages", "cycle")

    def test_mqtt_client_ids_distinguish_boards_and_boots(self):
        self.run_case("topology", "client-id")

    def test_poweroff_exact_ten_minutes_and_single_deferred_request(self):
        self.run_case("poweroff", "normal")

    def test_deep_wake_consumes_only_the_boot_gesture_not_the_next_press(self):
        self.run_case("power", "boot-key")

    def test_poweroff_guards_all_known_active_jobs_even_offline(self):
        self.run_case("poweroff", "guards")

    def test_poweroff_countdown_resets_on_activity_power_wake_and_clock_reset(self):
        self.run_case("poweroff", "reset")

    def test_job_started_and_finished_between_polls_restarts_poweroff_countdown(self):
        self.run_case("poweroff", "finished-between-polls")

    def test_poweroff_pending_execution_rechecks_inputs_and_wake_priority(self):
        for case in ["queued-key","queued-usb","queued-print","queued-event","queued-wake","lock-busy","adc-error","held","oom"]:
            self.run_case("poweroff", case)

    def test_poweroff_terminal_failures_and_new_activity_restart_safely(self):
        for case in ["late-usb","late-key","late-print","gpio-low","pm-error","wifi-error","battery-error","i2c-error","display-error","button-error","wake-error"]:
            self.run_case("poweroff", case)

    def test_poweroff_without_started_wifi_still_configures_gpio_wake(self):
        self.run_case("poweroff", "wifi-not-started")

    def test_inactive_print_states_sleep_with_or_without_usb(self):
        self.run_case("power", "inactive")

    def test_running_print_sleeps_with_or_without_usb(self):
        self.run_case("power", "running")

    def test_other_printer_stops_poweroff_without_keeping_screen_on(self):
        self.run_case("power", "multi")

    def test_stale_or_uninitialized_printing_state_does_not_keep_awake(self):
        self.run_case("power", "offline")

    def test_usb_changes_leave_screen_and_idle_deadline_alone(self):
        self.run_case("power", "usb")

    def test_start_and_finish_stay_dark_and_still_play_completion_sound(self):
        self.run_case("power", "events")

    def test_initial_historical_states_never_generate_print_transitions(self):
        self.run_case("power", "initial")

    def test_other_printer_events_and_resume_are_detected_independently(self):
        self.run_case("power", "multi-event")

    def test_busy_display_retries_screen_off_before_opening_update_window(self):
        self.run_case("power", "sleep-retry")

    def test_print_sequence_wrap_does_not_wake_display(self):
        self.run_case("power", "wrap")

    def test_stateless_telemetry_and_reconnect_snapshot_do_not_repeat_event(self):
        self.run_case("power", "telemetry")

    def test_configured_screen_timeout_and_always_on(self):
        self.run_case("power", "configured-timeout")

    def test_only_button_activity_extends_the_idle_deadline(self):
        self.run_case("power", "lit-reset")

    def test_delayed_key_wake_still_consumes_the_original_click(self):
        self.run_case("power", "key-retry")

    def test_completed_wake_gesture_does_not_swallow_next_press(self):
        self.run_case("power", "key-retry-completed")

    def test_key_wake_resumes_camera_and_consumes_delayed_click(self):
        self.run_case("power", "key")

    def test_pin_save_failure_retries_until_persisted(self):
        self.run_case("pin", "retry")

    def test_identity_failure_does_not_persist_pin(self):
        self.run_case("pin", "identity")

    def test_unseen_certificate_does_not_persist_pin(self):
        self.run_case("pin", "unseen")

    def test_failed_partial_frame_invalidates_image(self):
        self.run_case("worker", "partial")

    def test_failed_fetch_without_drawing_retains_image(self):
        self.run_case("worker", "untouched")

    def test_first_offline_poll_does_not_invent_image(self):
        self.run_case("worker", "first-offline")

    def test_camera_usb_low_latency_restores_wifi_policy_on_unplug_and_exit(self):
        for case in ["radio-usb", "radio-exit"]:
            self.run_case("worker", case)

    def test_state_delta_does_not_cancel_saved_ams4(self):
        self.run_case("topology", "delta-then-topology")

    def test_nested_empty_topology_confirms_removed_ams(self):
        self.run_case("topology", "nested-empty")

    def test_direct_empty_topology_confirms_removed_ams(self):
        self.run_case("topology", "direct-empty")

    def test_partial_ams_status_is_not_topology(self):
        self.run_case("topology", "partial")

    def test_other_printer_topology_does_not_cancel_restore(self):
        self.run_case("topology", "other-printer")

    def test_truncated_or_null_topology_is_not_confirmation(self):
        self.run_case("topology", "invalid")

    def test_legacy_camera_get_and_save_use_same_identity(self):
        self.run_case("settings", "legacy")

    def test_ordinary_camera_edits_preserve_paired_certificate(self):
        for case in ["pin-host", "pin-code", "pin-disable", "pin-enable", "pin-model", "pin-mode", "pin-omitted", "pin-empty"]:
            self.run_case("settings", case)

    def test_only_explicit_camera_repair_clears_certificate(self):
        for case in ["pin-repair", "pin-repair-encoded", "pin-repair-prefix", "pin-repair-suffix",
                     "pin-repair-value", "pin-repair-nul", "pin-repair-encoded-nul"]:
            self.run_case("settings", case)

    def test_camera_settings_do_not_overwrite_unreadable_configuration(self):
        self.run_case("settings", "pin-load-error")

    def test_camera_settings_save_failure_does_not_restart(self):
        self.run_case("settings", "pin-save-error")

    def test_camera_config_distinguishes_absent_from_unreadable_pin(self):
        for case in ["valid", "absent", "init", "open", "serial", "identity", "host", "code",
                     "model", "cert", "missing-cert", "short-cert", "mode", "invalid-mode"]:
            self.run_case("config", case)

    def test_nvs_printer_takes_precedence(self):
        self.run_case("settings", "nvs")

    def test_sparse_nvs_printer_does_not_inject_legacy(self):
        self.run_case("settings", "sparse")

    def test_placeholder_or_empty_legacy_is_not_a_printer(self):
        self.run_case("settings", "placeholder")

    def test_legacy_identity_survives_nvs_load_failure(self):
        self.run_case("settings", "load-error")

    def test_eight_machine_forms_and_camera_settings(self):
        for case in ["eight-manual", "eight-camera", "eight-select", "eight-discover"]:
            self.run_case("settings", case)

    def test_printer_roster_migrates_old_slots_and_clears_removed_machines(self):
        self.run_case("roster", "migration")


if __name__ == "__main__":
    unittest.main()
