#ifndef BARREL_STORAGE_HPP
#define BARREL_STORAGE_HPP

#include <string>
#include "barrel_types.hpp"

// Writes one barrel file. Saves to <path>.tmp first, then moves it into
// place, so a failed save never damages an existing file.
// On failure returns false and fills `error`.
bool saveBarrel(const std::string& path, const BarrelData& barrel,
                std::string& error);

// Reads one barrel file, validates it, and cross-checks it against the
// manifest entry that describes it. On failure returns false, fills
// `error`, and leaves `out` untouched.
bool loadBarrel(const std::string& path, const ManifestEntry& expected,
                BarrelData& out, std::string& error);

bool saveManifest(const std::string& path, const Manifest& manifest,
                  std::string& error);

// On failure returns false, fills `error`, and leaves `out` untouched.
bool loadManifest(const std::string& path, Manifest& out,
                  std::string& error);

#endif