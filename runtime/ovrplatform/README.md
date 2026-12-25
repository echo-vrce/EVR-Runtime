# LibOVRPlatform64_1.dll stand-in (PC)

A local replacement for Meta's Oculus Platform SDK loader, so Echo VR's OVR provider (`pnsovr.dll`) can sign in
without a Meta session.

## Why

Echo VR was delisted. Meta's real `LibOVRPlatform64_1.dll` (from the Oculus runtime) then reports the viewer as
**not entitled** and returns **no logged-in user**, so `pnsovr.dll` refuses login with *"Log in request failed: One or
more prerequisites are missing"* — the org-scoped id, Oculus username and user proof never resolve.

This DLL exports the same Oculus Platform C functions `pnsovr` uses (every symbol it imports from
`LibOVRPlatform64_1.dll`, plus the `ovr_PlatformInitializeWindows*` entry points it resolves at runtime) and answers
them locally: platform init succeeds, the entitlement check comes back entitled, and the logged-in user / org id /
username / proof are present. `pnsovr` then runs its **normal** flow and Echo signs in to the community server with its
own config. **No patching of `pnsovr` is needed.** Friends, rooms, invites and purchases return empty or a
non-transient "not available" error that the game logs and ignores; the VoIP calls are present but produce nothing
(the game encodes and decodes voice itself, with `pnsrad`'s Opus).

The microphone is real (`microphone_pc.h`): `pnsovr` is the game's source of microphone samples, so
`ovr_Microphone_GetPCM` returns 48 kHz mono sound captured with WASAPI from the microphone chosen in the VR runtime, or
from the Windows default recording device. `ovrplatform_standin.log` says which one was opened and how loud it is.

The design follows EchoQuestXR (EchoFrame)'s Steam Frame Platform SDK stand-in, ported to Win32.

## How it loads

`pnsovr.dll` imports `LibOVRPlatform64_1.dll` by bare name, so the Windows loader resolves it from the executable's
directory (`bin\win10`) first. Dropping this DLL there makes `pnsovr` use it instead of Meta's copy on the Oculus
runtime path.

## Identity

The reported user id (`OVR-ORG-<id>`) and name are resolved once, on the first id query, in this order:

1. `ovr_user.txt` beside the DLL or in the game's `plugins\` folder, an explicit override (`id=<decimal>` or
   `id=OVR-ORG-<decimal>`, and `name=<display name>`, one per line).
2. Meta's real platform (the `LibOVRPlatform64_1.dll` pnsovr loads from the Oculus runtime): the real app-scoped id,
   org-scoped id and Oculus username, when it reports a logged-in user. For delisted Echo it usually reports none.
3. A generated identity: a random 16-digit id and `EchoVR-<last 4 digits>`, saved to
   `plugins\ovr_user_generated.txt` so it stays the same across launches and runtime updates.

Each step is logged to `ovrplatform_standin.log`. Echo authenticates to the community server with its own
`config.json`, so the id only needs to be present, stable and distinct per player.

## When Meta's platform is used instead

From the player's store install Meta reports a real user, and `pnsovr` stays on Meta's platform. `pnsovr` waits without
a time limit for Meta's name, org-scoped id, access token and user proof, so `login/meta_replies.h` stands between them:
a reply that is missing after 5 seconds, or that is an error, is replaced. The token, proof and name are replaced by
plain texts. The org-scoped id is the account, so only the one Meta gave before for the same user is used
(`%LOCALAPPDATA%\EVR-Runtime\ovr_meta_users.txt`); without one the login fails after 10 seconds and RETRY asks again.
Each request and answer is a `[EVR.OVR]` line in `evr-runtime.log`.

## Build

Needs MinGW-w64 x86_64 `gcc` (TDM-GCC-64) on PATH:

```
build.cmd
```

Produces `LibOVRPlatform64_1.dll` (static-linked; depends only on `KERNEL32` and `msvcrt`). `required_exports.txt`
lists every symbol `pnsovr.dll` needs; the build asserts all are exported.

A one-line diagnostic log is written to `LibOVRPlatform_standin.log` beside the DLL at runtime.
