

# File crt.hpp

[**File List**](files.md) **>** [**crt**](dir_c47672f86e16ff8bd68ad864d5061fa3.md) **>** [**crt.hpp**](crt_8hpp.md)

[Go to the documentation of this file](crt_8hpp.md)


```C++
#pragma once

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <fstream>
#include <iostream>

#include "io/gdal_init.hpp"
#include "isom/map_spec.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"

// The cross-reference table for importing `gpkg` into OpenOrienteering Mapper:
// a line "code layer" for each of its layers with a symbol code
// (symbol_code_for_layer). Written next to it with the same name, where Mapper
// looks for it. Nothing is written if `gpkg` does not exist.
inline void write_crt(const fs::path& gpkg, MapSpec spec, ProgressTracker&& progress_tracker) {
  const fs::path crt = fs::path(gpkg).replace_extension(".crt");
  START_TRACKER("writing CRT " + crt.filename().string());
  if (!fs::exists(gpkg)) return;
  ensure_gdal_initialized();
  GDALDatasetUniquePtr ds(
      GDALDataset::Open(gpkg.string().c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
  std::ofstream out(crt);
  if (!ds || !out) {
    std::cerr << "Warning: could not write " << crt << " for " << gpkg << std::endl;
    return;
  }
  for (OGRLayer* layer : ds->GetLayers()) {
    if (const auto code = symbol_code_for_layer(layer->GetName(), spec)) {
      out << *code << ' ' << layer->GetName() << '\n';
    }
  }
}
```


