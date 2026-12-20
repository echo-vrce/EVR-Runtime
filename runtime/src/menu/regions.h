// menu/regions.h: the CREATE GAME wizard's SERVER REGION picker shows Atlas's live regions (PC).
#pragma once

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

}  // namespace evr_regions
