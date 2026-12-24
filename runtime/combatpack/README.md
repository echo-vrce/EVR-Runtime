# echocombat-pack.zip

EchoCombat 2.0.10's content (`content/echocombat/...`) and `PowerBoost.ini`, made with
`runtime/tools/make_combat_pack.py --zip`. `release.yml` unpacks it beside `evr-runtime.dll`; without it EchoCombat is off.

The announcer's CIRCUIT BREAKER is `circuit_breaker.wav`, not EchoCombat's `assets/vo/point.wav`: after building the zip anew, put it in
with `runtime/tools/replace_callout.py`. The Quest's `content-combat.zip` has the same line.
