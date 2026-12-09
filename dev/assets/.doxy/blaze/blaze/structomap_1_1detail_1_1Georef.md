

# Struct omap::detail::Georef



[**ClassList**](annotated.md) **>** [**omap**](namespaceomap.md) **>** [**detail**](namespaceomap_1_1detail.md) **>** [**Georef**](structomap_1_1detail_1_1Georef.md)


























## Public Attributes

| Type | Name |
| ---: | :--- |
|  double | [**declination\_deg**](#variable-declination_deg)   = `0.0`<br> |
|  double | [**e0**](#variable-e0)   = `0`<br> |
|  double | [**grid\_scale\_factor**](#variable-grid_scale_factor)   = `1.0`<br> |
|  double | [**grivation\_deg**](#variable-grivation_deg)   = `0.0`<br> |
|  double | [**lat0**](#variable-lat0)   = `0`<br> |
|  double | [**lon0**](#variable-lon0)   = `0`<br> |
|  double | [**n0**](#variable-n0)   = `0`<br> |
|  std::string | [**proj4**](#variable-proj4)  <br> |
|  double | [**scale**](#variable-scale)   = `15000`<br> |
















## Public Functions

| Type | Name |
| ---: | :--- |
|  std::pair&lt; long long, long long &gt; | [**to\_map**](#function-to_map) (double x, double y) const<br> |
|  double | [**units\_per\_metre**](#function-units_per_metre) () const<br> |
|  void | [**write\_to**](#function-write_to) (pugi::xml\_node g) const<br> |




























## Public Attributes Documentation




### variable declination\_deg 

```C++
double omap::detail::Georef::declination_deg;
```




<hr>



### variable e0 

```C++
double omap::detail::Georef::e0;
```




<hr>



### variable grid\_scale\_factor 

```C++
double omap::detail::Georef::grid_scale_factor;
```




<hr>



### variable grivation\_deg 

```C++
double omap::detail::Georef::grivation_deg;
```




<hr>



### variable lat0 

```C++
double omap::detail::Georef::lat0;
```




<hr>



### variable lon0 

```C++
double omap::detail::Georef::lon0;
```




<hr>



### variable n0 

```C++
double omap::detail::Georef::n0;
```




<hr>



### variable proj4 

```C++
std::string omap::detail::Georef::proj4;
```




<hr>



### variable scale 

```C++
double omap::detail::Georef::scale;
```




<hr>
## Public Functions Documentation




### function to\_map 

```C++
inline std::pair< long long, long long > omap::detail::Georef::to_map (
    double x,
    double y
) const
```




<hr>



### function units\_per\_metre 

```C++
inline double omap::detail::Georef::units_per_metre () const
```




<hr>



### function write\_to 

```C++
inline void omap::detail::Georef::write_to (
    pugi::xml_node g
) const
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/io/omap.hpp`

