# effects: no particle effect without its actor (Quest)

Every frame Echo puts an attached effect where its actor is (`CParticleEffectNode3D::OnSimulationAfter`, libr15 0x194f320). When the actor is
not found it takes "no parent", so the effect plays at 0,0,0. The Christmas lobby's teleport party did that in the next level and in the
loading room: its script was gone with the lobby and nobody ended it. Echo removes effects of switched-off actors itself, but skips that check
when the actor's level is gone.

Here such an effect is not updated without its actor. It gets the game's own "take me away" mark (mode 2, `CParticleEffectManager::Update`): at
once when no script holds it, else after a quarter of a second without its actor. An effect whose actor was not found when it was made is
marked the same way (`ResolveAttachment` of the two script nodes). Effects that follow nothing are not touched.

When the game frees an effect it walks the handles that scripts hold on it, which lie in the scripts' own memory. A level that unloads can
have freed that memory: the game then followed whatever stood there and crashed on leaving a lobby (libr15 0x194fa00, 2026-12-29). So the
list is looked through first (`CParticleEffectNode3D::UnloadAndShutdown`) and ends at the first handle that is not this effect's.

## The loading that never ended
Echo stood still in Combat's part of the lobby (Quest 3, 2026-12-31, `evr-freeze.txt`). It has two threads for tasks. One made a new effect:
EchoCombat's `CreateEffect` holds the lock of `CParticleEffectManager` (+0x10) while `Alloc` loads the effect's file and waits for it. The other
ended an effect (`DestroyEffect`) and waited for that lock. The file's last step is a task too, which the game's main thread may not take, so
nobody was left to do it.

`effect_load_quest.cpp` takes `Alloc`'s call of `CParticleEffectNode3D::Load`: the lock is free while a file that is not loaded yet is, and
taken again before `Alloc` goes on, which looks nothing up before the call that it uses after it. New files load one at a time. A second one
waits half a second at most, then that effect is left out as if its file were missing (`Alloc`'s own way out), so that its thread is free.
Effects that are loaded already do not notice any of it. The manager is read from x19, where `Alloc` keeps it; the code around is checked
first. Not covered: two threads that wait for other kinds of files. Log: `effects: loading: on`, and a line for each effect that took 100 ms
or was left out. Tests: `tests/test_effect_load.cpp`; `tests/real_load.cpp` runs it in `Alloc` of a real libr15.so.

In Echo Arena every particle effect goes, before it is seen. The Quest game's own `CParticleEffectManager::CreateEffect` (0x25eff04) is empty:
only EchoCombat's library makes and draws particles, so none there is the arena's own. Its other effects (models, trails) are no particles
and stay. `features/arena` says when.

The settings row "Combat Particles", set to Off, is `cdn::HideEffects`: at its start EchoCombat's library finds none of the files that turn
its effects on, so `CreateEffect` stays empty everywhere. That takes shots, explosions, abilities and the Christmas snow.

The rule for lost actors is `runtime/src/effects/stray_effects.h`, shared with PC. The calls are taken in the game's import table. `evr-off-effects` turns it off.
Log: `effects: <name> removed: the actor it follows is gone`, the first 40.

Tests: `tests/test_effects.cpp`, on stand-ins.
