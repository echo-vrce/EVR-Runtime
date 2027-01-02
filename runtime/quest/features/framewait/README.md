# framewait: a slow frame does not wait for the display on top (Quest)

Echo asks for its turn (`xrWaitFrame`, through `vrapi_WaitFrame` in `CVR::BeginFrame`), then works, all on one thread. A frame that takes
13.4 ms at 90 Hz misses the next refresh, and the wait that follows sleeps until the one after. Echo asks VrApi for "extra latency" against
that (`vrapi_SetExtraLatencyMode(1)`), but the VrApi libraries built on OpenXR answer 0 and do nothing.

In the headset recordings of 2026-12-23 to 25 the seconds in which the CPU needed longer than a refresh had 12.7 to 13.4 ms of work and
3.9 to 4.8 ms of waiting a frame. (The profiler times `vrapi_WaitFrame` and `vrapi_BeginFrame` together, so a part of that may be another wait.)

Here, while frames are slow, a second thread calls `xrWaitFrame` for the next frame as soon as `xrBeginFrame` of this one has returned. OpenXR
allows that, and Unity and Unreal work so. When the game comes for its turn, it is there. `ahead.h` keeps the rules: never two waits at
once, one begin for each wait, no wait under way when the session ends.

- On after two slow frames (over 85 % of a refresh), off again after about a second without any. Fast frames are as before.
- Echo Arena waits as Echo does.
- If the headset refuses a wait ahead, the feature is off until the next start, and the game waits itself.
- The price: in slow moments the game may start a frame up to one refresh after the time it was promised, so hands can lag a little more.

`evr-off-framewait` turns it off. Log: `framewait: on`, then `framewait: N frames, M waited for ahead, K of them ready in time`.

Test: `tests/test_framewait.cpp`, against a stand-in display that ticks at 90 Hz: 13.4 ms of work took 22.2 ms a frame before and 13.5 ms with
this. **Not yet run on a headset**, so the real gain is not known. By the recordings: 56 -> about 69 FPS in the slow seconds of a Combat fight.
