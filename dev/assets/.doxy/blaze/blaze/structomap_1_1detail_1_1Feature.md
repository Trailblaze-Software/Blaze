

# Struct omap::detail::Feature



[**ClassList**](annotated.md) **>** [**omap**](namespaceomap.md) **>** [**detail**](namespaceomap_1_1detail.md) **>** [**Feature**](structomap_1_1detail_1_1Feature.md)






















## Public Types

| Type | Name |
| ---: | :--- |
| enum  | [**Kind**](#enum-kind)  <br> |




## Public Attributes

| Type | Name |
| ---: | :--- |
|  std::string | [**code**](#variable-code)  <br> |
|  enum omap::detail::Feature::Kind | [**kind**](#variable-kind)  <br> |
|  std::vector&lt; std::vector&lt; [**Coordinate2D**](classCoordinate2D.md)&lt; double &gt; &gt; &gt; | [**parts**](#variable-parts)  <br> |












































## Public Types Documentation




### enum Kind 

```C++
enum omap::detail::Feature::Kind {
    Point,
    Line,
    Area
};
```




<hr>
## Public Attributes Documentation




### variable code 

```C++
std::string omap::detail::Feature::code;
```




<hr>



### variable kind 

```C++
enum omap::detail::Feature::Kind omap::detail::Feature::kind;
```




<hr>



### variable parts 

```C++
std::vector<std::vector<Coordinate2D<double> > > omap::detail::Feature::parts;
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/io/omap.hpp`

