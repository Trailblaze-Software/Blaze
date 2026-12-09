

# Namespace omap



[**Namespace List**](namespaces.md) **>** [**omap**](namespaceomap.md)


















## Namespaces

| Type | Name |
| ---: | :--- |
| namespace | [**detail**](namespaceomap_1_1detail.md) <br> |


## Classes

| Type | Name |
| ---: | :--- |
| struct | [**OmapExportStats**](structomap_1_1OmapExportStats.md) <br> |
| struct | [**OmapTemplate**](structomap_1_1OmapTemplate.md) <br> |
| struct | [**SymbolInfo**](structomap_1_1SymbolInfo.md) <br> |


## Public Types

| Type | Name |
| ---: | :--- |
| enum int | [**SymbolType**](#enum-symboltype)  <br> |




















## Public Functions

| Type | Name |
| ---: | :--- |
|  std::vector&lt; [**OmapTemplate**](structomap_1_1OmapTemplate.md) &gt; | [**default\_templates**](#function-default_templates) (const fs::path & dir) <br> |
|  std::map&lt; std::string, [**SymbolInfo**](structomap_1_1SymbolInfo.md) &gt; | [**parse\_symbols**](#function-parse_symbols) (pugi::xml\_node map) <br> |
|  fs::path | [**symbol\_set\_for**](#function-symbol_set_for) (MapSpec spec) <br> |
|  [**OmapExportStats**](structomap_1_1OmapExportStats.md) | [**write\_omap**](#function-write_omap) (const std::vector&lt; fs::path &gt; & sources, const fs::path & output, MapSpec spec, double scale, [**ProgressTracker**](classProgressTracker.md) && progress\_tracker, const std::vector&lt; [**OmapTemplate**](structomap_1_1OmapTemplate.md) &gt; & templates={}) <br> |




























## Public Types Documentation




### enum SymbolType 

```C++
enum omap::SymbolType {
    Point = 1,
    Line = 2,
    Area = 4,
    Text = 8,
    Combined = 16
};
```




<hr>
## Public Functions Documentation




### function default\_templates 

```C++
inline std::vector< OmapTemplate > omap::default_templates (
    const fs::path & dir
) 
```




<hr>



### function parse\_symbols 

```C++
inline std::map< std::string, SymbolInfo > omap::parse_symbols (
    pugi::xml_node map
) 
```




<hr>



### function symbol\_set\_for 

```C++
inline fs::path omap::symbol_set_for (
    MapSpec spec
) 
```




<hr>



### function write\_omap 

```C++
inline OmapExportStats omap::write_omap (
    const std::vector< fs::path > & sources,
    const fs::path & output,
    MapSpec spec,
    double scale,
    ProgressTracker && progress_tracker,
    const std::vector< OmapTemplate > & templates={}
) 
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/io/omap.hpp`

