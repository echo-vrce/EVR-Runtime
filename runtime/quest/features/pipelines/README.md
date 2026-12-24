# features/pipelines: keep the compiled shader pipelines

**On by default; off with `evr-off-pipelines`.**

Echo compiles a shader pipeline the first time something is drawn, and holds a busy lock while it does. At every start it looks for its own
cache, `<temp folder>/vkpipelinecache_<driver id>` (`CGRawInterfaceVK::LoadPipelineCache`), but nothing in libr15 calls the function that writes
it. EchoCombat keeps a cache of its own, but only saves after its effects changed, and without EchoCombat nothing is kept at all.

This writes Echo's file for it: from a slow background thread, 20 s after a good start, whenever the cache grew and then stayed the same for
20 s (or after a minute of growth). At the next start Echo loads the file itself and checks size, vendor, device and driver id. Works with
EchoCombat and without.

- A start that read the file and never reached 600 passes deletes it at the next start.
- `evr-off-pipelines` deletes the file.
- 48 MB at most.
- **It cannot help the first start after an install or a driver update**: everything is still compiled once.

Measured off the headset: file name, format and the save rule against the game's checks. **Not run on a headset**, and that the first lobby
is slow because of pipelines is strongly suspected, not proven: the profiler tells.
