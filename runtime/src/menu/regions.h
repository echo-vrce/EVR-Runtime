// menu/regions.h: the CREATE GAME wizard's SERVER REGION picker shows Atlas's live regions (PC).
#pragma once

#include <cstdint>
#include <string>

namespace evr_regions {

/// Starts the worker that keeps the picker's labels on Atlas's invite/regions list, and the frame callback that
/// writes them. Call once at runtime start.
void Install();

/// Atlas's region code for a label the picker showed ("AUTO" is "default"), or "" when the label is not one of
/// ours (the stock labels before Atlas answered).
std::string CodeForLabel(const std::string& label);

/// Atlas's region code for the SERVER REGION value the wizard shows now, or "" when not known.
std::string CodeForShownRegion();

/// The guild picked in the wizard's GUILD row (Atlas group id), or "" for the main (/set-lobby) guild.
std::string ChosenGuild();

/// A create was answered (made or refused): the game's SHARE INVITE page puts the AI row's stock texts back, so the GUILD texts are written
/// again while it settles (only when the row is the GUILD row).
void NoteCreated();

/// Game-loop thread: sets the text of element `id` of `canvas` (the game's CUICanvasInstance::SetText). `text` must
/// stay alive while the canvas shows it. False when the setter is not the expected build or the write faulted.
bool SetCanvasText(void* canvas, std::uint32_t id, const char* text);

}  // namespace evr_regions
