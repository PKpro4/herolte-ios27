# iOS 27 kernel for the Galaxy S7 (herolte): build repository

Builds the XNU kernel of the Galaxy S7 (SM-G930F, Exynos 8890) port. Only kernel source patches and the build workflow are here:
no Apple firmware, no system image, no firmware blobs.

`xnu/ios27` and the workflow come from [wardevsa/ios-a5xelte](https://github.com/wardevsa/ios-a5xelte) at commit `3dab6c6`. That work
builds on [Scion-Project/scion-kernel](https://github.com/Scion-Project/scion-kernel), [Scion-Project/xnu](https://github.com/Scion-Project/xnu)
and [Cypsix/s8plus-ios](https://github.com/Cypsix/s8plus-ios), which the workflow fetches at fixed commits. Each keeps its own licence.

`userside` holds the source of the phone's camera, flashlight and Bluetooth libraries for iOS 27; its workflow fetches Scion's camera
sources at a fixed commit.

`gpu` holds the Metal driver for the Mali-T880: patches to Scion's mali-metal and to Mesa 26.2.6's Midgard compiler, fetched by its workflow.

## What has been seen working on a phone (SM-G930F, iOS 27.2.1)

- Start, touch, display, brightness, Power, Home and volume keys
- Metal on the Mali-T880 with Liquid Glass, the wallpaper and blur
- Wi-Fi, sound, vibration, charging, the front camera's preview
- The back and recents keys (recents opens the app switcher), their light, and the flashlight

Not working or not proven: the rear camera, Bluetooth pairing, the fingerprint reader, telephony. App Store apps do not run.

This is an experiment, not a product: it can stop, restart or lose data. Nothing here is a ready image; you need your own copy of iOS.
