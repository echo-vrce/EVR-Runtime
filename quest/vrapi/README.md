# libvrapi.so for the kit

- `stage.c`: the APK's `libvrapi.so`. Picks the library that does the work (an installed version's or a pack's `libvrapi.so`, else
  `libevr_vrapi.so`) and jumps there. A chosen library that cannot be loaded or lacks a needed function is passed over.
- `exports.txt`: every VrApi function the game's own library offers. `gen_stage.py` makes the jumps from it, `gen_missing.py`
  answers for the functions the shim does not have.
- `shim/`: VrApi on OpenXR, from the EchoFrame project (MIT, `shim/LICENSE`).
- `test_stage.sh`: four cases on a device or emulator (own library, library from outside, one that lacks functions, one that is gone).
  Measured on an emulator: 0 failed. Not tested on a headset.
