# features/sharpmenu: a sharper menu

**On by default; off with `evr-off-sharpmenu`.**

Echo draws each eye at 1680 x 1760 on Quest 3 and the headset enlarges that to its panel. In the menu, this asks the headset to do so with
quality sharpening (`XR_FB_composition_layer_settings` on the projection layers). In lobbies and matches nothing changes. The work is the
compositor's, on the GPU, which has time to spare in the menu.

It sits between `libvrapi.so` and the OpenXR loader (imports `xrCreateInstance` and `xrEndFrame`), so it works with EchoCombat's library and
with our shim. No extension, or a refused frame: off, one log line.

It does not add detail. For that, raise the texture resolution in Echo's graphics settings by one step (2376 x 2568 with EchoCombat, which
lowers it again in play when the GPU is full).

**Not run on a headset.** Tests: `tests/test_xr_layers.cpp`.
