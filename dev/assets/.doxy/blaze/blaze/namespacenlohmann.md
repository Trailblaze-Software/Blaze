

# Namespace nlohmann



[**Namespace List**](namespaces.md) **>** [**nlohmann**](namespacenlohmann.md)




















## Classes

| Type | Name |
| ---: | :--- |
| struct | [**adl\_serializer&lt; BlockingThresholdColorPair &gt;**](structnlohmann_1_1adl__serializer_3_01BlockingThresholdColorPair_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; BuildingsConfig &gt;**](structnlohmann_1_1adl__serializer_3_01BuildingsConfig_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; CMYKColor &gt;**](structnlohmann_1_1adl__serializer_3_01CMYKColor_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; ColorVariant &gt;**](structnlohmann_1_1adl__serializer_3_01ColorVariant_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; ContourConfig &gt;**](structnlohmann_1_1adl__serializer_3_01ContourConfig_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; ContourConfigs &gt;**](structnlohmann_1_1adl__serializer_3_01ContourConfigs_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; GridConfig &gt;**](structnlohmann_1_1adl__serializer_3_01GridConfig_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; GroundConfig &gt;**](structnlohmann_1_1adl__serializer_3_01GroundConfig_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; RGBColor &gt;**](structnlohmann_1_1adl__serializer_3_01RGBColor_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; VegeHeightConfig &gt;**](structnlohmann_1_1adl__serializer_3_01VegeHeightConfig_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; WaterConfig &gt;**](structnlohmann_1_1adl__serializer_3_01WaterConfig_01_4.md) &lt;&gt;<br> |
| struct | [**adl\_serializer&lt; WaterConfigs &gt;**](structnlohmann_1_1adl__serializer_3_01WaterConfigs_01_4.md) &lt;&gt;<br> |






















## Public Functions

| Type | Name |
| ---: | :--- |
|   | [**SERIALIZE\_ENUM\_STRICT**](#function-serialize_enum_strict) (SaddlePolicy, { {SaddlePolicy::ByHeight, "by\_height"}, {SaddlePolicy::AlwaysInside, "always\_inside"}, {SaddlePolicy::AlwaysOutside, "always\_outside"}, }) <br> |
|   | [**SERIALIZE\_ENUM\_STRICT**](#function-serialize_enum_strict) (MapSpec, { {MapSpec::ISOM, "isom"}, {MapSpec::ISSprOM, "issprom"}, }) <br> |
|   | [**SERIALIZE\_ENUM\_STRICT**](#function-serialize_enum_strict) (ProcessingStep, { {ProcessingStep::Tiles, "tiles"}, {ProcessingStep::Combine, "combine"}, }) <br> |




























## Public Functions Documentation




### function SERIALIZE\_ENUM\_STRICT 

```C++
nlohmann::SERIALIZE_ENUM_STRICT (
    SaddlePolicy,
    { {SaddlePolicy::ByHeight, "by_height"}, {SaddlePolicy::AlwaysInside, "always_inside"}, {SaddlePolicy::AlwaysOutside, "always_outside"}, }
) 
```




<hr>



### function SERIALIZE\_ENUM\_STRICT 

```C++
nlohmann::SERIALIZE_ENUM_STRICT (
    MapSpec,
    { {MapSpec::ISOM, "isom"}, {MapSpec::ISSprOM, "issprom"}, }
) 
```




<hr>



### function SERIALIZE\_ENUM\_STRICT 

```C++
nlohmann::SERIALIZE_ENUM_STRICT (
    ProcessingStep,
    { {ProcessingStep::Tiles, "tiles"}, {ProcessingStep::Combine, "combine"}, }
) 
```




<hr>

------------------------------
The documentation for this class was generated from the following file `/home/runner/work/Blaze/Blaze/src/lib/config_input/config_input.cpp`

