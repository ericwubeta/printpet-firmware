# Spirit host checks

These checks use dummy printer/account data and never connect to Bambu Cloud or a printer.

`test_mqtt_readonly` compiles the actual MQTT transport and telemetry parser against configuration, allocator, transport and timer fixtures. It checks that one to eight configured printers allocate exactly that many snapshots and that startup failures release all allocations before a retry. It also covers read-only requests, external spool data across reconnects, isolation between printers, 8,000 split reports and rejection of incomplete or oversized reports.

`test_ui_readonly` compiles the actual Core page implementation and LVGL. It covers the no-report page set, 0–4 AMS, forward/backward wrapping, progress ETA toggling, detail-page refresh and 2–4-printer overview/detail reentry. No control label/object may be constructed. Generated PPM captures contain only synthetic fixtures.

## Run

Use the existing native C/C++ compiler and CMake. `CJSON_DIR` points to the installed ESP-IDF source tree; the optional UI check uses the existing LVGL dependency from `managed_components/lvgl__lvgl` or an explicit `LVGL_DIR`.

```powershell
cmake -S tests/host -B build-host -DCJSON_DIR=E:/esp-idf/components/json/cJSON -DPRINTPET_UI_TESTS=ON
cmake --build build-host --config Debug
ctest --test-dir build-host -C Debug --output-on-failure
```

For only the transport check, omit `PRINTPET_UI_TESTS`. On another platform, substitute that platform's ESP-IDF path and CMake generator.

The host MQTT translation unit is copied unchanged into the build directory before compilation so that `secrets.h` resolves to the dummy test header, never a developer's private `main/secrets.h`. Test-target compiler options keep assertions enabled in every build configuration.

The LVGL host pool is 128 KiB to accommodate native object/pointer sizes. It tests page behavior and rendering, not ESP32-C3 RAM capacity. Real simultaneous printers, board buttons, audio, sleep/wake and long-run device behavior still require on-device acceptance. Building/testing does not flash hardware.
