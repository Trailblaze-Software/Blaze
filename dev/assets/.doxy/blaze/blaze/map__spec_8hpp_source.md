

# File map\_spec.hpp

[**File List**](files.md) **>** [**isom**](dir_95e71238802b7f0c2279a9a971eb5146.md) **>** [**map\_spec.hpp**](map__spec_8hpp.md)

[Go to the documentation of this file](map__spec_8hpp.md)


```C++
#pragma once

#include <cctype>
#include <optional>
#include <string>

// The IOF map specification a map is drawn to. It selects the symbol set for
// the OpenOrienteering Mapper (.omap) export and the codes of Blaze's layers.
enum class MapSpec {
  ISOM,     // ISOM 2017-2: forest maps (1:15 000, enlarged 1:10 000)
  ISSprOM,  // ISSprOM 2019-2: sprint maps (1:4 000)
};

// The symbol a GPKG layer is drawn with: the code its name starts with
// ("405_Forest" -> "405", "301.1_Lake" -> "301.1"), and for "streams" 304
// Crossable watercourse (ISSprOM, which has no 304: 305 Small crossable
// watercourse). Anything else -> nullopt.
inline std::optional<std::string> symbol_code_for_layer(const std::string& layer, MapSpec spec) {
  if (layer == "streams") return spec == MapSpec::ISSprOM ? "305" : "304";
  size_t i = 0;
  while (i < layer.size() && std::isdigit(static_cast<unsigned char>(layer[i]))) i++;
  if (i != 3) return std::nullopt;
  if (i < layer.size() && layer[i] == '.') {
    size_t j = i + 1;
    while (j < layer.size() && std::isdigit(static_cast<unsigned char>(layer[j]))) j++;
    if (j > i + 1) i = j;
  }
  if (i != layer.size() && layer[i] != '_') return std::nullopt;
  return layer.substr(0, i);
}
```


