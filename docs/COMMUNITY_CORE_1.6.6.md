# Core 1.6.6 community source

This source builds the Chinese and English versions of Core 1.6.6 with Bambu
account region selection. Build the app with ESP-IDF 5.5.5 and ESP32-C3.
Copy the example secrets file to main/secrets.h with the placeholder values.
Use idf.py -DPRINTPET_ENGLISH=OFF app for Mainland China by default, or
idf.py -DPRINTPET_ENGLISH=ON app for English with Global as the first-use
default. Previously configured China accounts keep their saved region.

The community format is a complete single file for offset zero. It resets
local network and account settings during community installation and keeps
the factory identity untouched. Keep the device powered until setup opens.
The app-only installer in the ordinary GitHub release uses the shared
partition layout and follows the separate installation instructions.

The community installer source, SDK config and packer are in
tools/community-core. In a temporary copy of this source, put the installer
bootloader component directory at the project root. Run prepare.py with the
candidate app, its expected SHA-256, locale and output directory to create
payload.h. Use the installer SDK config to build the bootloader. Rerun the
packer with the built bootloader and the release partition table.

Chinese application SHA-256
93166d954c9db55561cedcfbf300495f11abb11de6fa1da00da60ab55581d447

English application SHA-256
2d1911c56d9a8b3a942c6de8cc5652d8c810851f44525c5da83edde01762b77f

The Chinese app was checked on one device with a China account after both
an application upgrade and clean local configuration. The Global account
flow passed simulated verification, printer selection and status subscription.
See [license terms and notices](../LICENSING.md).
