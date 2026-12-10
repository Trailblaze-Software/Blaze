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

// The scale a specification's dimensions are given at. Maps at larger scales
// enlarge the symbols in proportion, so a size in mm at this scale is the same
// distance on the ground whatever the map's scale.
inline double spec_scale(MapSpec spec) { return spec == MapSpec::ISSprOM ? 4000.0 : 15000.0; }

// The dash of a form line (103), mm; the gap is a tenth of it.
inline double form_line_dash_mm(MapSpec spec) { return spec == MapSpec::ISSprOM ? 3.0 : 2.0; }

// Layer of the slope lines on index contours, whose code differs between the
// specifications (ISOM 102.2, ISSprOM 102.1).
inline constexpr const char* INDEX_SLOPE_LINE_LAYER = "Slope_Line_Index";

// The symbol a GPKG layer is drawn with: the code its name starts with
// ("405_Forest" -> "405", "301.1_Lake" -> "301.1"); for "streams" 304
// Crossable watercourse (ISSprOM, which has no 304: 305 Small crossable
// watercourse); for INDEX_SLOPE_LINE_LAYER the index contour slope line.
// Anything else -> nullopt.
inline std::optional<std::string> symbol_code_for_layer(const std::string& layer, MapSpec spec) {
  if (layer == "streams") return spec == MapSpec::ISSprOM ? "305" : "304";
  if (layer == INDEX_SLOPE_LINE_LAYER) return spec == MapSpec::ISSprOM ? "102.1" : "102.2";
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
