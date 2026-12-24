# effects: no particle effect without its actor (Quest)

Every frame Echo puts an attached effect where its actor is (`CParticleEffectNode3D::OnSimulationAfter`, libr15 0x194f320). When the actor is
not found it takes "no parent", so the effect plays at 0,0,0. The Christmas lobby's teleport party did that in the next level and in the
loading room: its script was gone with the lobby and nobody ended it. Echo removes effects of switched-off actors itself, but skips that check
when the actor's level is gone.

Here such an effect is not updated without its actor. It gets the game's own "take me away" mark (mode 2, `CParticleEffectManager::Update`): at
once when no script holds it, else after a quarter of a second without its actor. An effect whose actor was not found when it was made is
marked the same way (`ResolveAttachment` of the two script nodes). Effects that follow nothing are not touched.

In Echo Arena every particle effect goes, before it is seen. The Quest game's own `CParticleEffectManager::CreateEffect` (0x25eff04) is empty:
only EchoCombat's library makes and draws particles, so none there is the arena's own. Its other effects (models, trails) are no particles
and stay. `features/arena` says when.

The settings row "Remove Combat Particle Effects" is `cdn::HideEffects`: at its start EchoCombat's library finds none of the files that turn
its effects on, so `CreateEffect` stays empty everywhere. That takes shots, explosions, abilities and the Christmas snow.

The rule for lost actors is `runtime/src/effects/stray_effects.h`, shared with PC. The calls are taken in the game's import table. `evr-off-effects` turns it off.
Log: `effects: <name> removed: the actor it follows is gone`, the first 40.

Tests: `tests/test_effects.cpp`, on stand-ins.
