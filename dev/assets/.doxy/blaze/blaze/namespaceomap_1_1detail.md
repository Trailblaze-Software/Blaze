

# Namespace omap::detail



[**Namespace List**](namespaces.md) **>** [**omap**](namespaceomap.md) **>** [**detail**](namespaceomap_1_1detail.md)




















## Classes

| Type | Name |
| ---: | :--- |
| struct | [**Feature**](structomap_1_1detail_1_1Feature.md) <br> |
| struct | [**Georef**](structomap_1_1detail_1_1Georef.md) <br> |


## Public Types

| Type | Name |
| ---: | :--- |
| typedef std::array&lt; long long, 3 &gt; | [**MapPoint**](#typedef-mappoint)  <br> |




















## Public Functions

| Type | Name |
| ---: | :--- |
|  bool | [**add\_part**](#function-add_part) (std::vector&lt; MapPoint &gt; & out, const std::vector&lt; [**Coordinate2D**](classCoordinate2D.md)&lt; double &gt; &gt; & pts, bool closed, const [**Georef**](structomap_1_1detail_1_1Georef.md) & g) <br> |
|  void | [**append\_ring**](#function-append_ring) (const OGRLineString \* ls, std::vector&lt; [**Coordinate2D**](classCoordinate2D.md)&lt; double &gt; &gt; & out) <br> |
|  pugi::xml\_node | [**cleared**](#function-cleared) (pugi::xml\_node node) <br> |
|  void | [**collect\_geometry**](#function-collect_geometry) (const OGRGeometry \* geom, const std::string & code, std::vector&lt; [**Feature**](structomap_1_1detail_1_1Feature.md) &gt; & out) <br> |
|  std::optional&lt; std::string &gt; | [**compute\_georef**](#function-compute_georef) (const OGRSpatialReference & srs\_in, [**Georef**](structomap_1_1detail_1_1Georef.md) & g, const [**wmm::Model**](structwmm_1_1Model.md) & model, double year) <br> |
|  void | [**enlarge**](#function-enlarge) (pugi::xml\_node e, double k) <br> |
|  std::string | [**format\_coords**](#function-format_coords) (const std::vector&lt; MapPoint &gt; & points) <br> |
|  bool | [**is\_display\_raster**](#function-is_display_raster) (const fs::path & raster) <br> |
|  std::vector&lt; MapPoint &gt; | [**parse\_coords**](#function-parse_coords) (const char \* text) <br> |
|  bool | [**symbol\_accepts**](#function-symbol_accepts) (int symbol\_type, Feature::Kind kind) <br> |
|  size\_t | [**write\_templates**](#function-write_templates) (pugi::xml\_node barrier, const std::vector&lt; [**OmapTemplate**](structomap_1_1OmapTemplate.md) &gt; & templates, const fs::path & output, const std::string & proj4) <br> |




























## Public Types Documentation




### typedef MapPoint 

```C++
using omap::detail::MapPoint =  std::array<long long, 3>;
```




<hr>
## Public Functions Documentation




### function add\_part 

```C++
inline bool omap::detail::add_part (
    std::vector< MapPoint > & out,
    const std::vector< Coordinate2D < double > > & pts,
    bool closed,
    const Georef & g
) 
```




<hr>



### function append\_ring 

```C++
inline void omap::detail::append_ring (
    const OGRLineString * ls,
    std::vector< Coordinate2D < double > > & out
) 
```




<hr>



### function cleared 

```C++
inline pugi::xml_node omap::detail::cleared (
    pugi::xml_node node
) 
```




<hr>



### function collect\_geometry 

```C++
inline void omap::detail::collect_geometry (
    const OGRGeometry * geom,
    const std::string & code,
    std::vector< Feature > & out
) 
```




<hr>



### function compute\_georef 

```C++
inline std::optional< std::string > omap::detail::compute_georef (
    const OGRSpatialReference & srs_in,
    Georef & g,
    const wmm::Model & model,
    double year
) 
```




<hr>



### function enlarge 

```C++
inline void omap::detail::enlarge (
    pugi::xml_node e,
    double k
) 
```




<hr>



### function format\_coords 

```C++
inline std::string omap::detail::format_coords (
    const std::vector< MapPoint > & points
) 
```




<hr>



### function is\_display\_raster 

```C++
inline bool omap::detail::is_display_raster (
    const fs::path & raster
) 
```




<hr>



### function parse\_coords 

```C++
inline std::vector< MapPoint > omap::detail::parse_coords (
    const char * text
) 
```




<hr>



### function symbol\_accepts 

```C++
inline bool omap::detail::symbol_accepts (
    int symbol_type,
    Feature::Kind kind
) 
```




<hr>



### function write\_templates 

```C++
inline size_t omap::detail::write_templates (
    pugi::xml_node barrier,
    const std::vector< OmapTemplate > & templates,
    const fs::path & output,
    const std::string & proj4
) 
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/io/omap.hpp`

