#pragma once

#include "Files.h"

#include <string>

// The service's own directories. A path is empty when the user's data directory is unknown.
namespace nukleus::paths
{
files::Path dataRoot();
// Each lora.train job's folder (images, captions, dataset configuration, trainer output) lives here, on disk and
// not under TMPDIR, which is a RAM-backed directory on Linux.
files::Path training();
// Caches the LoRA trainer's libraries write (ROCm kernels, compiler output, ...), kept between jobs.
files::Path trainerCache();
files::Path models();

// Removes everything under training(). Returns false, naming the entry, when one cannot be removed.
bool emptyTraining(std::string *error);
// Creates the data and model directories, after moving those of earlier versions to their current place.
bool ensureModelDirectories(std::string *error);
} // namespace nukleus::paths
