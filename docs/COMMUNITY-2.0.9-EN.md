# PrintPet Spirit 2.0.9 English community build

The default interface, setup page and captions are in English. The spirits retain
their Mandarin voice samples and the original visual resources. Wi-Fi setup
uses Bambu-Setup at http://192.168.4.1. Printer monitoring uses a Bambu Lab
China-region account. Buttons operate all screens. The community declares
standard device compatibility.

This build is based on the public Spirit 2.0.9 release. The single-file
installer uses the protected layout in the [community installation guide](COMMUNITY-INSTALL.md).
The firmware ends at 0x310000. It preserves factory identity and requires
setting up Wi-Fi and the account again after community installation.

Use ESP-IDF 5.5.5 targeting ESP32-C3 and LVGL 9.6.1. Copy main/secrets.h.example
to main/secrets.h using its example values, then build the app with idf.py app.
The community guide explains how to generate a selected-build manifest from the
application and fixed resources, build the community bootloader and assemble the
merged installer.

- Application SHA-256 0da9af8a88498da826519138845e76d3714cd57d73d416c6202d864058697955
- Community image SHA-256 39b5274bd6a295721c5a4ada9bfafc376fb901fdd0d214814a96a4f6ae51e660

Validation included host-rendered screens, a mock phone setup flow, and fresh
and interrupted installation checks in ESP32-C3 QEMU. The English build awaits
an on-device check.

See [license terms and notices](../LICENSING.md).
