#pragma once

// The IOF map specification a map is drawn to. It selects the symbol set
// used for the OpenOrienteering Mapper (.omap) export.
enum class MapSpec {
  ISOM,     // ISOM 2017-2: forest maps (1:15 000, enlarged 1:10 000)
  ISSprOM,  // ISSprOM 2019-2: sprint maps (1:4 000)
};
