// tablet/volume_pc.h: VOLUME - and VOLUME + on the tablet (volume_panel.h) for the PC.
#pragma once

namespace evr_volume {
/// Before InstallResourceHook's first load and InstallEventHook: the touch box's place and the press.
void RegisterPc();
/// After the voice hooks (`voices`: they are in). One log line, whether it is on or why not.
void InstallPc(bool voices);
}  // namespace evr_volume
