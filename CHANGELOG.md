# Changelog

All notable changes to the TRIX Node Inverter (TN-INV) firmware are listed here.
Releases up to 3.0.3 were published under the name TRIX Deye Gateway.
Versions follow [Semantic Versioning](https://semver.org).

## [3.1.3] - 2026-12-23

### Changed
- The original house picture is back on the Dashboard. It was made by the project owner, so it may be published; the drawn replacement from 3.1.2 is removed.

## [3.1.2] - 2026-12-23

### Changed
- New house picture on the Dashboard, drawn by TRIX (`scripts/draw_house.py`). The file is 20 KB instead of 90 KB.
- The browser flasher manifest uses the product name TRIX Node Inverter.

## [3.1.1] - 2026-12-23

### Fixed
- A browser tab left open during a firmware update kept showing the old web page until it was reloaded by hand. The page now reloads itself when the firmware version changes, and shows the sign-in form when a reboot has ended the session.

## [3.1.0] - 2026-12-23

### Added
- Source code published under the Apache License 2.0.
- Remote control from TRIX: commands `inv_get` and `inv_set`. Off by default; turn on "Remote control from TRIX" in the General card of the node's System page with the admin password. Only selling on/off, export limit mode, energy priority, grid charging, battery shutdown SOC, charge and discharge current, and the time-of-use program can be changed. Every value is checked before anything is written, and each write is read back and logged.

### Changed
- TrixNode is fetched from GitHub; `local.ini` can point the build at a local copy.

## [3.0.4] - 2026-10-24

### Changed
- Product renamed to TRIX Node Inverter (model TN-INV), part of the TRIX Node family. The web page and the default device name use the new name. The internal device type stays `deye-gateway`, so installed units keep receiving updates.

## [3.0.3] - 2026-10-23

First production release for the TRIX ESP32-S3 board.

### Added
- MQTT over TLS (port 8883) with broker certificate verification.
- Remote `reprovision` command: moves a node to the broker TRIX currently assigns, and returns to the previous broker by itself if the new one is unreachable for 5 minutes.
- Signed over-the-air updates through TRIX (Ed25519).
- New local web page with a power flow view and daily energy summary.

### Changed
- RS485 pins fixed to the TRIX board: RX 17, TX 18, DE/RE 16.

### Fixed
- Flash partition layout that caused new boards to restart in a loop.
- Audit log storage that was not being mounted.

[3.0.4]: https://github.com/trix-eng-technology/trix-node-inverter/releases/tag/v3.0.4
[3.0.3]: https://github.com/trix-eng-technology/trix-node-inverter/releases/tag/v3.0.3
