

# File process.hpp

[**File List**](files.md) **>** [**src**](dir_68267d1309a1af8e8297ef4c3efbcdba.md) **>** [**process.hpp**](process_8hpp.md)

[Go to the documentation of this file](process_8hpp.md)


```C++
#pragma once

#include <stdexcept>

#include "config_input/config_input.hpp"
#include "las/las_file.hpp"

class ProgressTracker;

// Thrown when ground.use_only_ground_class is set but a tile's points are all
// unclassified (class 0 or 1), e.g. ELVIS 'C0' or photogrammetric data (issue
// #35). A classified tile that merely has no ground (e.g. all water) is not an
// error. The GUI offers to re-run with use_only_ground_class turned off.
struct NoGroundPointsError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

void process_las_file(const fs::path& las_file, const Config& config,
                      ProgressTracker&& progress_tracker);
void process_las_data(LASData& las_file, const fs::path& output_dir, const Config& config,
                      ProgressTracker&& progress_tracker);
```


