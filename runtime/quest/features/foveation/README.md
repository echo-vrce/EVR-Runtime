# foveation

Echo's own foveation, in Echo Arena only: the edge of each eye's image is drawn with fewer pixels. Everywhere else it is off,
as before. EchoCombat's own pattern is never used.

Stock Echo asks VrApi for level 4 ("high top") while a match runs, 0 while paused, and always for the dynamic kind, where the
headset uses only as much as the GPU needs (`vrapi_SetPropertyInt`, properties 15 and 30). VrApi on OpenXR drops both
requests. Here they go to the headset with `XR_FB_foveation`, `XR_FB_foveation_configuration`, `XR_FB_foveation_vulkan` and
`XR_FB_swapchain_update_state`:

- the eyes' swapchain is made with density maps, and Echo gets the headset's own maps in place of the library's flat ones
  (`vrapi_GetTextureSwapChainBufferFoveationVulkan`);
- before each frame the level is told to the headset when it changed: Echo's while an Arena level is loaded, else none.

OpenXR's highest level is 3 ("high"); VrApi's 4 is told as 3, so the pattern may differ a little from stock.

The hooks sit in whichever VrApi library is in use (ours or EchoCombat's). When the headset lacks an extension or refuses a
call, everything stays as it was without this feature; the log says why.

Switches: `evr-off-foveation` (off), `evr-test-foveation` (TEST: the strongest, fixed, everywhere, to see that it reaches the
image). Both are read at the start of the game.

Not checked yet: the look and the gain in a match on a headset.
