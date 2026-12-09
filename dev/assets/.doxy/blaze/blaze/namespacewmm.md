

# Namespace wmm



[**Namespace List**](namespaces.md) **>** [**wmm**](namespacewmm.md)




















## Classes

| Type | Name |
| ---: | :--- |
| struct | [**Field**](structwmm_1_1Field.md) <br> |
| struct | [**Model**](structwmm_1_1Model.md) <br> |






## Public Attributes

| Type | Name |
| ---: | :--- |
|  int | [**DEGREE**](#variable-degree)   = `12`<br> |
















## Public Functions

| Type | Name |
| ---: | :--- |
|  double | [**decimal\_year**](#function-decimal_year) (std::chrono::year\_month\_day date) <br> |
|  double | [**declination**](#function-declination) (const [**Model**](structwmm_1_1Model.md) & model, double lat\_deg, double lon\_deg, double height\_km, double year) <br> |
|  [**Field**](structwmm_1_1Field.md) | [**field**](#function-field) (const [**Model**](structwmm_1_1Model.md) & model, double lat\_deg, double lon\_deg, double height\_km, double year) <br> |
|  std::optional&lt; [**Model**](structwmm_1_1Model.md) &gt; | [**read\_model**](#function-read_model) (const fs::path & path) <br> |




























## Public Attributes Documentation




### variable DEGREE 

```C++
int wmm::DEGREE;
```




<hr>
## Public Functions Documentation




### function decimal\_year 

```C++
inline double wmm::decimal_year (
    std::chrono::year_month_day date
) 
```




<hr>



### function declination 

```C++
inline double wmm::declination (
    const Model & model,
    double lat_deg,
    double lon_deg,
    double height_km,
    double year
) 
```




<hr>



### function field 

```C++
inline Field wmm::field (
    const Model & model,
    double lat_deg,
    double lon_deg,
    double height_km,
    double year
) 
```




<hr>



### function read\_model 

```C++
inline std::optional< Model > wmm::read_model (
    const fs::path & path
) 
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/io/wmm.hpp`

