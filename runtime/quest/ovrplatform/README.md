# libovrplatformloader.so: the stand-in for Meta's platform library

Players have no entitlement for a re-signed Echo VR, so Meta's library would refuse. This one answers what the game needs without any Meta
service: the platform is ready, the player has an id and a name, and the microphone works (AAudio).

The id: `ovr_user.txt` (the player's own choice), else `ovr_user_generated.txt` in the shared folder, else its copy in the app's private
folder, else a new random one, saved in both places. A lost id only means signing in once more. See `identity.h`.

`build.sh` builds it and fails when a function in `required_exports.txt` is missing. Tests: `tests/`. Not tested on a headset.
