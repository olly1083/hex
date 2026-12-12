# Nova mobile app (Hex fork)

This Flutter Android app is built from the upstream Hex Customiser frontend and core eye engine, with a phone layout, Android BLE transport, and a separate Games tab that carries over the supplied Hexmon simulator mini-games. Tilt Maze runs natively on Hex: the app sends a one-time start request over Bluetooth, then Hex draws and controls the maze using its own tilt sensor. You can also start it by voice, and it continues without the phone.

Upstream: https://github.com/thehexpet/hex
License: GPL-3.0-or-later. Preserve `LICENSE` and `NOTICE`; published builds must make their source available under the same license and credit The Hex Pet.

## Build

```powershell
flutter pub get
flutter build apk --release
```

APK: `build/app/outputs/flutter-apk/app-release.apk`.

The firmware's BLE friend GATT service is extended with `@link <Hex USB protocol command>` frames. Firmware source is in `../firmware/` and its orientation is configured in `../firmware/main/orient.h`.
