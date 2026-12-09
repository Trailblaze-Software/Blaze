

# File map\_spec.hpp



[**FileList**](files.md) **>** [**isom**](dir_95e71238802b7f0c2279a9a971eb5146.md) **>** [**map\_spec.hpp**](map__spec_8hpp.md)

[Go to the source code of this file](map__spec_8hpp_source.md)



* `#include <cctype>`
* `#include <optional>`
* `#include <string>`

















## Public Types

| Type | Name |
| ---: | :--- |
| enum  | [**MapSpec**](#enum-mapspec)  <br> |




















## Public Functions

| Type | Name |
| ---: | :--- |
|  std::optional&lt; std::string &gt; | [**symbol\_code\_for\_layer**](#function-symbol_code_for_layer) (const std::string & layer, MapSpec spec) <br> |




























## Public Types Documentation




### enum MapSpec 

```C++
enum MapSpec {
    ISOM,
    ISSprOM
};
```




<hr>
## Public Functions Documentation




### function symbol\_code\_for\_layer 

```C++
inline std::optional< std::string > symbol_code_for_layer (
    const std::string & layer,
    MapSpec spec
) 
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/isom/map_spec.hpp`

