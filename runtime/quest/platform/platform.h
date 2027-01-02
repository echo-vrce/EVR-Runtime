// The Quest platform layer: what the PC runtime gets from WinHTTP, Win32 files and BCrypt, for Android.
// evr::Http, evr::Log and the paths keep the declarations of runtime/include/evr/core.h (include that header for
// them). The rest below are the functions cdn_pc.cpp keeps file-local (ReadFile, WriteFileAtomic, Sha256Hex, Ed25519),
// with the same signatures, made shared, plus what replaces "the folder of echovr.exe": a data folder set at start.
// CONTRACT.md lists every function with the PC original it matches.
#pragma once

#include <cstdint>
#include <string>

#include "evr/core.h"

namespace evr {

/// Sets the runtime's data folder (the loader passes its folder to EvrRuntimeStart; call this once, first).
/// No package name is compiled in anywhere: until this is called, DataDir() is "" and the paths below are relative.
void SetDataDir(const std::string& dir);
/// The data folder, without a trailing '/'. On Quest it plays the part of PluginsDir() on PC.
std::string DataDir();

/// Puts evr-runtime.log in `dir` (the EVR folder, beside evr-loader.log), with private values hidden (log/redact.h).
/// False when the file cannot be opened there: the log then stays in the data folder.
bool SetLogDir(const std::string& dir);
/// Where evr-runtime.log is: SetLogDir's folder, else the data folder; "" before either is set.
std::string LogPath();

/// The whole file, or "" when it cannot be opened (as on PC: an empty file and a missing one look the same).
std::string ReadFile(const std::string& path);

/// Writes `bytes` to a new file beside `path`, flushes it to storage, then renames it over `path`. A reader sees the
/// old content or the new, never a part. False on any failure (the temporary file is removed).
bool WriteFileAtomic(const std::string& path, const std::string& bytes);

/// Creates `path` and any missing parents (mode 0770). True when it exists as a folder afterwards.
bool MakeDirs(const std::string& path);

/// Lower-case hex SHA-256 of `bytes` (64 characters).
std::string Sha256Hex(const std::string& bytes);

/// Ed25519 check (RFC 8032) through Monocypher 4.0.2's crypto_ed25519_check, the PC build's function. `sig` 64
/// bytes, `key` 32 bytes.
bool Ed25519(const std::uint8_t* sig, const std::uint8_t* key, const std::string& msg);

}  // namespace evr
